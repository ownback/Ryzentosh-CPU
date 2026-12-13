# Phase 2 plan: RyzentoshCPU after v0.1 (2026-12-07)

Brief: the Root Orchestrator, 2026-12-07 (owner decision: publish 0.1, then CPU before GPU). Evidence:
[FINDINGS](FINDINGS.md) F-0001 (boost), F-0002 (hypervisor path), F-0003 (power-management path and the project survey).

## Recommendation: B first (power management, starting with C-states), A's research in parallel, A's code second

| | B. CPU power management | A. Hypervisor.framework on SVM |
|---|---|---|
| Apple interface | `pmKextRegister` (exported, `kpi.unsupported`, version 102). The layout is in public xnu and matches the 25G241 binary | `hv_set_traps`/`hv_set_callbacks` (exported, `kpi.private`). The trap ABI is private (known from AppleHV symbols and RyzenHV) |
| Private pieces needed | Read `pmDispatch` before registering (it must be NULL) | Write `hv_support_available` (not exported), and suppress AppleHV |
| Code size | Small: an idle routine plus state selection; CPPC later | Large: port of amdhv's core (a native-only RyzenHV rewrite that already wires traps 0–13), then the in-kernel APIC and VMCS shadowing (A2, last in track A; no named client yet) |
| Blockers | `_CST` and the C1-only vs all-states numbers from Linux (bridge 0008) | SVM enabled in BIOS? (bridge 0008), Hypervisor/Virtualization.framework RE |
| Benefit | Every boot: idle power (the owner's power goal), heat and noise | When VMs run: HVF clients, UTM, Docker via VZ |
| Measurable exit | Package idle W against Linux, no regression in P1–P8 or boost | A1: `kern.hv_support: 1`, the HVF sample, UTM/QEMU-HVF, a VZ Linux guest, Docker Desktop (VZ) |
| Risk | Idle-path bug = hang at boot (USB rollback covers it) | Panic only when a VM runs (once AppleHV suppression is proven safe) |
| Prior art on Zen 4 + Tahoe | None works (F-0003) | RyzenHV fails exactly at VZ/UTM on 26.7.1 (issues #14, #15). amdhv reports VZ guests on Zen 2 (macOS 15.8.3 and, by date, 26.7.3) |

Why B first:
- The interface is public and stable.
- The code is small, and every boot benefits.
- The exit is a number.
- It also builds the SMU single-owner interface the GPU kext needs next (GPU follows CPU in the owner's order).

A's hardest targets (Virtualization.framework, UTM) need RE that nobody has done yet. So A's research runs now, read-only and in parallel. A's code starts once B1 has passed its candidate boot. That keeps one EFI change at a time.

## Track B: power management

- **B0, measurement tooling (no EFI change). Done 2026-12-07, see [F-0004](FINDINGS.md).** `tools/pcheck/vecload.c`: an AVX-512/FMA load generator for the PPT check (F-0001 item 3), and `tools/pcheck/b0-measure.sh` (idle and load samples of PCPT/TCXc). It runs on the current EFI (read-only bench run) and gives the macOS "before" numbers.
- **B1, C-states through the Apple interface** (ADR-0002, first EFI candidate):
  - A separate PlugIn, `RyzentoshCPUPM.kext`, registers a `pmDispatch_t` with `pmKextRegister`, once, after the processor and ACPI0007 nubs have finished matching. It confirms that `pmDispatch` is NULL by decoding the exported `pmCPUControl`, with no Lilu. These points and `rtcPop` below deviate from this plan's first wording; ADR-0002 §5.9 gives the reasons, and the Orchestrator accepted the decode on 2026-12-08. C1 stays `hlt` (revision 5, the owner's decision of 2026-12-12: MWAIT C1 cost about 5 W on this board).
  - Registration fails closed. A shape mismatch in `pmKextRegister`, `pmCPUControl` or `setPop` (a new macOS build), a CPU-identity mismatch or a missing prerequisite leaves today's `hlt` idle and logs one fault line.
  - `MachineIdle` enters the deepest state that the firmware's `_CST` allows, whose exit latency fits the drivers' latency limits, and whose target residency fits the time to the CPU's next timer pop (`rtcPop`; `pmCPUGetDeadline` would only call our own NULL hook). The entry method is the one `_CST` names, FFH/MWAIT or a SystemIO read, except that the shallowest state (C1) is always entered by HLT (ADR-0002 §12 item 36).
  - The APIC timer keeps running in deep states only if the CPU has ARAT. That is checked from CPUID, and without ARAT the deep states aren't offered.
  - Exactly five dispatch fields are set (`MachineIdle` and the four latency setters and getters); the others stay NULL. The deadline, urgency and RT hooks are a recorded parity gap: C8 measures it, and B1.1 closes what C8 shows.
  - No polling, and no P-state stepping: boost is hardware's (F-0001).
  - **Exit:** package idle ≥ 3 W below the 28.3 W baseline and within 2 W of Linux's all-states number. P1–P8 still pass, 1T/24T clocks are unchanged (`cpufreq`), timer lateness stays within the deepest state's exit latency, and there are no hangs over a soak (ADR-0002 §8, C2–C10).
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
  - No public AMD document gives the Zen 4 mailbox addresses, so they must be confirmed on this CPU before any code uses them.
    - SMCAMDProcessor-personal @c214eed (the Droga fork) has a Zen 4 triple, 0x3B10590/94/98. It is a placeholder: its own log calls it unverified (`AMDRyzenCPUPowerManagement.cpp:655-656`).
    - DrogaBox/ryzenstatus-utils @ba44362 (`SMCAMDProcessor_Source/AMDRyzenCPUPowerManagement/AMDRyzenCPUPowerManagement.cpp:2199-2239`; a BSD-3 folder in a GPL-3 repo, so study-only) maps family 19h model 61h (Raphael) to the Matisse/Vermeer triples it credits to ryzen_smu's `smu.c` and ZenMaster: RSMU message 0x3B10524, argument 0x3B10A40, response 0x3B10570; MP1 message 0x3B10530, argument 0x3B109C4, response 0x3B1057C. Its AM5 message IDs include PM-table version 0x05, base 0x04 and transfer 0x03.
    - **Values and labels confirmed** by the control plane's #17 assumption audit (2026-12-07, C1, `docs/Research/assumptions-2026-12/cpu.md`). Four code bases agree, in {message, response, argument} order: RSMU 0x3B10524 / 0x3B10570 / 0x3B10A40, MP1 0x3B10530 / 0x3B1057C / 0x3B109C4. They are ryzen_smu (leogx9r's tree and amkillam's fork, @d2983668 `smu.c:413-415, 529-531`, read by the Lead), ZenStates-Core, RyzenAdj (MP1 only) and DrogaBox above. amkillam's 14 Raphael PM-table versions (15 with an engineering-sample one, `smu.c:1065-1107`) show the addresses work on Zen 4 in practice. ryzen_smu, ZenStates-Core and RyzenAdj are GPL or LGPL, so facts only.
    - **SMN access** uses the PCI 0:0.0 index/data pair 0x60/0x64, as mainline Linux (`amd_smn_read`) and illumos do. Other tools use 0xB8/0xBC or 0xC4/0xC8. A shared index register needs one lock across every SMN user, the GPU kext included, and the single owner provides it.
    - Bridge 0008 Part C still confirms the mailbox on this CPU before any SMU code ships.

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
  - `hv_support_available` = 1 as the last step of `start()`, once the SVM probe has passed and every registration has succeeded (ADR-0004 §3.2, §3.2.1). The ADR records this private write.
    - **The address** is the one Apple's exported `hv_get_support()` reads. Its whole body is matched byte for byte against the pinned build's shape, the address is bounds-checked against `__DATA,__common`, and the value is read back through both `hv_get_support()` and the `kern.hv_support` OID. No Lilu.
    - **The store** is a single write, guarded so it can only land before the root mount.
    - **Deviation from this plan's first wording**, "through the resolved symbol (Lilu), never by decoding code" (CPU#3). ADR-0004 §3.2.2 says why decoding is better here (no Lilu dependency, no TooLate case). It also says why this isn't the forks' workaround: an exact shape match on the pinned build, section bounds, and a single write.
    - **Fail closed.** On any shape or bounds mismatch, for example on a new macOS build:
      - nothing is written and `kern.hv_support` stays 0;
      - one fault line is logged;
      - the rest of RyzentoshCPU keeps working.
      - ADR-0004 T16 tests this.
  - It enforces AppleHV's client policy.
  - The core starts from **amdhv @627b9f1** (MIT, RyzenHV's notice; a native-only rewrite of RyzenHV with traps 0–13, `run_until` deadlines, derived capability words and 23 host tests; ADR-0004 §3.3). The license-auditor pass is done: OK with conditions (SPDX + notice per file, PROVENANCE rows, Apple-derived tables re-derived). The upstream question is closed: the repository LICENSE covers its contributors' work, so no issue is opened. The Orchestrator confirmed that the ruling covers every contributor (nofendian17, OverlordDev, bluefield-creator, Astral420, suwardhana and the other git authors PROVENANCE lists). Files are copied only with those, and reviewed against apple-driver-quality.md. Its boot-args, run-time eviction of AppleHV, IOKit sleep path with a polling wait, and pin-at-map are not taken.
- **A1 also carries** address spaces and PIO notifiers: every trap except the in-kernel APIC family and VMCS shadowing. VZ's imports and QEMU's `hv_vm_create(HV_VM_DEFAULT)` use neither of those two, so every exit below is A1's (ADR-0004 §4.3).
  - **MSI delivery moves to A2** (ADR-0004 revision 6, ownback/Ryzentosh#93).
  - In A1 every VM has no APIC. On such a VM, task traps 10 and 11 and thread trap 13 return HV_NO_DEVICE, as AppleHV does (O13).
  - `HV_VM_ACCEL_APIC` returns HV_ERROR until A2.
- **A2:** the in-kernel APIC and VMCS shadowing. Every Tahoe-capable Mac has both, so they are parity gaps (matrix rows and issues).
  - No named client needs them (the #17 audit, C12/C13; ADR-0004 §5). QEMU master, and with it UTM's QEMU backend, creates `HV_VM_DEFAULT` VMs, runs `run_until(HV_DEADLINE_FOREVER)` and emulates the APIC in user space. VZ uses neither feature (A0 Q7).
  - So A2 gates no A1 exit and comes last in track A, but it is still owed: a real Mac serves both features to any program. A named client (VirtualBox NEM is the one to check) raises its priority; the lack of one doesn't remove it. Its tests use our own HVF client plus any such client.
  - The matrix rows and issues stay open until A2's framework-level tests pass. A2 lands in phase 2, last in track A (the Orchestrator's ruling on ADR-0004 O18). A1 may ship first, with those rows partial.
- **Exit (A1):**
  1. `kern.hv_support: 1` from boot.
  2. Apple's HVF sample (`hv_vm_create`/`hv_vcpu_run`) passes.
  3. QEMU/UTM with `-accel hvf` boots a Linux guest.
  4. A VZ Linux guest boots.
  5. Docker Desktop with its VZ backend runs.
  6. Speed (ADR-0004 T15): the same Linux guest under VZ and under Linux KVM on this machine. CPU-bound work must be
     within 10% of KVM; memory- and exit-heavy work is recorded against KVM, and a gap above 2× is explained or
     fixed. One user report calls Docker under RyzenHV "abysmal", so a boot alone doesn't pass.
  - Apps that refuse a non-Intel CPUID (HyperKit, Parallels) stay unsupported (F-0002).

## Bridge tasks
- **0008 (Linux, Omarchy):** `tools/bridge/inbox/0008-cpu-pm-and-svm-ground-truth.md` in the control plane.
  - Part A (read-only): SVM state (VM_CR.SVMDIS), CPU flags (ARAT, CPPC, SVM features), amd-pstate and CPPC per CPU (prefcore ranking, CCD map), power MSRs, `_CST`/`_CPC`/`_PSD` from acpidump, cpuidle states, idle W with all C-states.
  - Part B (owner yes): idle W with C1 only (= macOS today), a vector-load PPT check, the per-CCD 1T clock. Since the #17 audit, the PPT check confirms F-0004's answer rather than searching for one.
  - Part C (approved under the owner's Linux grant, read and query only): the SMU mailbox check.

## First candidate
**B1 (C-states)**, after bridge 0008 returns `_CST` and the C1-only vs all-states numbers, and after ADR-0002, its review, the implementation with host tests, and a Fable review. The first deliverable after this plan is B0, which needs no EFI change. A0 (RE) runs alongside it.

Models: research and planning by claude-opus-5-5/high (Lead), the PM/HV survey by claude-sonnet-5-5 (web-researcher), the kernel facts read by the Lead from the KDK (interop evidence only).
