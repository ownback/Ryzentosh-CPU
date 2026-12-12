# FINDINGS: Ryzentosh-CPU

Measured facts that shape later work. Newest first.

## F-0005: Linux's idle states on the bench save 4.1 W; the C-state MSRs, raw (2026-12-12)

**Question (ADR-0002 O3, O4):** how much do the deep idle states save on Linux on the same machine, and what do
C001_0296 and C001_0294 hold?

**Source:** bridge 0008's outbox (Linux on the bench, 2026-12-12), relayed in ownback/Ryzentosh#14; every figure
below was compared with that issue thread. Not re-measured here.

**O3, answered:**

| Linux idle | Package W (median) | Residency |
|---|---|---|
| All states | 36.3 | C3 98.9%, C2 0.78%, C1 0.03% |
| C1 only | 40.4 | C1 99.7% |

- The deep states save **4.1 W** on Linux.
- Linux's absolute figure is about 12 W above macOS's 28.3 W hlt idle (F-0004), because of other load and
  amd-pstate-epp. So it can't be compared with macOS directly. ADR-0002 §12 item 30 reads C2's "within 2 W of
  Linux" as a saving instead: B1 must save at least 2.1 W against C1 only. "At least 3 W below 28.3 W" stays the
  binding bar.
- Linux spends nearly all idle time in C3, which is consistent with C2's C3 ≥ 50% bar.

**O4, raw values only** (the same on all 24 CPUs):
- C001_0296 = 0x0000000000484848
- C001_0294 = 0x4f45047f00212192

**Decode pending.** The field layout needs the public AMD PPR for family 19h model 61h, cited by document number and
section, and that wasn't to hand for this note. B1 doesn't depend on it: it enters the states as `_CST` describes
them (ADR-0002 §3.7).

## F-0004: macOS "before" numbers for track B: idle 28 W, vector load about 105–112 W at about 4.8 GHz (2026-12-07)

**Question (PHASE2-PLAN B0):** what does the package draw at idle and under a heavy vector load on the current EFI
(RyzentoshCPU v0.1.0-rc1 live, no CPU PM), as the reference for B1 (C-states) and for the PPT question (F-0001 item 3)?

**Method:** `tools/pcheck/b0-measure.sh` reads PCPT (package power from RAPL) and TCXc (Tctl) through AppleSMC once a
second. The load is `tools/pcheck/vecload.c`: 24 threads, each running 12 independent chains of the chaotic map
`x <- x*x - 1.9` as fused multiply-adds (so operand bits keep toggling), for 60 s. Bench run 2026-12-07 19:07–19:17Z,
25G241, uptime about 20 min, bench otherwise idle. Read-only, as the user.

| Run | PCPT W (mean / median / max) | TCXc °C (median / max) | Throughput | Implied all-core clock |
|---|---|---|---|---|
| Idle, 120 s after 30 s settle | 28.3 / 28.1 / 35.5 | 48.1 / 52.8 | n/a | n/a |
| AVX-512 FMA, 24 threads, 60 s | 102.7 / 104.8 / 111.0 | 77.4 / 78.4 | 918.9 GFLOP/s | about 4.79 GHz (at 1 zmm FMA per cycle per core) |
| AVX2 FMA, 24 threads, 60 s | 108.9 / 111.6 / 112.5 | 76.3 / 78.6 | 918.2 GFLOP/s | about 4.78 GHz (at 2 ymm FMAs per cycle per core) |
| 1 thread, 3 s (AVX-512 / AVX2) | n/a | n/a | 80.1 / 82.3 GFLOP/s | about 5.0 / 5.1 GHz |

- A first version whose chains converged to a constant drew only about 87 W at about 4.96 GHz, the same clock. The
  difference is data-dependent switching power, which is why the load now uses a chaotic map.
- **Package power peaks at about 112 W, well below the 162 W PPT, at about 4.8 GHz all-core and 78 °C Tctl.** The
  limiter isn't temperature (the X3D limit is 89 °C) and isn't the OS (macOS sets no limits here).
- **The limiter is the stock X3D voltage cap, not PPT, TDC or EDC** (answered 2026-12-08 by the control plane's #17
  assumption audit, item C5, `docs/Research/assumptions-2026-12/cpu.md`). Under heavy load the V-Cache CCD is held
  at about 1.0 V, which caps the all-core clock and with it the power.
  - SkatterBencher's stock 7900X3D (#58, 2023-03-24): Prime95 with AVX-512 drew 105.8 W at 4275 MHz, without AVX
    115.1 W at 4578 MHz. With PBO, PPT/TDC/EDC still peaked at 115 W / 96 A / 98 A, far under the stock limits of
    162 W / 120 A / 180 A.
  - Tom's Hardware's highest average for the 7900X3D was 114 W. No source shows 140 W or more at stock.
  - So macOS's 102–112 W at about 4.8 GHz is the stock envelope, and macOS isn't missing a PPT setting. vecload most
    likely clocks higher than Prime95 because it is lighter per cycle.
- **Bridge 0008 Part B (the same load class on Linux) is now a confirmation, not a search:** Linux should reach the
  same ~110 W and ~4.8 GHz. If it goes clearly higher, the gap is ours to find.
- **Idle reference for B1:** 28 W package and 48 °C with every core in `hlt` (F-0003). B1's exit is measured against
  this and against Linux's all-C-states idle (0008 Part A step 8).

## F-0003: CPU power management on 25G241: the Apple interface exists, and no existing AMD project uses it well (2026-12-07)

**Question (Orchestrator, phase 2 track B):** what does macOS give a real Intel Mac for CPU power management, what can
be provided for AMD through the same interface, and what do the existing AMD PM projects really do?

**25G241 kernel facts** (KDK `kernel` + dSYM, bench sysctl/ioreg, read-only, 2026-12-07; Apple binaries stay in the
Dell's gitignored `temp/`):
- **The pre-XCPM kext interface is still there and exported.**
  - `pmKextRegister` and `pmCPUControl` are exported in `com.apple.kpi.unsupported` (System.kext/Unsupported).
  - `pmKextRegister` requires version `0x66` (`PM_DISPATCH_VERSION` 102).
  - It **panics if `pmDispatch` is already set** (xnu `pmCPU.c`: "Attempt to re-register power management interface").
  - The `pmDispatch_t` layout in public xnu-12377 `osfmk/i386/pmCPU.h` matches the binary: `machine_idle` calls
    `*(pmDispatch+0x10)` = `MachineIdle` (field 3) when `pmInitDone && pmDispatch`, **otherwise `sti; hlt`**.
- **XCPM is off on this machine.**
  - `machdep.xcpm.mode` = 0.
  - `xcpm_bootstrap` sets `xcpm_mode = 0` for a CPU family/model it doesn't know. AMD_Vanilla forces
    `CPUFAMILY_INTEL_PENRYN`. (2026-12-12: the patch meant to do that, U14 in the B1 note, probably doesn't apply on
    25G241, because its `Base` has a trailing space. `machdep.xcpm.mode` = 0 is measured independently.)
  - XCPM's own dispatch table (`xcpm_register_dispatch_table`, which writes `pmDispatch`) is therefore expected to stay
    unregistered. **To confirm before anything calls `pmKextRegister`:** read `pmDispatch` through its symbol and
    refuse if it is non-NULL.
- **So today every idle CPU runs `sti; hlt` (C1).** That fits F-0001's 28–30 W package idle.
- **X86PlatformPlugin attaches to CPU0** (probe score 2000) but has nothing to manage: `CPUCStates` is 24 empty
  arrays, `CPUPStates` is empty, `CPUMaxNonTurboPState` = 1. ACPI_SMC_PlatformPlugin is not loaded. CPUFriend
  (BSD-3) only feeds data to these two plugins, so it is Intel-only and no use here.
- **No favoured-core scheduling on x86 macOS.** The x86 kernel ships the dualq/clutch scheduler. There is no edge/AMP
  scheduler, no ITMT/favoured-core symbol and no perfcontrol cluster type. A real Intel Mac with Turbo Boost Max 3.0
  cores gets no preferred-core steering from macOS either. **Parity verdict: X3D CCD-aware scheduling has no Apple
  mechanism, so Ryzentosh doesn't invent one.** What stays in scope is correct cache/CCD topology (fewer AMD_Vanilla
  cache patches), which the existing scheduler already uses.
- **Hardware-managed CPPC with an EPP hint has an Intel Mac analogue:** XCPM's HWP management (`xcpm_hwp_enabled`,
  EPP from power source / Low Power Mode). On AMD the counterpart is MSR CPPC (`CPPC_ENABLE` C001_02B1,
  `CPPC_REQ` C001_02B3). Nothing on macOS enables it today; the CPU runs firmware-default P-state control, and F-0001
  shows that boosts fine.

**Existing AMD PM projects** (survey of the source, not the READMEs; licences read from each LICENSE file):

| Project | Licence | What the code really does | Zen 4 evidence |
|---|---|---|---|
| trulyspinach/SMCAMDProcessor (AMDRyzenCPUPowerManagement) @029ef3a | BSD-3-Clause | `pmKextRegister` with only `MachineIdle`/`exitIdle`/`pmChooseCPU`, after unregistering any existing dispatch (`pmAMDRyzen.c:160-162`). At start, on every core with interrupts off, it writes 0xF0 to the C-state base-address MSR (C001_0073) and **sets HWCR bit 30** (IRPerfEn, for the instructions-retired counter C000_00E9 it reads) (`AMDRyzenCPUPowerManagement.cpp:127, 137-141, 555`). HWCR bit 25 (CpbDis) is written only from its boost switch (`setCPBState`, `:585-605`). `MachineIdle` has three compile-time variants (`pmAMDRyzen.c:263-295`): MWAIT hint 0x50, `sti; hlt`, and `sti; in ax, 0xF2; cli`, which is base + 2 once the base is 0xF0. None of the three macros is defined in any source file or Xcode build setting of the repo (`project.pbxproj`), so a build from the checked-in project has no halting instruction in `MachineIdle`. It steps P-states by writing PStateCtl from a 50–1200 ms timer. Symbols are resolved by its own kernel symbol walker. No `_CST`, no CPPC, no SMU | none (Zen 1–3 era; Dortania calls it unstable) |
| somestupidgirl/SMCAMDProcessor-personal (Droga fork) | BSD-3-Clause | README says Zen 1–5, CPPC "Yes". Code: `hlt` only, PM dispatch off, CPPC read-only (CAP1), EPP write is a no-op; writes 0xF0 to C001_0073 on every core ("disables C6 and deeper"); Zen 4 SMU mailbox addresses marked unverified in its own code | README claim **not backed by code** |
| DrogaBox/ryzenstatus-utils @ba44362 (`SMCAMDProcessor_Source/`) | BSD-3-Clause folder (trulyspinach + Droga) in a GPL-3.0 repo: **study-only** until audited | CC6 idle by an I/O read of the firmware's C-state base + 1, which a comment calls `_CST`'s CC6 port, without reading `_CST` (`AMDRyzenCPUPowerManagement.cpp:743-749`); takes over PM dispatch through `_pmUnRegister` (`:83`); MSR CPPC: CPPC_ENABLE, then CPPC_REQ with the user's EPP and limits (`:1430-1495`); AM5 SMU mailbox triples credited to ryzen_smu and ZenMaster (`:2199-2239`, PHASE2-PLAN) | none shown for idle savings; mailbox addresses unverified on Zen 4 |
| acidanthera/CPUFriend | BSD-3-Clause | Lilu hook feeding frequency vectors to X86PlatformPlugin/ACPI_SMC_PlatformPlugin | Intel-only |
| FlyGoat/RyzenAdj | LGPL-3.0 | SMU STAPM/PPT tuning for Ryzen Mobile on Linux/Windows | n/a (not macOS) |
| AppleOSX/UXTU4Unix | GPL-3.0 | user-space SMU access through DirectHW | n/a |

- **No project shows Zen 4 deep C-states, CPPC writes or measured idle savings on macOS.** The "fully working" claims
  for PM are not borne out by the code.
- The C001_0073 write in both SMCAMDProcessor variants moves the C-state I/O base. It isn't a documented "enable"
  path. Our design takes the C-state entry method from the firmware's own ACPI `_CST` (bridge 0008), not from these
  projects.
- **Correction (2026-12-07, Orchestrator's #15 investigators, checked by the Lead in the clones).** This finding said
  trulyspinach writes HWCR bit 25 and that its idle is a choice of MWAIT, `hlt` or port 0xF2. It writes bit 30 at
  start on every core, and bit 25 only from its boost switch. The I/O variant reads port 0xF2 after the base is moved to
  0xF0, but the repo defines none of the three idle macros. The investigators' wording, "bit 30, not 25" and "idles
  by reading 0xF2", goes further than the code: bit 25 is written too, and the 0xF2 path is one of three variants,
  none enabled in the checked-in build. The table row now says what the code does.
- **Update (2026-12-12, B1 RE note [re/B1-pm-interfaces.md](re/B1-pm-interfaces.md)).** Confidence is the note's.
  - **Kernel identity (high):** the KDK kernel's LC_UUID is `1291D44A-C0CD-3AC7-A9E4-CA2749B33959`, the same in its
    dSYM. It is also the bench's running `kern.uuid`, read in full on 2026-12-12 (earlier records had the prefix only).
    It is `kPinnedKernelUuid` in `src/model/KernelPins25G241.h`.
  - **`__DATA,__common` (high):** vmaddr 0xffffff8000c9e000, size 0x1bcda0, file-backed (S_REGULAR).
    - `_pmDispatch` 0xffffff8000e01ba8 (section +0x163ba8, 8-aligned, `pmDispatch_t *`).
    - `_pmInitDone` 0xffffff8000e01bb0 (+0x163bb0, `uint32_t`).
    - Both are 0 in the file. `pmCPUControl`'s only RIP-relative load, and `pmInitComplete`'s first one, resolve to
      `_pmDispatch`; `pmInitComplete`'s last store is `_pmInitDone`.
  - **The PM interface (high):** the setters and `getMaxIntDelay` are callable as soon as `pmKextRegister` stores the
    table, before `initComplete`, and concurrently (a CPU at IF=0 replaying early limits, an IOService thread at IF=1).
    Values are 32-bit ns, zero-extended; 0xFFFFFFFF means none. `MachineIdle` must return with IF=0. A NULL callbacks
    pointer panics (with the version-mismatch message).
  - **OpenCore overlap (high for the KDK, medium for the KC):** no applicable AMD_Vanilla patch or kernel quirk lands
    in any of the five pinned extents, `machine_idle`, `_cpu_number`, `_mach_absolute_time` or
    `__rtc_nanotime_read`. Not established: the KC layout, the runtime values (C0 measures them).

**Clean-room boundary (written before any study of non-copyable code):**
- Apple binaries (kernel, KDK kexts, frameworks): interface facts only (exported symbols, struct offsets, short
  disassembly excerpts as interop evidence). Nothing is translated into our code.
- BSD-3-Clause and MIT projects (SMCAMDProcessor and its fork, CPUFriend, RyzenHV): copyable with attribution, but
  **only after a license-auditor pass** on the exact files, recorded in PROVENANCE. Nothing has been copied so far.
- GPL/LGPL code (Linux amd-pstate/acpi_idle/kvm, RyzenAdj, UXTU4Unix, SVMDriver): facts only (register numbers,
  sequences confirmed against the AMD PPR/APM), never code. NootRX and NootedRed stay unread.

## F-0002: RyzenHV's native mode uses Apple's kernel path; its shipped extras are workarounds (2026-12-07)

**Question (Orchestrator, phase 2 track A):** does RyzenHV plug into Apple's own hypervisor path, so that unmodified
Hypervisor.framework and its clients work, or does it ship a replacement framework or shim?

**25G241 facts (KDK kernel + dSYM, KDK AppleHV.kext, bench sysctl/ioreg):**
- **The backend interface is `hv_support_kext`.** `hv_set_traps`, `hv_release_traps`, `hv_set_callbacks`,
  `hv_get_support`, `hv_ept_pmap_create`, `hv_disable` and `cpuid_features` are exported in `com.apple.kpi.private`.
  `host_vmxon` is in `com.apple.kpi.mach`.
  - `hv_set_traps` only checks that the trap slot is free (lock, slot, `KERN_SUCCESS` or 5). It does **not** check
    hardware support.
  - `hv_task_trap` and `hv_thread_trap` dispatch to the registered table with the current task's/thread's target.
- **Apple's backend is AppleHV.kext (`com.apple.driver.AppleHV`), and it is loaded on the bench today.**
  - It is the Intel VMX implementation: `hv_vmx_vm_t`, `hv_vmx_vcpu_t`, `hv_vmx_space_t` and an in-kernel APIC set
    (`hv_vlapic_t`, `hv_vioapic_t`, `hv_vatpic_t`).
  - It matches `IOResources` with `IOMatchCategory` "AppleHV" at probe score 0.
  - `AppleHV::start` does `enable_callbacks`, `enable_traps`, `map_hv_commpage`, `init_mitigations` and
    `register_sysctls`, with no VMX check, so on this AMD machine **AppleHV owns the trap table**. `kern.hv.*`
    sysctls exist; `kern.hv_support` = 0.
  - Its trap set (from its symbols): task traps `vm_create`, `vm_destroy`, `vm_map`, `vm_unmap`, `vm_protect`,
    `vm_sync_tsc`, `vcpu_create`, `vcpu_interrupt`, `vm_addrspace_create/destroy`, `vm_add/rem_io_notifier`,
    `vm_request`, `vm_intr_msi`; thread traps `vcpu_run`, `vcpu_run_until`, `vcpu_destroy`, `vcpu_invalidate_tlb`,
    `vcpu_enable/disable_managed_msr`, `vcpu_set_addrspace`, `vmx_vcpu_read_vmcs`, `vmx_vcpu_read_drs`,
    `vmx_vcpu_set_msr_access`.
  - **Client policy:** it checks the `com.apple.security.hypervisor` (and legacy `com.apple.vm.hypervisor`)
    entitlement through `IOUserClient::copyClientEntitlement`, and imports `cs_valid`, `csproc_hardened_runtime` and
    `sandbox_proc_has_sandbox`.
- **`kern.hv_support` is not a backend setting.**
  - It is `SYSCTL_INT(&hv_support_available)`, set once at boot by `hv_support_init()` = `vmx_hv_support()`.
  - That function checks CPUID.1:ECX.VMX, then reads IA32_VMX_BASIC/TRUE_PROCBASED/PROCBASED2 for EPT and
    unrestricted guest. On AMD the CPUID check fails first, so it is 0.
  - `hv_support_available` is **not exported** to kexts, but it is in the kernel's own symbol table (`S`).

**RyzenHV (MIT, `repositories/ryzen-hypervisor.framework` @99627c6, v0.7.9):**
- **Native mode (`rhv_hv=1`) is the Apple path.**
  - It registers its own task/thread trap tables and callbacks through `hv_set_traps`/`hv_set_callbacks`, so the real,
    unmodified Hypervisor.framework talks to it.
  - The core emulates a VMCS on top of a VMCB (VMX exit reasons, VMCS field codes and capability MSRs translated to
    SVM). That emulation is needed and is not a shim, because the x86 Hypervisor.framework ABI is VMX-shaped.
  - The older "shim" mode (`DYLD_INSERT_LIBRARIES`) is a framework replacement and is out of bounds.
- **Workarounds in the shipped native mode that do not pass the parity rule:**
  1. `kern.hv_support` is written by **decoding `hv_get_support()`'s machine code** for the variable's address. It is
     0 after every boot, so a **LaunchDaemon (`rhv autostart`) sets it from user space** once launchd has started it
     at boot and the kext is up, after the first readers can run (corrected 2026-12-08; it was "after login"). The
     boot-arg path is untested.
  2. It **evicts AppleHV** from the trap table at run time (`hv_release_traps` on Apple's live registration) and leaves
     AppleHV's callbacks registered.
  3. **Client patching:** `HvPatch.cpp` byte-patches Docker's HyperKit in process memory (CPUID-vendor and `verify_gla`
     branches), which requires `amfi_get_out_of_my_way=0x1`. Parallels needs an injected stand-in library
     (`hijack_patchonly.c`) that patches `prl_vm_app`/`libMonitor.dylib`.
  4. **Per-process behaviour by `p_comm`** (`com.docker.hyper*`, `prl_vm_app`): CPUID clean-up, LAPIC mapping, TPR
     shadow.
  5. **No entitlement check:** any local process can create a VM. AppleHV refuses unentitled clients.
  6. Not implemented: the in-kernel APIC, `hv_vm_space_*` (addrspace), the `vcpu_run_until` deadline. Known races are
     listed in NATIVE.md.
- **Evidence status on our platform:**
  - Author-verified only on a Ryzen 7 5800H with macOS 15.8.1. The author never tried macOS 26.
  - Issues on 26.x: #14/#15 (Apple Virtualization crashes, UTM boot-loops, 5900X, 26.7.1) and #13 (Docker fails, 7700,
    26.5.2).
  - So "fully working" is not established for Zen 4 or Tahoe, and the Virtualization.framework exit target is exactly
    where it fails. That fits the missing in-kernel APIC and addrspace traps.
- Forks: nofendian17/amdhv (MIT port, same trap-table route, claims a Zen 2 on 26.7.3, no test output). ilertnost/
  SVMDriver (GPL-3.0, frozen) concluded a kext can't do it without kernel patches. That is refuted by the trap-table
  route above (`hv_set_traps` doesn't check hardware support).

**Verdict:** RyzenHV's **native core plus trap front end is the Apple path** and is reusable (MIT, registry
`reuse: copy`). Its shim mode, client patching, per-process special cases, the code-decoding `hv_support` write, the
LaunchDaemon and the run-time eviction of AppleHV are **not** taken over.

The parity-way replacements (to be decided in ADR-0004):
- **Stop AppleHV from starting** with a personality in its IOMatchCategory "AppleHV" on IOResources at a higher probe
  score, the same mechanism as the v0.1 MCE block.
- **Register the traps once at start.**
- **Set `hv_support_available` in-kernel at start**, once SVM is usable on every CPU (resolved through its symbol,
  not by decoding code), so it is 1 from boot, as on an Intel Mac.
- **Enforce AppleHV's client policy** (entitlement and code-signing checks).
- **Add AppleHV's missing traps** (addrspace, io notifiers, MSI, in-kernel APIC) for Virtualization.framework.
- Third-party apps that refuse a non-Intel CPUID (HyperKit, Parallels) stay unsupported. Patching them is a
  workaround, and the hardware is locked.
- **Field reports (2026-12-07, r/Ryzentosh threads 1xiafzq, 1xjh342 and 1xioa07, via the #15 survey; notes in
  ownback/Ryzentosh#16) back this finding:**
  - On 25G241, Parallels 26.5.0 runs Windows 11 on a 5900XT only through RyzenHV's kext-plus-shim mode. That needs
    `rhv_enable_svm=1 rhv_allow_users=1 amfi_get_out_of_my_way=0x1` and per-app patches that "only match build 57613".
  - Turning AMFI off breaks DRM playback (Netflix); turning it back on loses the hypervisor. A native backend with
    AMFI on keeps both.
  - RyzenHV issue 4: UTM said "Virtualisation is not supported" until both RyzenHV switches were on, native mode
    (`rhv_hv=1`) and the separate sysctl write (`rhv_hv_sysctl=1`). Refined 2026-12-08: UTM's new-VM wizard enables
    "Virtualize" only if `VZVirtualMachine.isSupported`, which reads `kern.hv_support` (A0c Q1), so UTM depends on it
    through VZ. QEMU itself doesn't read the sysctl (ADR-0004 §2 item 1).
- **Later design (2026-12-07):** ADR-0004 replaces two items above. The address is found by decoding Apple's exported
  `hv_get_support()`, with a bounds check and a root-mount guard, not through a symbol (§3.2). VZ needs none of the
  missing traps (§4.3). A1 still implements address spaces, PIO notifiers and MSI, and the in-kernel APIC is A2's
  parity work.

## F-0001: The CPU boosts under macOS without CPU power management (2026-12-07)

**Question (Orchestrator, after the EFI#34 hardware run):** 24 busy threads reached only about 72 W and a few °C, so
does the 7900X3D fail to boost under macOS, which has no CPU power management for it (`machdep.xcpm.mode` = 0)?

**Answer: no, it boosts, single-core and all-core.** The low power came from the light test load, not from missing
boost.

**Method:**
- `tools/pcheck/cpufreq.c` measures the effective core clock from user space, with no kernel help.
- It runs a chain of dependent 64-bit ADDs, which retire at one per cycle on Zen, and times the chain with the TSC.
  The TSC runs at a constant `machdep.tsc.frequency` = 4400 MHz, the 7900X3D's base clock.
- Check on a known CPU (the Dell's i5-2520M, base 2.5 GHz): it reads 2998 MHz, which is that CPU's turbo.

**Bench measurement** (25G241, live EFI = USB #35 on CPU #34, boot 05:04:05Z; `p-checks.sh` @99fb2dd, run
05:06–05:08Z):

| Condition | Effective clock | PCPT | TCXc |
|---|---|---|---|
| Idle (after 20 s settle) | n/a | 28.6 W | 49.1 °C |
| 1 thread | **5268 MHz** | n/a | n/a |
| 24 threads, 60 s | **4947 / 4958 / 4974 MHz** (min / median / max) | 73.7–77.5 W | 62.4–63.6 °C |
| 20 s after the load | n/a | 29.8 W | 52.8 °C |

- Single-core: 5.27 GHz, against 5.6 GHz specified for the frequency CCD. The 5.27 is a sample; the scheduler may
  have placed the thread on the V-cache CCD (5.0 GHz class).
- All-core: 4.96 GHz, 13 % above base.
- Boost is the CPU's own logic (CPB/PBO, firmware-controlled), so it works without an OS driver.

**Why the power stays far below the 162 W PPT:**
- A one-instruction-per-cycle scalar chain (or `yes`) draws little power per core.
- PPT-level power needs a high-IPC or vector workload (e.g. AVX-512 FMA). That isn't measured yet, so whether macOS
  can reach PPT is **open**.

**What this means for the post-0.1 power-management work:** there is no boost gap to close. The gaps that remain open
(not measured yet) are where a PM driver could matter:
1. **Idle power and C-states.** Idle is 28–30 W package and about 49–53 °C Tctl. Compare with the Linux idle baseline
   (bridge 0007, `rapl` and `k10temp`): if Linux idles clearly lower, macOS isn't reaching deep C-states without CPU
   PM (AppleACPICPU without X86PlatformPlugin control).
2. **Preferred-core and CCD-aware scheduling (X3D).** macOS doesn't know which CCD has the V-cache or which cores are
   the fastest (CPPC highest-performance ranking). Linux and Windows steer threads with CPPC and AMD's drivers.
   Possibly a real performance gap for cache-sensitive or latency-sensitive work. This needs a benchmark per CCD
   (`cpufreq` pinned per core isn't possible from user space on macOS, so it needs kernel help).
3. **Sustained heavy load.** Does an AVX/FMA load reach PPT (about 162 W) and the expected all-core clock, as on
   Linux? This needs a vector load generator.
4. **Energy policy.** There's no EPP/CPPC desired-performance request, so the CPU runs at firmware defaults
   (performance-biased). That's fine for a desktop; it matters for noise and idle.

**Evidence:** the full `p-checks.sh` output is in the Orchestrator report of 2026-12-07 ~05:09Z. The tool sources are
`tools/pcheck/`.
