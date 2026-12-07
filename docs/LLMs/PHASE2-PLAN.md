# Phase 2 plan: RyzentoshCPU after v0.1 (2026-12-07)

Brief: the Root Orchestrator, 2026-12-07 (owner decision: publish 0.1, then CPU before GPU). Evidence:
[FINDINGS](FINDINGS.md) F-0001 (boost), F-0002 (hypervisor path), F-0003 (power-management path and the project survey).

## Recommendation: B first (power management, starting with C-states), A's research in parallel, A's code second

| | B. CPU power management | A. Hypervisor.framework on SVM |
|---|---|---|
| Apple interface | `pmKextRegister` (exported, `kpi.unsupported`, version 102). The layout is in public xnu and matches the 25G241 binary | `hv_set_traps`/`hv_set_callbacks` (exported, `kpi.private`). The trap ABI is private (known from AppleHV symbols and RyzenHV) |
| Private pieces needed | Read `pmDispatch` before registering (it must be NULL) | Write `hv_support_available` (not exported), and suppress AppleHV |
| Code size | Small: an idle routine plus state selection; CPPC later | Large: port of about 8–10k lines of RyzenHV core, plus traps AppleHV has and RyzenHV lacks (in-kernel APIC, addrspace) |
| Blockers | `_CST` and the C1-only vs all-states numbers from Linux (bridge 0008) | SVM enabled in BIOS? (bridge 0008), Hypervisor/Virtualization.framework RE |
| Benefit | Every boot: idle power (the owner's power goal), heat and noise | When VMs run: HVF clients, UTM, Docker via VZ |
| Measurable exit | Package idle W against Linux, no regression in P1–P8 or boost | `kern.hv_support: 1`, the HVF sample, then UTM-HVF, a VZ Linux guest, Docker Desktop (VZ) |
| Risk | Idle-path bug = hang at boot (USB rollback covers it) | Panic only when a VM runs (once AppleHV suppression is proven safe) |
| Prior art on Zen 4 + Tahoe | None works (F-0003) | RyzenHV fails exactly at VZ/UTM on 26.7.1 (issues #14, #15) |

Why B first:
- The interface is public and stable.
- The code is small, and every boot benefits.
- The exit is a number.
- It also builds the SMU single-owner interface the GPU kext needs next (GPU follows CPU in the owner's order).

A's hardest targets (Virtualization.framework, UTM) need RE that nobody has done yet. So A's research runs now, read-only and in parallel. A's code starts once B1 has passed its candidate boot. That keeps one EFI change at a time.

## Track B: power management

- **B0, measurement tooling (no EFI change). Done 2026-12-07, see [F-0004](FINDINGS.md).** `tools/pcheck/vecload.c`: an AVX-512/FMA load generator for the PPT check (F-0001 item 3), and `tools/pcheck/b0-measure.sh` (idle and load samples of PCPT/TCXc). It runs on the current EFI (read-only bench run) and gives the macOS "before" numbers.
- **B1, C-states through the Apple interface** (ADR-0002, first EFI candidate):
  - RyzentoshCPU registers a `pmDispatch_t` with `pmKextRegister`. It does this once, from the plugin-owning instance, after confirming through the symbol that `pmDispatch` is NULL.
  - `MachineIdle` enters the deepest state that the firmware's `_CST` allows and whose exit latency fits the CPU's next deadline (`pmCPUGetDeadline`). The entry method is the one `_CST` names: FFH/MWAIT or a SystemIO read. C1 stays `hlt`.
  - The APIC timer keeps running in deep states only if the CPU has ARAT. That is checked from CPUID, and without ARAT the deep state isn't offered.
  - Other dispatch fields stay NULL unless the kernel needs them (`exitIdle`, `markCPURunning`), as AICPUPM did.
  - No polling, and no P-state stepping: boost is hardware's (F-0001).
  - **Exit:** package idle W within a few W of Linux's all-C-states number. P1–P8 still pass, 1T/24T clocks are unchanged (`cpufreq`), and there are no hangs over a soak.
- **B2, CPPC and EPP** (ADR-0003, after B1):
  - If firmware exposes CPPC (bridge 0008), enable MSR CPPC and set `CPPC_REQ`.
  - The EPP follows macOS's energy policy (power source / Low Power Mode via IOPMrootDomain), the counterpart of XCPM's HWP/EPP handling on Intel Macs.
  - **Exit:** lower idle and light-load power with unchanged peak clocks.
- **B3, topology:** correct the L3/CCD topology that XNU sees (reduce AMD_Vanilla's `cpuid_set_cache_info` override), so the existing scheduler's cache affinity is right.
  - No CCD-steering scheduler: x86 macOS has no favoured-core mechanism (F-0003). The parity rule says no.
  - Per-CCD temperature keys (the v0.1 Q2 deferral) can come with this.
- **SMU single owner (with B2/B3; owner: the iGPU stays in RyzentoshGPU.kext):**
  - RyzentoshCPU owns SMN and the MP1 mailbox. It publishes one small IOService interface, `RyzentoshSMU`, versioned, with serialized `sendMessage(msg, args[6]) → response, args` and `readSMN(addr)`.
  - It refuses unknown messages from a per-client allow-list, and RyzentoshGPU calls it.
  - The Zen 4 mailbox addresses must come from documented/PPR facts. The only public ones (the Droga fork) are marked unverified by their own code.

## Track A: hypervisor (research now, code after B1)

- **A0, RE (read-only, starts now with a reverse-engineer subagent):**
  1. AppleHV's full trap tables (index → function), argument structs and client policy (entitlements, code-signing checks).
  2. `map_hv_commpage` and the `kern.hv.*` sysctls.
  3. Hypervisor.framework's checks before the first trap (`kern.hv_support`, capability reads).
  4. Which traps and in-kernel APIC options Virtualization.framework uses on x86.
  - From the 25G241 KDK and the framework extracted from the bench's shared cache.
- **A1, the backend (ADR-0004):**
  - Shipped as a PlugIn `RyzentoshCPUHV.kext` in the bundle (like the MCE block).
  - Its personality takes IOMatchCategory "AppleHV" on IOResources above AppleHV's score 0, so AppleHV never starts. No eviction at run time.
  - It registers task/thread traps and callbacks once at start.
  - SVM is enabled lazily per CPU at the first VM, and disabled with the last one.
  - `hv_support_available` = 1 at start once every CPU passes the SVM probe, written through the resolved symbol (Lilu), never by decoding code. The ADR records this private write.
  - It enforces AppleHV's client policy.
  - The core is RyzenHV's VMCS-on-VMCB translation, NPT and SVM run loop. It is copied (MIT, after a license-auditor pass, PROVENANCE) and reviewed against apple-driver-quality.md. The known races get fixed, and the client patcher and per-process special cases are removed.
- **A2:** the traps AppleHV has and RyzenHV lacks: addrspace, io notifiers, MSI, the in-kernel APIC. These are for Virtualization.framework and UTM.
- **Exit:**
  1. `kern.hv_support: 1` from boot.
  2. Apple's HVF sample (`hv_vm_create`/`hv_vcpu_run`) passes.
  3. QEMU/UTM with `-accel hvf` boots a Linux guest.
  4. A VZ Linux guest boots.
  5. Docker Desktop with its VZ backend runs.
  - Apps that refuse a non-Intel CPUID (HyperKit, Parallels) stay unsupported (F-0002).

## Bridge tasks
- **0008 (Linux, Omarchy):** `tools/bridge/inbox/0008-cpu-pm-and-svm-ground-truth.md` in the control plane.
  - Part A (read-only): SVM state (VM_CR.SVMDIS), CPU flags (ARAT, CPPC, SVM features), amd-pstate and CPPC per CPU (prefcore ranking, CCD map), power MSRs, `_CST`/`_CPC`/`_PSD` from acpidump, cpuidle states, idle W with all C-states.
  - Part B (owner yes): idle W with C1 only (= macOS today), a vector-load PPT check, the per-CCD 1T clock.

## First candidate
**B1 (C-states)**, after bridge 0008 returns `_CST` and the C1-only vs all-states numbers, and after ADR-0002, its review, the implementation with host tests, and a Fable review. The first deliverable after this plan is B0, which needs no EFI change. A0 (RE) runs alongside it.

Models: research and planning by claude-opus-5-5/high (Lead), the PM/HV survey by claude-sonnet-5-5 (web-researcher), the kernel facts read by the Lead from the KDK (interop evidence only).
