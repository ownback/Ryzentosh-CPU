# ADR-0002: B1, CPU idle states through `pmKextRegister`

- Status: **Proposed; revision 3 (2026-12-08), re-checked by Fable: approve with nits, applied (§11). Revisions 4 and 5
  (2026-12-12) follow the bench runs (§11, §12 items 35 and 36).**
  - The Orchestrator merged it in CPU#9 (689f28e) and the implementation started (CPU#10). §12 records the
    decisions taken while implementing.
  - The kernel side is settled from the 25G241 kernel and KDK.
  - The firmware side is read from the board's own ACPI tables (BIOS 4005, §3.7) and the bench's registry (§3.5).
  - The Orchestrator approved where `_CST` is read from (§5.2, option a) and that B1 doesn't depend on Ryzentosh-ACPI#3
    (§5.8).
  - Review 1 (Fable) requested changes: two blocking items and ten should-fix items. Revision 3 applies all of them,
    and its re-check approved with nits, which are applied too (§11).
  - The Orchestrator ruled on 2026-12-08 that `pmDispatch` is read by decoding `pmCPUControl`, with no Lilu, as a
    recorded deviation that fails closed (§5.9 item 4, O8).
  - Bridge 0008 still owes the Linux idle numbers (the B1 target) and the C-state MSRs (O3, O4). They set the
    candidate's pass marks, not the design.
- Date: 2026-12-07 (revision 2: 2026-12-08; revision 3: 2026-12-08; revision 4: 2026-12-12; revision 5: 2026-12-12,
  the owner's decision that state 0 is entered by HLT, §11, §12 item 36)
- Deciders: Ryzentosh-CPU Lead (claude-opus-5-5/max), Root Orchestrator
- Plan: [PHASE2-PLAN.md](../PHASE2-PLAN.md) track B, step B1 (the first EFI candidate of phase 2)

## 1. Context

- Today every idle CPU runs `sti; hlt` (C1), because no power-management kext is registered. xnu's `machine_idle`
  falls back to `hlt` when `pmDispatch` is NULL (F-0003).
- B0 measured the cost on the bench: **28.3 W package and 48 °C at desktop idle** (F-0004).
- The firmware describes deeper idle states in ACPI `_CST`, and Linux on the same machine uses them through
  `acpi_idle`. On this board `_CST` sits on the firmware's processor devices `\_SB.PLTF.C000`–`C017` (§3.7), not on
  the `PRxx` objects that macOS's CPU driver binds to (§3.5). Bridge 0008 returns the idle W with all states vs C1
  only.
- macOS still has the pre-XCPM kext interface for exactly this job: `pmKextRegister`. AppleIntelCPUPowerManagement
  used it on older Macs; XCPM registers its own table through the same `pmDispatch` pointer.

## 2. Parity target

- A real Intel Mac on Tahoe idles in deep core and package C-states, chosen per idle period by XCPM's `MachineIdle`
  behind `pmDispatch`.
- Drivers bound the wake-up latency: `IOService::requireMaxBusStall` and `requireMaxInterruptDelay` reach the
  registered table through `ml_set_maxbusdelay`/`ml_set_maxintdelay`. In the 25G241 KDK these callers include
  AppleUSBXHCIPCI, AppleGFXHDA, IOUSBMassStorageDriver, AppleSDXC, IOAVBStreamingPlugin, IOGPUFamily and
  IOAcceleratorFamily2. A real Mac honours them; so must we.
- The PM layer also has hooks for timer deadlines and for real-time and urgent threads (§3.3). B1 leaves them NULL.
  That is a recorded parity gap (§7), and C8 measures it.
- The observable for "done" (numeric marks in §8):
  - package idle power measurably below the 28.3 W baseline, close to Linux's all-states number (0008 Part A step 8);
  - a latency request from a driver keeps idle in the shallow states while it holds;
  - timer lateness out of idle stays within the deepest state's exit latency (C8);
  - no regression in sleep/wake, sensors (P1–P8), MCE, boost clocks (F-0001), audio or stability (soak).
- Out of scope for B1: P-states, CPPC and EPP (B2, ADR-0003), the SMU, and topology (B3). Boost stays the hardware's
  (F-0001).

## 3. Kernel facts (25G241)

Sources:
- the KDK `kernel` + dSYM (DWARF) and its disassembly;
- public xnu `osfmk/i386/pmCPU.{c,h}`, `rtclock.c`, `cpu_topology.c` and `iokit/Kernel/IOService.cpp`;
- the xnu export lists;
- read-only bench sessions (ioreg, sysctl) on 2026-12-07 and 2026-12-08.

Addresses are from the 25G241 kernel (`kern.uuid` 1291D44A-…).

### 3.1 Registration

- `pmKextRegister(uint32_t version, pmDispatch_t *, pmCallBacks_t *)` is exported in `com.apple.kpi.unsupported`
  (`config/Unsupported.x86_64.exports`, with `_pmCPUControl`).
  - It starts with `cmpl $0x66, %edi` at 0xffffff80003efe54, so the version must be `PM_DISPATCH_VERSION` 102.
  - It **panics** on a version mismatch, on NULL callbacks, and when `pmDispatch` is already set ("Attempt to
    re-register power management interface--AICPM present in xcpm mode?").
- **A NULL table only fills the callbacks.** The table branch is skipped (`test rsi` at 0xffffff80003effaf;
  `pmCPU.c:999`). So `GetLCPU` and the other callbacks can be had before any table is registered, with no other
  effect.
  - The callbacks start with `setRTCPop` = `setPop` (0xffffff80003eb900), `GetLCPU` at +0x18 and `GetMyLCPU` at +0x38.
- `pmUnRegister` exists but is **not exported**. A table, once registered, stays for the life of the boot.
- With a table, `pmKextRegister` stores it, runs `pmCPUStateInit` if topology came early, and installs `pmIPIHandler`
  if set. It does not set `pmInitDone`: only `callbacks->initComplete()` does.
- Layout check against the 25G241 DWARF: `pmDispatch_t` is 0xe8 bytes (29 pointers, `MachineIdle` at +0x10,
  `pmCPUControl` at +0x40). `pmCallBacks_t` is 0xd8 (`initComplete` +0x10, `GetLCPU` +0x18, `GetMyLCPU` +0x38). Both
  match `pmCPU.h`.
- **Nobody registers today.**
  - `machdep.xcpm.mode` is 0. `xcpm_mode` is written only in `xcpm_bootstrap`.
  - `xcpm_init_complete` (0xffffff800040ba40) overwrites `pmDispatch` only when it is already non-zero.
  - No kext in the 25G241 KDK imports `_pmKextRegister` (AppleIntelCPUPowerManagement is gone; XCPM is in the kernel).
  - Review 1 checked only four kexts locally; the full KDK `nm` sweep is the Lead's (2026-12-07).
- **`pmDispatch` is reachable without Lilu.** It is an unexported `(__DATA,__common)` symbol (0xffffff8000e01ba8).
  The exported `pmCPUControl` (0xffffff80003ef8d0, 35 bytes) loads it with its only RIP-relative instruction,
  `movq 0xa122cd(%rip), %rax`, then calls field +0x40 or returns -1.

### 3.2 The idle path

- `machine_idle` (0xffffff80003ef1f0) runs with interrupts disabled. It calls
  `pmDispatch->MachineIdle(0x7FFFFFFFFFFFFFFF)` only when `pmInitDone && pmDispatch && MachineIdle`; otherwise it does
  `sti; hlt` and then `cli`. It re-enables interrupts at its exit, and it ignores `MachineIdle`'s return value. While
  idle, the CPU is exempt from TLB shootdowns (0xffffff80003ef26e). That is the real reason the tables and per-CPU data
  must be wired and never freed.
- So `MachineIdle` is entered with IF=0 and must return with IF=0. A pending interrupt is taken either in an
  `sti; hlt` window (like the default path) or at `machine_idle`'s own `sti`.
- On the first idle after `pmInitDone`, `machine_idle` replays any latency limit that was set before registration
  (`earlyMaxBusDelay`/`earlyMaxIntDelay`) through the dispatch table's setters, **still at IF=0**
  (0xffffff80003ef34b–ef385). The setters therefore follow the idle rules too (§5.6).
- The next timer pop of each CPU is recorded by `setPop` in its `x86_lcpu`: `rtcPop` (when the timer will fire) and
  `rtcDeadline` (what was asked). `rtcPop` is written only by its own CPU.
  - 25G241 DWARF: `x86_lcpu` is 0x98 bytes, with `cpu_num` +0x44, `state` +0x58, `rtcPop` +0x60, `rtcDeadline` +0x68 and
    `pmState` +0x90. It sits at +0x1590 in the per-CPU data. `setPop` loads the per-CPU data's address from `%gs:0`
    and stores `rtcPop` at +0x15f0 and `rtcDeadline` at +0x15f8 from it.
  - **"No timer armed" is `rtcPop == 0`.** `setPop(0)` and `setPop(EndOfAllTime)` clear the timer, record the pop as
    0 and the deadline as `EndOfAllTime` (`setPop` at 0xffffff80003eb900; public xnu `rtclock.c`).
  - `callbacks->GetMyLCPU()` returns the current CPU's `x86_lcpu`.

### 3.3 Every other field may stay NULL

Each kernel wrapper checks its field. With a field NULL, the kernel takes exactly the path it takes today with
`pmDispatch` NULL. Review 1 checked all 29 fields at every use, including `exitHaltToOff` in `acpi_sleep_kernel`.

| Field | Kernel default when NULL | Why it matters |
|---|---|---|
| `exitHaltToOff` | `KERN_SUCCESS` | `acpi_sleep_kernel` panics unless every CPU returns success before sleep |
| `exitHalt` | `KERN_INVALID_ARGUMENT` | CPUs restart the slow way (INIT/SIPI), as today |
| `pmCPUHalt` | `wbinvd; hlt` forever (offline, sleep) | sleep and CPU offline unchanged |
| `exitIdle` | send an IPI | wake-up of idle CPUs unchanged |
| `markCPURunning` | kernel sets `LCPU_RUN` | unchanged |
| `pmCPUControl` | returns -1 | X86PlatformPlugin, X86PlatformShim, IOPlatformPluginFamily, AppleHPET import it; they see no change |
| `pmIPIHandler` | `lapic_set_pm_func` not called | unchanged |
| `GetDeadline`/`SetDeadline`/`Deadline` | no PM deadline; `pmCPUGetDeadline` returns 0 | timers unchanged; **parity gap**, below |
| `pmTimerStateSave`/`Restore`, `markAllCPUsOff` | no-op | sleep path unchanged |
| `pmCPUSafeMode` | a pause/resume spin, not a no-op (`pmCPU.c:662-689`) | unchanged behaviour |
| `pmSetRunCount`, `pmChooseCPU`, `pmIsCPUUnAvailable` | scheduler defaults | scheduler unchanged |
| `pmThreadTellUrgency`, `pmActiveRTThreads` | no-op / FALSE | **parity gap**, below |
| `pmThreadGoingOffCore`, `pmInterruptPrewakeApplicable` | no-op / FALSE | unchanged |
| `getMaxSnoop` | 0 | no 25G241 kext imports `ml_get_maxsnoop` |

**The parity gap.** NULL keeps today's behaviour, but these hooks exist so that the PM layer can do two things:
- move a CPU's timer earlier to cover a deep state's exit latency (the deadline family);
- limit idle depth while real-time or urgent threads run (urgency and RT).

XCPM sits behind them on a real Mac. How much it compensates isn't public. With B1 as designed, a timer that fires
while a CPU is in C3 is served up to 350 µs late, and real-time threads don't limit idle depth. §7 records this, the
compatibility matrix gets rows for it, and C8 measures it. Closing it is B1.1 (§5.8).

### 3.4 Latency constraints

- `IOService::requireMaxBusStall(ns)` and `requireMaxInterruptDelay(ns)` go to `requireMaxCpuDelay`. It keeps one
  entry per requesting service, takes the minimum, and calls `ml_set_maxbusdelay(ns)` or `ml_set_maxintdelay(ns)`
  under a recursive lock. A value of `0xFFFFFFFF` means no restriction. Values passed on are the minimum or
  0xFFFFFFFF, never 0 (`IOService.cpp:8563-8650`).
- The current values are published on the platform expert as `IOPlatformMaxBusDelay` and
  `IOPlatformMaxInterruptDelay` = (ns, holder registry ID). Bench at idle: both "no restriction", holder 0.

### 3.5 CPU nubs and CPU numbers

- 24 `AppleACPICPU` nubs (AppleACPIPlatform, `IONameMatch` processor), with `IOCPUNumber` 0–23.
- Their providers are the `IOACPIPlatformDevice` nubs PR00–PR17, the `Processor ()` objects our SSDT-CPUR declares.
  They contain only `_STA`. AppleACPIPlatform binds `Processor ()` objects, not the firmware's ACPI0007 devices,
  which is why SSDT-CPUR exists.
- **`IOCPUNumber` is not xnu's CPU number** (review 1, blocking B1).
  - AppleACPICPU sets it from a start-order counter: `setCPUNumber(gNumCpu)` at AppleACPIPlatform 0xf500–0xf50c,
    incremented at 0xf5d9, with starts serialised by `processor-index` (0xf002–0xf028).
  - xnu numbers its CPUs by APIC ID (`cpu_topology_sort`, `cpu_topology.c:78-140`, called from
    `machine_routines.c:616-621`). On this board 22 of the 24 differ.
- **The provider's `processor-number` is xnu's number.** AppleACPIPlatform sets it from `cpu_to_lapic`
  (0xf537–0xf56e) before `registerService` (0xf5d3).
- The bench's providers (read-only, 2026-12-08), as `processor-number` / `processor-id` / `processor-lapic`, then
  `processor-index`:
  - PR00 = 0/0/0, index 0; PR01 = 2/2/2, index 1; PR0C = 1/1/1, index 12;
  - PR06 = 12/12/16, index 6; PR0B = 22/22/26, index 11; PR12 = 13/13/17, index 18; PR17 = 23/23/27, index 23.
  - So `processor-number` is the APIC-sorted xnu number, and on this board it equals the MADT UID (`processor-id`).
  - PR01's AppleACPICPU has `IOCPUNumber` 1, but it is xnu CPU 2.
- The IOACPIPlane unit addresses are the APIC IDs: PR00–PR0B = 0, 2, 4, 6, 8, A, 10, 12, …, 1A and PR0C–PR17 = 1, 3,
  …, B, 11, …, 1B.
- The firmware's own processor devices are published too: `\_SB.PLTF` (ACPI0010) has 24 registered
  `IOACPIPlatformDevice` children C000–C017 (ACPI0007, `_UID` 0–23). Nothing binds to them.
- `processor-id` and `_UID` name the same thing: the processor UID in the CPU's MADT entry (ACPI 6.5 §5.2.12.2).
  - A `Processor ()` object matches it through its ProcessorId, a processor device through `_UID`.
  - So PR01 (`processor-id` 2) is the CPU of C002, not of C001. A match by name index would pair the wrong CPUs.
  - UID 0 and 1 are the SMT siblings of one core (APIC 0 and 1), consistent with `_CSD`.
- `real_ncpus` is final before the first AppleACPICPU is published: every `ml_processor_register(FALSE)` call happens
  in the first start (0xf1de–0xf358).
- X86PlatformPlugin attaches to CPU0 with nothing to manage (empty `CPUCStates`, F-0003). B1 doesn't touch it.

### 3.6 CPU facts (native CPUID on the bench, read-only tool, 2026-12-07)

- Family 19h, model 0x61 (Zen 4 Raphael); no hypervisor bit.
- **ARAT = 1** (leaf 6 EAX bit 2): the local APIC timer keeps running in deep states.
- MONITOR = 1. MWAIT extensions EMX = 1 and interrupt-break IBE = 1 (leaf 5 ECX). CPUID already reflects HWCR's
  `MonMwaitDis`, so B1 doesn't read HWCR.
- Leaf 5 EDX = 0x11: MWAIT knows one C0 and one C1 sub-state, nothing deeper. So an FFH entry can only be C1 (hint 0x0
  is valid: the C1 sub-state count is 1). The deep states must come from SystemIO entries in `_CST`, which matches
  §3.7.
- TSC-deadline mode = 0, so xnu programs the local APIC timer in one-shot mode. `rtcPop` is still the time of the
  next pop. The TSC is invariant (Fn8000_0007 EDX bit 8).
- x2APIC isn't advertised on this firmware (leaf 1 ECX bit 21 = 0).

### 3.7 Firmware facts (BIOS 4005)

Read from the board's ACPI tables by the control plane's assumption check (cpu.md C2, 2026-12-07). The objects sit
inside `Scope (\_SB.PLTF.C000)` … `C017` (SSDT OEM table ID `AMD CPU`) and are the same on all 24 CPUs.

| Object | Content |
|---|---|
| `_CST` | A static `Name` with 3 states, Power 0 for all: |
| | C1: FFixedHW, bit width 2 (AMD), bit offset 2 (native C-state beyond HALT), address 0 (MWAIT hint 0x0), latency 1 µs |
| | C2: SystemIO 0x414, width 8, access size 1, latency 18 µs |
| | C3 (type 3): SystemIO 0x415, latency 350 µs |
| `_LPI` | The same three states with min residency 60/300 µs for C2/C3. Linux ignores `_LPI` on x86 and uses `_CST` (processor_idle.c:856-868, 990-993); so does B1 |
| `_CSD` | Coordination 0xFE (HW_ALL) over 2 processors: the two SMT siblings share one hardware-coordinated domain, so each logical CPU requests its own state and the hardware resolves the core's |
| Notify | Only `Notify (C0xx, 0x85)` (CPPC highest performance changed); no 0x81 ("C-states changed") anywhere |
| `_OSC`/`_PDC` | None in this SSDT. `_CST` is static, so the OS's capability bits can't change it |

- So C1 is MWAIT and the deep states are port reads, as §3.6 predicted from CPUID leaf 5. The FADT/`Processor ()`
  P_BLK isn't part of this: Linux uses P_BLK only when `_CST` is absent (processor_idle.c:480-483).
- **The FADT** is reachable from a kext through `IOACPIPlatformDevice::getACPITableData("FACP", 0)` (IOACPIFamily).
  25G241's AppleACPIPlatform implements it (`AppleACPIPlatformExpert::getACPITableData`). The registry no longer
  publishes an "ACPI Tables" property (bench, 2026-12-08).
  - A legacy FADT dump (BIOS version unconfirmed) shows PM1a_EVT_BLK 0x800, CST_CNT 0 and P_LVL2/3_LAT 101/1001.
  - So BM_STS (PM1 status bit 4) is expected at port 0x800. C0 logs the real value (O9).
- What actions 1 and 2 (ports 0x414/0x415) select in hardware, CC6 alone or CC6 plus package C6, is in C001_0294/0296
  (O4). B1 doesn't need it: it uses the states as the firmware describes them.

## 4. Linux ground truth

### 4.1 What bridge 0008 adds

Answered without it, from the firmware tables (§3.7):
- the `_CST` package of every processor;
- `_CST` doesn't depend on `_OSC`/`_PDC`;
- no Notify 0x81.

Still from 0008:
- the cpuidle states Linux actually uses (predicted: POLL, C1 "ACPI FFH MWAIT 0x0", C2 "ACPI IOPORT 0x414", C3 "ACPI
  IOPORT 0x415", 1/18/350 µs);
- idle W with all states vs C1 only, which is the B1 target;
- MSRs C001_0073 (C-state base address, predicted 0x413) and C001_0292/0294/0296 (C-state policy and configuration).

### 4.2 How Linux enters the states on Zen (torvalds/linux master, read 2026-12-07)

These sources are GPL-2.0 and **study-only**: nothing is copied. B1's code is written from this ADR, and its constants
are its own (§5.5). The sources are `drivers/acpi/processor_idle.c`, `arch/x86/kernel/acpi/cstate.c` and
`drivers/cpuidle/governors/teo.c`.
- **FFH** entries use MWAIT with the `_CST` hint and `ECX = 1` (an interrupt breaks the wait even with IF=0). The probe
  checks the hint's sub-state count in CPUID 5 EDX. If the probe fails, a C1 FFH entry falls back to HLT.
- **SystemIO** entries are a single `inb(port)`. The "dummy wait" read after it is Intel-only
  (`io_idle`: `if (boot_cpu_data.x86_vendor != X86_VENDOR_INTEL) return;`).
- **Type-3 states on Zen:** `bm_check = 1`, `bm_control = 0`.
  - So there is no cache flush and no ARB_DIS, but BM_STS is read before entry. If bus mastering was seen, BM_STS is
    cleared and the entry is demoted to the safe state.
  - Linux also sets BM_RLD once and leaves it set (processor_idle.c:390-397). Its comment says newer chipsets handle
    DMA during C3 themselves, and BM_RLD is a no-op there.
- **Timer:** with ARAT the local APIC timer keeps running and no broadcast timer is needed. Without ARAT Linux
  assumes the timer stops in C2 and deeper (and in C1 on CPUs with the AMD C1E bug).
- **Target residency** = exit latency × `latency_factor` (default 2).
- **`_UID`:** Linux requires an Integer `_UID` for a processor device.
- Linux enters every state with interrupts disabled and enables them after return, the same contract as xnu's
  `machine_idle`.

## 5. Decision

### 5.1 Shape

- A new PlugIn, `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext` (bundle `com.ryzentosh.cpu.pm`), next to
  the MCE block and the HV PlugIn. This is a deviation from PHASE2-PLAN (§5.9).
  - Reason: B1 is the first candidate that changes the idle path. As its own OpenCore `Kernel → Add` entry, the
    Orchestrator can switch idle states off alone without losing the sensors.
- Personality: `IOResources`, `IOResourceMatch` IOKit, `IOMatchCategory` RyzentoshCPUPM, `IOClass` RyzentoshCPUPM. It
  starts early and does all waiting on its own kernel thread (§5.2).
- Libraries, with no Lilu:
  - kpi.iokit (`waitForMatchingService`, `getMatchingServices`, `waitQuiet`);
  - kpi.libkern (`sysctlbyname`, an alias of `kernel_sysctlbyname`, ADR-0004 §3.2);
  - kpi.mach (`mach_absolute_time`, `kernel_thread_start`, `thread_deallocate`, `thread_terminate`,
    `current_thread`);
  - kpi.unsupported (`pmKextRegister`, `pmCPUControl`'s address, `getsectdatafromheader`, `ml_get_apicid`,
    `real_ncpus`, `cpu_number`);
  - **kpi.private, only for `_mh_execute_header` and `getsegbynamefromheader`**, which the bounds check needs to find
    the kernel's sections and its `__TEXT` vmaddr, as in ADR-0004 §3.2 (§12 item 3). It brings ADR-0004's delivery
    risk (§7);
  - kpi.bsd (`sysctl_register_oid`, §5.7), for its own `cstate` node and leaves only. The `machdep.ryzentosh` and
    `.cpu` parents belong to the main kext's `RyzentoshCPUSysctl` service (IOResources), which the PlugIn finds at
    run time over IOKit, with no link dependency: a first-publish notification, then
    `callPlatformFunction("RyzentoshCPUSysctlCpuList")` (N1, done in the A1 PR ownback/Ryzentosh#92; item 23,
    INTERFACES.md "sysctl");
  - `com.apple.iokit.IOACPIFamily` (`evaluateObject`, `evaluateInteger`, `getACPITableData`).
  - The kpi.bsd, kpi.mach, kpi.private and kpi.unsupported names were checked against the 25G241 symbol sets on
    2026-12-08. The kpi.iokit and kpi.libkern names follow xnu's export lists, and `getACPITableData` was checked in
    IOACPIFamily and AppleACPIPlatform (§3.7). `kclink` proves all of them at build (B1).
- Logging: os_log subsystem `com.ryzentosh.cpu`, category `pm`.

### 5.2 Start: wait, collect and parse

**`start()`** claims the single instance (compare-and-swap, as v0.1). It sets `CStatesPhase` = "waiting for
platform", retains the service for the worker, starts one kernel thread with `kernel_thread_start`, and drops the
thread reference (`thread_deallocate`). Then it returns.
- If the thread can't be started, `start()` releases the retain, publishes the refusal (§5.3) and still returns true,
  so that the reason stays visible in ioreg.
- Everything below runs on the worker thread. It may block for a long time in step 1, which thread calls aren't meant
  for.
- There is no notification handler, so there is no concurrency to lock against.

1. **Wait for the nubs B1 reads** (review 1, should-fix 3).
   1. `waitForMatchingService(serviceMatching("IOPlatformExpertDevice"))`, with no timeout.
      - It returns the root nub once that nub has finished matching. That is after AppleACPIPlatformExpert's
        `start()` has returned: the call waits for the matched state, which is set only after `probeCandidates`
        returns (public xnu `IOService.cpp`).
      - The worker releases the reference. A NULL result is a refusal.
   2. **The ACPI nub set is final at that point.** Both of the platform expert's namespace scans run inside its
      `start()`, and they register every nub they create before the expert registers itself (AppleACPIPlatform):
      - `scanNameSpace1` (called at 0xe97) → `foundACPICPU` → `configureNub` → `configureProcessor`, with
        `registerService` at 0x3417;
      - `scanNameSpace2` (called at 0x1055) → `foundACPIDevice` → `configureNub`, with `registerService` at 0x2d57;
      - the expert's own `registerService` at 0x10d3.
      On the bench, all 90 `IOACPIPlatformDevice` nubs are direct children of the expert.
   3. `waitQuiet()`, with no timeout, on every nub that AppleACPICPU's personality matches (`nameMatching("processor")`)
      and on every ACPI0007 nub. A quiet processor nub has finished matching, so its AppleACPICPU has started and has
      set `processor-number` on it (§3.5).
   - The wait covers only the nubs B1 reads. It doesn't wait for the rest of the machine: no PCI driver, no
     `IOResources` client, and not the busy count that keeps the root nub busy until kernelmanagerd has launched
     (public xnu `IOStartIOKit.cpp`).
   - There is no deadlock: `start()` returns before the worker waits, and the worker holds no busy count.
     `IOResources`, the PlugIn's provider, is itself a child of the root nub (bench, 2026-12-08). That is one reason
     the worker doesn't wait on the root nub (alternative L).
   - There is no timer. If a processor nub never goes quiet, nothing registers, and ioreg shows the phase.
2. **Collect the CPUs.** For every `AppleACPICPU`, read its provider's `processor-number` n, `processor-id` p and
   `processor-lapic` a.
   - **Tables are keyed by n, xnu's CPU number, never by `IOCPUNumber`** (§3.5).
   - §5.3 step 3 checks the set.
3. **Where each CPU's `_CST` comes from** (option a, approved by the Orchestrator on 2026-12-08). For CPU n, the first
   of these that applies:
   1. `_CST` on the provider itself, if it has one. That is a real Mac's layout, and a future SSDT could add one.
   2. Otherwise `_CST` on the ACPI0007 device whose `_UID` equals p (§3.5).
      - The candidates are the services matching the name "ACPI0007".
      - Each candidate's `_UID` comes from `evaluateInteger("_UID")`. A non-Integer `_UID` doesn't match, as in Linux.
        Revision 2's string-property fallback is dropped.
      - No path is hard-coded, so another firmware's device names work too.
   3. Otherwise C1 = HLT for that CPU, which is today's behaviour.
   - Zero or two matching devices count as "no `_CST`" for that CPU, and the log line says which.
   - On this board every CPU takes step 2, and CPU 2 (PR01) reads C002's `_CST`.
4. **Parse** each `_CST` with Linux's rules (§4.2):
   - Count first. Then per entry: a Register buffer with one Generic Register descriptor, Type 1–3, Latency (µs) and
     Power (mW).
   - FFH (space 0x7F) with class "native C-state beyond HALT" (bit offset 2) → MWAIT with the hint in Address. The
     vendor code in Bit Width (2 = AMD here) isn't checked, as in Linux.
   - SystemIO (space 1) → port read.
   - A C1 entry that can't use MWAIT → HLT.
   - States are sorted by latency. Malformed entries and duplicates are dropped and logged. A duplicate has the same
     type, entry method and register as an earlier kept entry, and the first one is kept. No more than 8 states.
   - "Deeper than C1" means ACPI type 2 or 3.
5. **Read the FADT once:** `getACPITableData("FACP", 0)` on CPU 0's provider (§3.7). It returns the whole table,
   header included. A table that can't be read is a refusal, because `CST_CNT` (below) can't be checked without it.
   - From it come the PM1a and PM1b status ports for BM_STS. These are the X_PM1x_EVT_BLK addresses when the table is
     long enough to hold them and they are non-zero, else PM1x_EVT_BLK. The PM1a control port (X_PM1a_CNT_BLK or
     PM1a_CNT_BLK) is taken the same way, only to log BM_RLD (§5.5).
   - `CST_CNT` (offset 95) is read and logged. If it is non-zero, the firmware expects the OS to write it to `SMI_CMD`
     before it uses `_CST` (ACPI 6.5 §5.2.9; Linux does that write). B1 writes no `SMI_CMD`, so a non-zero `CST_CNT`
     is a refusal. The bench's is expected to be 0 (§3.7; C0 confirms it).
   - **Every type-3 state is dropped if** the FADT is hardware-reduced (flags bit 20), the PM1a block isn't SystemIO,
     its address is 0, or PM1_EVT_LEN is below 4 (no 16-bit status register) (review 1, should-fix 5).
6. **Then the gates** (§5.3). The per-CPU blocks are built only at §5.3 step 10, once the drops are known and the
   callbacks have given each CPU's `x86_lcpu` address.

- There is no P_BLK path. B1 never reads a `Processor ()` object's PblkAddress or the FADT's P_LVL ports (§5.8).

### 5.3 Registration gate (fail closed)

The steps run in this order, after §5.2. Any failure, here or in §5.2, stops the sequence:
- Nothing is registered. Step 4's callbacks-only call, if it already ran, has no other effect.
- Exactly one fault line names the check.
- The service publishes `CStatesRegistered = false` with `CStatesReason`, and no sysctl subtree is created.
- The rest of RyzentoshCPU keeps working, and the kernel's `hlt` idle stays.

1. **Build check, part 1, before any call into the PM interface.** Whole-function shape matches against the pinned
   25G241 bytes. RIP-relative displacements are masked. Every other displacement and every immediate is compared
   exactly. It uses the same decoder and bounds check as ADR-0004 §3.2: one helper in `src/model`, host-tested once.
   - `pmKextRegister`: its body, 0xffffff80003efe50–0xffffff80003f003c. (The `nm` span runs on through static helpers
     to `pmUnRegister`.)
     - It pins the version compare (`cmpl $0x66`) and the callback slot offsets, so a different build can't reach its
       panicking version check (review 1, should-fix 2).
     - It doesn't pin which function sits in each slot, because the slots are filled by RIP-relative `leaq`s. Step 5
       checks the ones B1 uses.
   - `pmCPUControl`: 35 bytes. Its single RIP-relative load gives `_pmDispatch`'s address (§3.1). The address must lie
     inside the kernel's `__DATA,__common`, found from `_mh_execute_header` through `getsectdatafromheader`.
   - The pinned bytes come from the KDK kernel. C0 confirms them against the running kernel, which OpenCore has
     patched with the AMD_Vanilla patches.
2. **`pmDispatch` reads NULL** through that address, **and `machdep.xcpm.mode` is 0** (`sysctlbyname`; an error is a
   refusal).
3. **The CPU set** (review 1, blocking B1), checked before any callback exists:
   - exactly n = 0 … `real_ncpus` − 1, each once;
   - every provider's `processor-lapic` equals `ml_get_apicid(n)`.
4. **`pmKextRegister(102, NULL, &callbacks)`**, after a check that the service is still active (`isInactive()`, §7
   Lifecycle). With a NULL table this only fills the callbacks (§3.1). It is the earliest point at which `GetLCPU`
   exists (review 1, blocking B2).
5. **Build check, part 2:** the functions in the callback slots B1 uses match their pinned shapes.
   - `setRTCPop`, the kernel's `setPop`: it stores `rtcPop` and `rtcDeadline` at +0x15f0 and +0x15f8 of the per-CPU
     data (§3.2).
   - `GetLCPU`, the kernel's `pmGetLogicalCPU` (34 bytes): it returns the CPU's per-CPU data + 0x1590, or NULL
     (`leaq 0x1590(%rcx)` at 0xffffff80003ef652, `cmoveq` at 0xffffff80003ef65c).
   - `initComplete` (0xffffff80003f0080–0xffffff80003f00b8): it sets `pmInitDone`.
   - With the DWARF offsets, 0x1590 + 0x60 = 0x15f0 and 0x1590 + 0x68 = 0x15f8. So the `rtcPop` that `MachineIdle`
     reads through `GetLCPU(n)` is the field `setPop` writes. H3 tests that identity.
6. **`GetLCPU(n)` is non-NULL and `GetLCPU(n)->cpu_num == n`** for every n.
7. **ARAT** (CPUID 6 EAX bit 2). Without it, every state of type 2 or 3 is dropped.
8. **MWAIT usable**, if any table uses FFH. This needs:
   - CPUID 1 ECX bit 3 (MONITOR);
   - CPUID 5 ECX bits 0 and 1 (EMX, IBE);
   - a non-zero sub-state count in CPUID 5 EDX for the hint's C-state, as in Linux.
   Otherwise an FFH C1 becomes HLT, and deeper FFH entries are dropped. (Since revision 5 a type-1 MWAIT state 0
   becomes HLT anyway, §12 item 36; this rule still decides the deeper FFH entries.)
9. **At least one CPU keeps a state of type 2 or 3** after the drops of §5.2 step 5 (FADT) and steps 7–8. Otherwise
   nothing is registered: C1 alone gains nothing over the kernel's `hlt`. This also covers "no usable `_CST`
   anywhere".
10. **Build the tables.** Identical tables are stored once and shared read-only. Each CPU gets a wired block, aligned
    to the largest monitor-line size (CPUID 5 EBX):
    - one monitor line reserved as its MONITOR target, never written;
    - the table pointer and the CPU's `x86_lcpu` address (from step 6) in their own line;
    - the counters (§5.5) in their own lines.
    The two latency limits are global, like the kernel's, in one wired line of their own that only the setters write
    (§5.6). Nothing here changes after registration except the counters and the limits.
11. **Immediately before registering**, the service is checked again (`isInactive()`), and `pmDispatch` is read
    again through the decoded address. It must still be NULL.
    - Only XCPM could fill it in the kernel, and its mode is 0 (§3.1).
    - A third-party kext registering between this read and the next step is the window every `pmKextRegister` caller
      has. It is accepted.
12. **`pmKextRegister(102, &dispatch, &callbacks)`, then `callbacks.initComplete()`.**

After step 12:
- **It is never undone:** `pmUnRegister` isn't exported.
- The sysctl subtree is registered (§5.7).
- The PlugIn stays loaded, as it does in every phase (§7 Lifecycle).
- Only one table is ever registered, even if IOKit makes more than one instance. The `start()` claim makes the second
  instance decline.

### 5.4 The dispatch table

Five fields are set: `MachineIdle`, `setMaxBusDelay`, `getMaxBusDelay`, `setMaxIntDelay`, `getMaxIntDelay`. Every
other field is NULL, so every other kernel path behaves as today (§3.3). The table is a constant object in the kext's
wired data.

### 5.5 `MachineIdle`

Contract:
- It runs on the idling CPU with IF=0 and returns with IF=0.
- It takes no locks. It doesn't block, allocate or log, and it calls nothing but `cpu_number` (to find its block) and
  `mach_absolute_time` (audited by H7). Both are short lock-free leaf functions.
- It touches only its CPU's wired block and the shared constant tables.
- It may run on any CPU at any time after `initComplete`, including right after an S3 wake. The tables survive sleep
  in memory, and the C-state MSRs are the firmware's to restore, as on Linux.
- **Defaults** (review 1, should-fix 6):
  - A CPU whose table pointer is NULL does `sti; hlt; cli`, the kernel's own default.
  - C1 is always allowed, even under a latency limit below its exit latency: C1 is what the kernel does without us.
  - The initial limit is "none" until a setter stores one.

Choosing a state:
1. `now = mach_absolute_time()` (nanoseconds on x86). `rtcPop` is read from the CPU's `x86_lcpu`, whose address its
   block holds (§5.3 step 10). The budget depends on it:
   - `rtcPop == 0`: no timer is armed, and the budget is unbounded (§3.2);
   - `rtcPop ≤ now`: the budget is 0;
   - otherwise the budget is `rtcPop − now`.
2. `limit = min(maxBusDelay, maxIntDelay)` in ns. A state deeper than C1 is allowed only if its exit latency is
   ≤ `limit`.
3. The target residency of a state is 2 × its exit latency (Linux's factor): 36 µs for C2 and 700 µs for C3 on this
   board. B1 doesn't use the firmware's `_LPI` residencies (§3.7).
4. **Candidate:** the deepest allowed state whose target residency is ≤ the budget.
5. **Predictor** (revision 4, §12 item 35; it replaces the hit/early pair and its halving). These constants are
   B1's own, so H2 can be written first.
   - Each CPU keeps, for each state s ≥ 1, a 2-bit saturating miss counter `m[s]` in 0..3, zero at start. Zero
     means allowed, so a zeroed block is a valid boot state.
   - **Choice:** c is the step-4 candidate. s = c; while s ≥ 1 and `m[s]` ≥ 2, s steps down to the next shallower
     state (skipping states of a type the current choice excludes, as in step 6's re-choice). State 0 is never
     stepped over.
   - **Update on wake:** d is the measured idle time (exit − entry, `mach_absolute_time`). For every s in 1..c, where
     c is the candidate recorded at entry (of the first choice, before any step-6 re-choice), not the state entered:
     if d < the target residency of s, `m[s]` = min(3, `m[s]` + 1); otherwise `m[s]` = max(0, `m[s]` − 1).
   - So every wake judges every state the budget and limit allowed, whether it was entered or not. A state that one
     early wake stepped down is released by the CPU's next long sleeps, not by a halving every 32 wakes. From a
     saturated counter, two long sleeps allow the state again.
6. **Type 3 only:** read BM_STS (16-bit `inw` of the PM1a status port, and PM1b if present). If bit 4 is set:
   - write `0x0010` to that port to clear it. The register is write-1-to-clear, so the other status bits are
     untouched;
   - choose again with steps 4–5 over the type-1 and type-2 states only.
   There is no ARB_DIS and no WBINVD (Zen, §4.2).

**BM_RLD (decided, review 1 should-fix 5): not written.**
- Linux sets it as a legacy-chipset measure that its own comment calls a no-op on newer chipsets (§4.2).
- PM1_CNT belongs to AppleACPIPlatform (SCI_EN, and SLP_TYP and SLP_EN at sleep). A read-modify-write from a kext
  could race it.
- B1 logs BM_RLD's value once at start, read-only. If the candidate shows bus-master stalls out of C3 (C3, C10, O5),
  this is revisited.

Entering it:
- HLT: `sti; hlt; cli`, the same as the kernel's default. State 0 is always entered this way or by a port read, never
  by MWAIT (revision 5, §12 item 36).
- FFH: MONITOR on the CPU's reserved line, then `MWAIT(hint, ECX = 1)` with IF=0.
- SystemIO: `inb(port)` with IF=0.
- Afterwards it reads `mach_absolute_time` again, adds the delta to that state's per-CPU usage and time counters, and
  updates the miss counters of states 1..c from it (step 5).

### 5.6 Latency constraints

- The setters store the value atomically, and `MachineIdle` reads it on every entry. Both `0xFFFFFFFF` and the
  kernel's `DELAY_UNSET` mean no limit. The getters return what was stored.
- The setters also run inside `machine_idle`'s early-limit replay with IF=0 (§3.2). So they follow `MachineIdle`'s
  rules: an atomic store, no lock, no call.
- Effect: while AppleUSBXHCIPCI or AppleGFXHDA holds a bus-stall limit below the deep state's exit latency, the CPUs
  stay in the shallow states. This is the parity behaviour from §2.

### 5.7 Observability

- At start, os_log shows:
  - the parsed `_CST` with where it came from (the provider, or the matched device's path), as one line when all CPUs
    agree;
  - the FADT ports and BM_RLD;
  - the CPU map (n, p, a);
  - the gate results and the registration.
- The service carries `CStatesPhase`, `CStatesRegistered` and, on refusal, `CStatesReason`.
- After registration only, a read-only sysctl subtree `machdep.ryzentosh.cpu.cstate` gives the state table and the
  per-state usage and time, summed over CPUs.
- An IOKit property `CStates` on the service shows the same for ioreg, plus each CPU's usage per state, so a CPU that
  never leaves C1 shows up.
- Each CPU's entry in `CStates` → `CPUs` also shows why its entries went shallower than its deepest state (revision
  4). Each is a single-writer counter in the CPU's own block, counted once per entry at most:
  - `BudgetCapped`: the step-4 candidate was shallower than the deepest state because of the budget. The next deeper
    state's exit latency was within the limit, but its target residency was over the budget.
  - `LimitCapped`: the same because of the latency limit. The next deeper state's exit latency was over the limit
    (checked first, so an entry capped by both counts here).
  - `PredictorStepDowns`: an array, one per state: entries on which step 5 stepped over that state.
  - `BMDemotions`: type-3 picks re-chosen because BM_STS was set (step 6).
  - The caps are taken from the first choice. A step-6 re-choice adds its own step-downs.
- `CStatesGate` carries `WorkerStartNs` (the worker thread's start) and, after a registration, `RegisteredAtNs`
  (right after step 12's `initComplete` returns). Both are `mach_absolute_time`, nanoseconds since boot on x86, so C1's
  time from boot to registration is exact.
- There is no timer and no polling: the counters are read only when someone asks.

### 5.8 What B1 does not do

- No P-state stepping, CPPC or EPP (B2), and no SMU.
- **No P_BLK.** B1 never reads a `Processor ()` PblkAddress or the FADT P_LVL ports. So the open question about
  SSDT-CPUR's PblkAddress 0x810 (Ryzentosh-ACPI#3, where 0x810+4 = 0x814 isn't a C-state port on this board) doesn't
  touch B1. The Orchestrator stages that fix in its own candidate boot, never together with B1, so either change can
  be judged alone.
- **No SSDT change.** B1 reads the firmware's own `_CST` where it is (§5.2).
- **No MSR writes**: no C-state base-address change like SMCAMDProcessor's C001_0073 write, and no CC6 enable bits.
  **No PM1_CNT write** (BM_RLD, §5.5). The only port writes are the `_CST` entry reads and BM_STS's write-1-to-clear.
- **No deadline, urgency or RT hooks yet** (the §3.3 parity gap). Implementing them is **B1.1**, after B1 passes:
  - `SetDeadline`, to move a timer earlier by the exit latency;
  - `pmThreadTellUrgency` and `pmActiveRTThreads`, to cap the depth while urgent or RT threads run.
  C8's baseline decides how much of that is needed.
- No `exitIdle` wake without an IPI, and no `pmCPUHalt` deep offline state.
- No boot-args, no polling, no user-space helper. The dry-run build of C0 is a separate test-only build, not a
  switch.

### 5.9 Deviations from PHASE2-PLAN

PHASE2-PLAN's B1 bullet is updated in the same PR to match. Recorded here as review 1 asked (should-fix 8):
1. **A separate PlugIn** instead of the main kext's plugin-owning instance, for rollback granularity (§5.1).
2. **`rtcPop` instead of `pmCPUGetDeadline`.** `pmCPUGetDeadline` calls our own `GetDeadline` hook and returns 0
   while it is NULL. `rtcPop` is the kernel's own record of the next pop (§3.2).
3. **C1 stays `hlt`, as PHASE2-PLAN says** (revision 5, the owner's decision of 2026-12-12; §12 item 36). Revisions
   1–4 deviated here: C1 was MWAIT hint 0, as the firmware's `_CST` says and Linux does. On the bench that held the
   package about 5 W above the kernel's `hlt` idle, so the deviation is withdrawn. The C1's `_CST` latency is kept.
4. **`pmDispatch` is read by decoding `pmCPUControl`**, instead of "through the symbol" with Lilu. Accepted by the
   Orchestrator on 2026-12-08 as a deviation that fails closed (O8).
   - The reasons are ADR-0004 §3.2.2's: no Lilu dependency, and no TooLate case or second asynchronous event to latch.
   - Here it is a read, not a write.
   - The decode has the same guards: an exact shape match on the pinned build, section bounds, and fail closed.

## 6. Alternatives considered

| Option | Verdict |
|---|---|
| A. Set the CC6 enable for the HLT action in MSR C001_0296, so plain `hlt` enters CC6 | Rejected. It overrides a firmware setting `_CST` doesn't describe, makes every halt pay the deep exit latency, and can't honour driver latency limits. It is a "magic MSR" workaround. |
| B. A fixed idle routine (compile-time MWAIT, `hlt` or a port read; SMCAMDProcessor) | Rejected. It ignores the firmware's `_CST`, and moving C001_0073 is undocumented (F-0003). |
| C. B1 inside the main kext's plugin-owning instance (PHASE2-PLAN) | Rejected for rollback granularity (§5.1). |
| D. Register without reading `pmDispatch`, relying on `machdep.xcpm.mode` alone | Rejected. A third-party PM kext registering first would turn our call into a boot panic. |
| E. Also implement `pmCPUHalt`/`exitHalt` (deep offline, fast restart) or `exitIdle` (MWAIT wake without IPI) | Deferred. They change the sleep and offline paths and give nothing at desktop idle. |
| F. A Linux-style per-CPU idle thread or cpuidle framework | Not applicable. xnu's idle loop already calls `MachineIdle`; that is the Apple interface. |
| G. `_CST` forwarders on the `PRxx` objects in SSDT-CPUR (option b) | Rejected (Orchestrator, 2026-12-08). B1's candidate boot would need an ACPI change, so two changes would be judged at once. Our SSDT would also carry a second copy of firmware data (the forwarders' targets) that has to follow every BIOS update. SSDT-CPUR's MADT list is already one such copy, and G would add another. §5.2 still takes a provider `_CST` first, so a future forwarder would simply win |
| H. Pair `PRxx` with `C0xx` by name index, or hard-code `\_SB.PLTF.C0xx` | Rejected. The IDs aren't in name order (PR01 is the CPU of C002, §3.5), and paths differ between firmwares. Matching `processor-id` to `_UID` is the ACPI rule and works for any naming |
| I. Read `pmDispatch` through Lilu's symbol resolver (revision 2) | Rejected (Orchestrator, 2026-12-08; O8) in favour of the decode (§5.3, §5.9). Lilu adds a dependency, a TooLate case and an asynchronous latch for a read the decode does in place |
| J. An event-driven join (publish notifications for both sides, commit when complete) | Rejected. It still needs a decision point for a CPU with no device, which only a quiet point gives. One wait for quiet is simpler: no lock and no notifier to remove |
| K. Key tables by `IOCPUNumber` (revision 2) | Wrong: it is AppleACPICPU's start order, not xnu's CPU number (§3.5, review 1 B1) |
| L. Wait for the root nub to be quiet (revision 3 as first written) | Rejected after the re-check. `IOResources`, the PlugIn's own provider, is a child of the root nub, and the root nub stays busy until kernelmanagerd has launched. So B1 would wait for user space and for every `IOResources`-matched driver, none of which it reads. §5.2 step 1 waits only on the processor and ACPI0007 nubs |

## 7. Consequences and risks

- **An idle-path bug can hang the boot or the machine.** Mitigations:
  - the registration gate and the build check, which fail closed;
  - the `hlt` fallback on any doubt;
  - no MSR writes;
  - the C0 dry run before the first registering boot;
  - the first boot is a candidate through the Orchestrator's USB rollback;
  - the PlugIn's own `Kernel → Add` entry.
- **Deep states add wake latency.** Driver limits are honoured (§5.6). Audio, USB and timer tests are in the test plan.
- **Parity gap: timers and real-time threads** (§3.3).
  - A timer that fires in C3 is served up to 350 µs late, and RT threads don't cap the depth.
  - It gets two compatibility-matrix rows: "idle timer accuracy" and "RT-thread idle limit". They stay open until
    B1.1 or C8's numbers show no difference from C1-only.
  - The predictor lowers the exposure, because a timer due within 700 µs never lets a CPU into C3. It doesn't close
    the gap.
- **The local APIC timer must keep running in deep states.** That is the ARAT gate.
- **Private dependencies:**
  - the decode of `pmCPUControl` for `_pmDispatch`;
  - the version 102 contract;
  - the `x86_lcpu` offsets (`cpu_num`, `rtcPop`).
  The build check (§5.3 steps 1 and 5) verifies all three against the pinned build's bytes at run time. Any other
  build fails closed (C7). Each new pinned macOS build gets the same checklist as ADR-0004's write.
- **kpi.private from a non-Apple kext** (only for `_mh_execute_header`, §5.1). OpenCore injection links it, but an
  Auxiliary KC install through `kmutil` may refuse it. Delivery stays OpenCore injection, as for ADR-0004 (§7 there).
- **The processor and ACPI0007 nubs must go quiet** before B1 decides (§5.2 step 1). If one stayed busy for good,
  nothing would register. The phase shows it in ioreg, and C1 records the time from boot to registration.
- **`_CST` can't change at run time on this board.** It is a static `Name`, and the AML has no Notify 0x81 (§3.7), so
  B1 reads it once. If a future BIOS adds a Notify 0x81, that is a follow-up.
- **The `_CST` lookup depends on `processor-id` and `_UID`** (§5.2). Both follow the ACPI rule rather than a private
  detail, and a firmware whose `_UID`s break the rule would mislead Linux the same way. Zero or duplicate matches give
  HLT for that CPU, logged.
- **Identical tables hide pairing bugs.** On this board all 24 states are identical (§3.7), so a wrong pairing would
  still pick the same table. §5.3 step 3's APIC cross-check, step 6's `cpu_num` check and H4 cover the CPU identity
  that the tables are keyed by. The per-CPU counters (§5.7, C1) show that every CPU uses its table.
  Review 1 found that revision 2's H4 passed while proving nothing about the CPU that uses the table.
- The PlugIn never unloads (Lifecycle, below). A new build needs a reboot, as with any boot-time kext.

### Lifecycle (review 1, should-fix 9)

- **The PlugIn stays loaded for the life of the boot.** Its kmod stop routine always returns `KERN_FAILURE`, the
  pattern v0.1's main kext already uses (`src/kext/kmod_info.c`). The reasons:
  - After registration, the kernel calls into the PlugIn, and a registered table can never be withdrawn
    (`pmUnRegister` isn't exported).
  - Before the decision, the worker may be blocked in §5.2 step 1 for as long as the nubs stay busy. That rules out a
    thread call, which isn't meant to block without bound. The linked KPIs offer no way to join a kernel thread, so
    nothing could prove that the worker has left the PlugIn's code.
  - After a refusal, unloading a boot-time kext gains nothing, and a new build needs a reboot anyway.
- **The worker** is a kernel thread (§5.2). It holds a retain on the service, releases it when it is done, and ends
  with `thread_terminate(current_thread())`.
- **If IOKit terminates the service anyway** (an unload attempt terminates the services before the kmod stop
  refuses), `stop()` frees nothing. The worker's `isInactive()` checks before §5.3 steps 4 and 11 are best effort.
  They can race with termination, which is harmless: nothing is freed, and the worker holds its retain.
- **On a gate failure:** nothing is registered and no sysctl is created. The service keeps its fault properties.
- **After registration:** the dispatch table, the per-CPU blocks and the sysctl handler don't depend on the service
  object, and they are never freed. A terminated service would only remove the ioreg properties.
- There are no notifiers to remove: the design has none (§5.2).

## 8. Test plan

Tests come first: host tests are written before the code. Numeric pass marks are given where the measurement allows.

| # | Test | Where |
|---|---|---|
| H1 | `_CST` parser: a fixture of the BIOS 4005 package (§3.7), plus malformed packages (bad count, wrong types, missing register, unknown space, duplicates, more than 8 states) | host |
| H2 | State choice as a pure function: budget (`rtcPop` 0 = unbounded, past = 0), latency limit (a limit under 1 µs still allows C1; the initial limit is none), the predictor's constants (a 2-bit miss counter per state, stepped over at ≥ 2, judged on every wake for states 1..candidate), the closed-loop scenarios of §12 item 35, and BM_STS demotion (the choice re-runs over the type-1 and type-2 states) | host |
| H3 | Dispatch-table audit: exactly the five fields set; the struct sizes and offsets match the 25G241 DWARF; 0x1590 + 0x60 = 0x15f0 and 0x1590 + 0x68 = 0x15f8 (§5.3 step 5) | host |
| H4 | The join (§5.2) over a model of the bench's nubs, keyed by `processor-id` (the ACPI `_UID` the device must match; `processor-number` is xnu's CPU number, which the result is indexed by): CPU 2 (PR01, p 2) → C002, CPU 1 (PR0C) → C001, CPU 12 (PR06, p 12, APIC 16) → C00C (`_UID` 12; the names are hex, §12 item 5). Also: a provider `_CST` wins over the device's; no matching device, or two, gives HLT with the reason; a non-Integer `_UID` doesn't match; the CPU set has a gap, a duplicate, an out-of-range number or an APIC mismatch → refusal | host |
| H5 | Every refusal (§5.2, §5.3) gives no registration and exactly one reason. The cases: a `kernel_thread_start` failure; a NULL from `waitForMatchingService`; a shape mismatch in `pmKextRegister`, `pmCPUControl`, `setPop`, `GetLCPU` or `initComplete`; an address outside `__common`; `pmDispatch` non-NULL at step 2 or step 11; `xcpm.mode` ≠ 0 or a `sysctlbyname` error; a gap, duplicate, out-of-range number or APIC mismatch in the CPU set; `GetLCPU(n)` NULL or a `cpu_num` mismatch; an unreadable FADT or a non-zero `CST_CNT`; no CPU keeping a state of type 2 or 3 (no `_CST` anywhere, or everything dropped by the FADT, ARAT or MWAIT checks); the service terminated before step 4 or step 11. The drops are tested on their own too: no ARAT removes types 2 and 3, and unusable MWAIT turns an FFH C1 into HLT. Also the single-instance claim | host |
| H6 | FADT reader, over whole tables including the 36-byte header (as `getACPITableData` returns them): FADT revision 1/2 (32-bit blocks) vs ≥ 3 (X_ blocks, used only when the table holds them and they are non-zero); a table too short for the X_ blocks; no PM1b. Type 3 dropped for: the hardware-reduced flag, a non-SystemIO PM1a, a PM1a address of 0, PM1_EVT_LEN < 4. An unreadable table or a non-zero `CST_CNT` → refusal | host |
| H7 | Build audit of the kext binary: `MachineIdle` calls nothing but `_cpu_number` and `_mach_absolute_time`, the four setters and getters call nothing, and none of them references a lock or allocator symbol | host (`make audit`) |
| B1 | Bench build: `make kext symbols kclink analyze`. Undefined symbols resolve against the KDK and the declared libraries, and `kclink` is the kmutil validation | bench |
| C0 | **Dry run**: a test-only build that runs §5.3 steps 1–10, including step 4's callbacks-only call, and stops before step 11, so no table is registered. Logged and in ioreg: the CPU map, every table, the FADT ports, `CST_CNT`, BM_RLD and every check's result. Pass: every check through step 10 passes; 24 CPUs and 24 ACPI0007 devices are found after the wait; the logged (n, p, a) map equals §3.5's table; the table every CPU points at (one shared table, `Tables`) equals §3.7; `CST_CNT` is 0; PM1a is 0x800 or the logged value is explained (O9). The pinned shapes match the running, OpenCore-patched kernel (rev 5: state 0 is entered by HLT, ADR-0002 §12 item 36; a rev-5 C0 would show state 0 as `hlt`) | candidate |
| C1 | Registration boot: registration logged, `machdep.ryzentosh.cpu.cstate` shows the table, and C2 and C3 entries increase on every one of the 24 CPUs (the per-CPU `CStates` property). The time from boot to registration is recorded | candidate |
| C2 | Idle power and residency: power from `b0-measure.sh`, residency from the `machdep.ryzentosh.cpu.cstate` counters and the per-CPU `CStates` property, 120 s after a 30 s settle. Pass (restated by the owner's decision of 2026-12-12, §12 item 36): **no regression against the matched `hlt` baseline (package idle ≤ 28.2 W + 0.5 W) and C3 ≥ 50% of idle time** at desktop idle; every CPU has non-zero C2 and C3 entries; the mean time per C2/C3 entry is ≥ that state's exit latency (a port read that returns at once shows up as a tiny mean). The earlier "≥ 3 W below 28.3 W" and "within 2 W of Linux" (item 30) can't be reached on this firmware and are withdrawn | candidate |
| C3 | Latency limit honoured: with a holder active (`IOPlatformMaxBusDelay` < 350 µs, e.g. HDMI audio or a USB transfer), two counter reads taken while the limit holds show zero C3 entries between them | candidate |
| C4 | Sleep/wake ×10. After each wake, residency and idle W return to C2's values. Also P1–P8 sensors, no MCE, no panics, and 1T/24T clocks within 1% (`cpufreq`) | candidate |
| C5 | 12 h soak with mixed load and idle: no hang, no panic | candidate |
| C6 | Rollback drill: the PlugIn's entry disabled → `hlt` idle, everything else unchanged | candidate |
| C7 | **Fail-closed builds**, like ADR-0004 T16: three test-only builds whose expected `pmKextRegister`, `pmCPUControl` or `setPop` shape differs from the kernel's. The first two fail before any PM call, the third after the callbacks-only call. Each boots with `hlt` idle, exactly one fault line naming the check, `CStatesRegistered = false`, and everything else working. The `GetLCPU` and `initComplete` mismatches take `setPop`'s path and are covered by H5 | candidate |
| C8 | **Timer lateness** (the §3.3 gap): a new `tools/pcheck/timerlat.c` measures `mach_wait_until` lateness at idle, 10 000 samples each at 1, 2, 5 and 10 ms, with B1 and with C1 only (entry disabled). Pass: at each interval, B1's p99 and maximum lateness exceed the C1-only run's by no more than the deepest allowed state's exit latency + 50 µs (400 µs here). The p50/p99/max figures become the matrix rows' baseline | candidate |
| C9 | A forced panic (the Orchestrator's usual method) while the CPUs idle in C3 reaches the panic log and the reboot | candidate |
| C10 | Audio and wake-heavy load: 30 min of HDMI and USB audio playback at idle with zero dropouts; a wake-heavy benchmark (24 threads with 1 ms timer loops) within 5% of C1-only throughput, at no more package power than C1-only | candidate |

## 9. Rollback

Disable the PlugIn's `Kernel → Add` entry, or boot the USB EFI. Nothing persists outside memory: no NVRAM, no MSR
changes.

## 10. Open items

| # | Question | Answered by |
|---|---|---|
| O1 | `_CST` contents per processor, and whether `_CST` depends on `_OSC`/`_PDC` bits | **Answered** from the BIOS 4005 AML (§3.7): three states, the same on all CPUs, static, no `_OSC`/`_PDC` |
| O2 | ARAT present | **Answered: yes** (native CPUID on the bench, §3.6) |
| O3 | Idle W with all states vs C1 only on Linux (the B1 target) | **Answered** by 0008 (2026-12-12): 36.3 W vs 40.4 W median, a 4.1 W saving (§12 item 30, FINDINGS F-0005) |
| O4 | C001_0296/0294: which C-state actions enter CC6 | Raw values from 0008 recorded (FINDINGS F-0005); decode pending (needs the family 19h model 61h PPR) |
| O5 | Does BM_STS get set at desktop idle (how often type 3 would be demoted)? | C2/C3 counters on the candidate |
| O6 | Any `Notify (PRxx, 0x81)` in the AML | **Answered: none** (§3.7; only 0x85 for CPPC) |
| O7 | Where `_CST` is read from, and whether B1 needs the PblkAddress fix | **Answered** by the Orchestrator on 2026-12-08: option a (§5.2); no dependency on Ryzentosh-ACPI#3 (§5.8) |
| O8 | `pmDispatch` by decoding `pmCPUControl` or through Lilu (revision 2)? | **Answered** by the Orchestrator on 2026-12-08: decode, no Lilu, a recorded deviation that fails closed (§5.9 item 4) |
| O9 | The bench FADT's PM1a/PM1b status ports (0x800 expected) | C0 |
| O10 | Does XCPM move timers earlier or cap depth for RT threads on a real Mac, and by how much? Not public | C8 measures our side; B1.1 closes what it shows |

## 11. Revision record

- **Revision 2 (2026-12-08).**
  - The draft read `_CST` on the `PRxx` provider, which has none. On this board B1 would have found no `_CST` and
    registered nothing (control plane assumption check, cpu.md flag 1).
  - §5.2 then took the provider's `_CST` first, then the ACPI0007 device whose `_UID` matches the provider's
    `processor-id`, then HLT. The bench's ACPI plane confirms both sets of nubs and the ID mapping (§3.5).
  - New: the firmware facts (§3.7, O1 and O6 answered); "no P_BLK" and "no SSDT change" (§5.8); alternatives G and
    H; host test H4.
  - Corrected: the `PRxx` providers are SSDT-CPUR `Processor ()` objects, not ACPI0007 devices.

### Review 1 (claude-fable-5-2/high, 2026-12-08, on 182b12c): request changes

The idle contract, the NULL-field table and the `_UID` rule held up against the 25G241 kernel. Confirmed:
- Q1, the ID rule and name matching;
- Q2, `real_ncpus` is final early;
- Q3, `machine_idle`'s contract and the TLB-shootdown exemption;
- Q4, all 29 fields are NULL-checked, and the setter values are never 0;
- Q5, nothing in §5.8 or the alternatives is a workaround.

Two items were blocking, ten should-fix, plus nits. The Lead verified each against the kernel, AppleACPIPlatform and
the bench before applying it.

- **Revision 3 (2026-12-08)**, finding → where applied:
  - **B1, `IOCPUNumber` isn't xnu's CPU number:** §3.5 (bench map), §5.2 step 2 (key by `processor-number`), §5.3
    steps 3 and 6 (the APIC and `cpu_num` checks), H4, alternative K.
  - **B2, revision 2's gate 6 ran before `GetLCPU` existed:** §3.1 (a NULL table fills the callbacks), §5.3 step 4.
  - **1, Lilu vs decode:** §3.1, §5.3 steps 1–2 and 11, §5.9 item 4, alternative I, O8. The value is re-read
    immediately before registering. The Orchestrator chose the decode (2026-12-08).
  - **2, registration could panic on another build:** the build check, §5.3 steps 1 and 5, and C7.
  - **3, a timing-dependent join:** §5.2 step 1, alternatives J and L.
  - **4, unrecorded parity gap:** §2, §3.3, §5.8 (B1.1), §7, C8, O10.
  - **5, type 3:** §5.2 step 5 (the FADT through `getACPITableData`; type 3 dropped if PM1a isn't SystemIO or the
    table is hardware-reduced; after the re-check an unreadable table is a refusal), §5.5 (BM_RLD not written, with the reasons), H6, O9.
  - **6, defaults:** §5.5 (no table → `sti; hlt; cli`; C1 always allowed; initial limit none), §5.6 (the setters at
    IF=0).
  - **7, predictor:** §5.5 step 5 (constants), §4.2 (the GPL sources are study-only).
  - **8, deviations:** §5.9, and PHASE2-PLAN's B1 bullet.
  - **9, lifecycle:** §7 Lifecycle. The worker is a kernel thread, and the PlugIn never unloads. The design has no
    notifiers or locks. (The re-check corrected the reasons, below.)
  - **10, tests:** H5–H7, C0, C7–C10, and numeric marks in C2–C4.
  - **Nits:**
    - `pmCPUSafeMode` is a spin (§3.3);
    - the unit-address order (§3.5);
    - HWCR is dropped and the leaf-5 EDX check added (§3.6, §5.3 step 8);
    - the `_UID` string fallback is dropped (§5.2);
    - no timer means `rtcPop == 0` (§3.2, §5.5);
    - the per-CPU block layout (§5.3 step 10);
    - G's reason is rewritten (§6).

### Re-check (claude-fable-5-2/high, 2026-12-08, on 22e799e): approve with nits

Both blocking findings and should-fix 1–8 are resolved; 9 and 10 were partly resolved (the lifecycle reasons and some
tests). The re-check raised six should-fix items and thirteen nits, all text or test-plan fixes. The Lead verified
each against the kernel, the symbol sets, the bench and GitHub before applying it:
- **`IOResources` is under the root nub.** On the bench it is a sibling of AppleACPIPlatformExpert under the
  `IOPlatformExpertDevice`. Revision 3's wait on the root nub would also have waited for kernelmanagerd and every
  `IOResources` client. §5.2 step 1 now waits for the root nub's matched state and then only on the processor and
  ACPI0007 nubs (the re-check's Q2 option). Alternative L records the old text.
- **kpi.private is linked** for `_mh_execute_header`, which only the Private set exports. §5.1 lists it, and §7
  records ADR-0004's delivery risk. The Lifecycle reasons are restated: the worker blocks without bound, a table can't
  be withdrawn, and no linked KPI joins a kernel thread.
- **C0 now runs through §5.3 step 10**, including the callbacks-only call, so the `setPop` shape and `GetLCPU` checks
  run on the dry run. New pass marks: the (n, p, a) map and `CST_CNT`.
- **The build check also matches `GetLCPU` and `initComplete`.** It states each shape's extent and compares non-RIP
  displacements and immediates exactly. 0x1590 + 0x60 = 0x15f0 links `GetLCPU` to `setPop` (H3).
- **FADT:** a non-zero `CST_CNT` is a refusal, because B1 writes no `SMI_CMD`, and so is an unreadable FADT, whose
  `CST_CNT` can't be checked. A PM1a address of 0 drops type 3 (H6).
- **Per-CPU counters** are in the `CStates` property. C1 and C2 require C2 and C3 entries on all 24 CPUs.
- Nits:
  - OverlordDev is added to the amdhv contributors (PROVENANCE, ADR-0004).
  - The gate order: the CPU set is checked before the callbacks, and the tables are built after the drops.
  - `GetLCPU` NULL and the other missing H5 cases are added.
  - The predictor: no saturation, a re-choice after BM_STS, and "duplicate" and "deeper" are defined.
  - `isInactive()` is called best effort.
  - The phase is set before the thread starts.
  - C3 needs zero C3 entries, and C8 is relative to C1-only.
  - The monitor line size comes from CPUID 5 EBX.
  - The symbol-set claim is narrowed to the sets that were checked.
  - In ADR-0004, the superseded #17 wording is marked and O17/O18 are reordered.
  - The pinned bytes are confirmed against the running kernel (C0).
  - §5.2 step 1's assumption is now a fact, with the scan addresses.

Models: design, kernel facts and revisions 2 and 3 by claude-opus-5-5/max (Lead); review 1 and the re-check by
claude-fable-5-2/high (reviewer). No code yet.

- **Revision 4 (2026-12-12, bench C2 finding)**, finding → where applied (details in §12 item 35):
  - **The predictor locked states out:** §5.5 step 5 is rewritten. A 2-bit miss counter per state, judged on every
    wake for states 1..candidate, replaces the hit/early pair and its halving.
  - **The cause wasn't visible in ioreg:** §5.7 adds `BudgetCapped`, `LimitCapped`, `PredictorStepDowns` and
    `BMDemotions` per CPU.
  - **C1's boot-to-registration time was approximate:** §5.7 adds `WorkerStartNs` and `RegisteredAtNs` to
    `CStatesGate`.
  - **The H4 wording:** the join is keyed by `processor-id` (ACPI `_UID`), not `processor-number` (§8 H4, TESTPLAN).
  - Unchanged: state 0 is still MWAIT C1 on the bench (HLT vs MWAIT for C1 may follow from the baseline data), and
    steps 1–4 and 6.

- **Revision 5 (2026-12-12, the owner's decision on bench report 2)**, finding → where applied (details in §12 item
  36):
  - **MWAIT C1 held the package above the `hlt` floor** (33.1 W against 28.2 W; the `c1halt` build, state 0 by HLT,
    28.4 W with C3 at 77%): state 0 is entered by HLT, keeping its `_CST` latency (`ensureHaltC1`, §5.5 "Entering it",
    §5.9 item 3 reverted to PHASE2-PLAN's "C1 stays `hlt`"). The test-only `c1halt` build is removed.
  - **Item 30 compared unlike references** (Linux's C1-only run was MWAIT C1, not HLT): §8 C2's pass mark is restated
    as no regression against the matched `hlt` baseline (≤ 28.2 W + 0.5 W) and C3 ≥ 50%.
  - **The review's S2, N1 and S1:** MachineIdle's per-entry sequence is one model function the tests call
    (`chooseIdleState`); a state's step-down counts once per entry; S1's scenario is an H2 test (item 36).
  - **Cancelled by the owner** (no benchmark over 5 min): C5, C10's 30-min audio part, C4 ×10 (C4 is one sleep/wake
    done by the owner). C3, C6 and C9 are deferred to ownback/Ryzentosh#91.

## 12. Implementation notes (2026-12-08, CPU#10)

Decisions taken while implementing. None changes the design; they are recorded so that the code review can check the
code against them.

1. **The build check stores digests, not bytes** (§5.3 steps 1 and 5).
   - A pin is the function's DWARF extent, the offsets of its masked fields, and the SHA-256 of its bytes with those
     fields zeroed. The repository holds no Apple code bytes (licensing rule 7).
   - Masked are every RIP-relative disp32 and the rel32 of every direct call or jump that leaves the function; that is
     what §5.3 means by RIP-relative displacements. Internal branches, all other displacements and all immediates are
     hashed as they are.
   - `tools/kshape/gen_pins.py` derives `src/model/KernelPins25G241.h` from the KDK kernel and its DWARF, and
     `make shapes-check` re-derives it and compares (local only). The generator cross-checks:
     - `pmCPUControl`'s only mask resolves to `_pmDispatch`, 8-byte aligned inside `__DATA,__common`;
     - `pmKextRegister` stores `setPop`, `pmInitComplete` and `pmGetLogicalCPU` into callback slots +0x00, +0x10 and
       +0x18, and compares the version with 102;
     - `setPop` stores at +0x15f0 and +0x15f8 from `%gs:0`, and `pmGetLogicalCPU` adds 0x1590.
   - Extents (DWARF, end exclusive): `pmKextRegister` 493 bytes, `pmCPUControl` 35, `setPop` 108, `pmGetLogicalCPU`
     34, `pmInitComplete` 57. The Lead recomputed every digest from the kernel file with an independent parser.
   - Which of `setPop`'s two stores is `rtcPop` is read from the DWARF, so H3's identity for `rtcPop` and
     `rtcDeadline` is a consistency check. `GetLCPU`'s 0x1590 is read from its code.
2. **§5.3 step 5 also checks two decoded targets of `initComplete`.** Its first RIP-relative load must resolve to the
   same `_pmDispatch` address as `pmCPUControl`'s (step 1), and its final store (`_pmInitDone`) must lie inside
   `__DATA,__common`, 4-byte aligned. A mismatch is a refusal, like a shape mismatch.
3. **`getsegbynamefromheader` comes from kpi.private.** ADR-0004's condition 3 needs the `__TEXT` vmaddr of the
   kernel's in-memory header, and only the Private set exports that function (checked 2026-12-08). The library is
   already linked for `_mh_execute_header`, so §7's delivery risk is unchanged. §5.1 is corrected.
4. **Parser and drop details** (§5.2 steps 4–5, §5.3 steps 7–8):
   - A HALT entry's address is stored as 0, so two HALT C1 entries are duplicates. After the MWAIT→HALT fallback, a
     HALT state equal to an earlier one is dropped too.
   - An MWAIT hint beyond 32 bits is unusable, because it doesn't fit EAX.
   - A PM1b block that is present but isn't SystemIO, or whose address is above 0xFFFF, also drops type 3.
   - The predictor's step-down skips states above the current maximum type.
   - The FADT reader only reports the type-3 drop. The per-CPU pipeline applies it before gate 9.
5. **H4's example.** CPU 12 reads the `_CST` of the device whose `_UID` is 12. That device is `C00C`, because the
   names are hex (C000–C017 for UIDs 0–23). §8 is corrected.
6. **H7 and the stack protector.** Darwin's compiler guards every stack array of 8 bytes or more with
   `___stack_chk_guard` and `___stack_chk_fail`. `MachineIdle` and the four setters and getters therefore have no
   stack arrays, so H7's "calls nothing but `cpu_number` and `mach_absolute_time`" holds. The model's hot-path helpers
   are always inlined (`HotPath.h`) and have none.

Models: implementer claude-opus-5-5/high; Lead review claude-opus-5-5.

Added 2026-12-12 (CPU#10 part 3), from the B1 RE note ([re/B1-pm-interfaces.md](../re/B1-pm-interfaces.md)):

7. **The setters are live from step 12's `pmKextRegister`, before `initComplete`, and may run concurrently** (§3.2,
   §3.4, §5.6).
   - `ml_set_maxbusdelay`/`ml_set_maxintdelay` call the setter as soon as `pmDispatch` and the field are non-NULL, with
     no `pmInitDone` check. `ml_get_maxintdelay` likewise; only `ml_get_maxbusdelay`, `MachineIdle` and the replay wait
     for `pmInitDone`.
   - Two callers can overlap: a CPU at IF=0 in `machine_idle`'s early-limit replay, and an IOService thread at IF=1
     under IOService's latency lock. Both go through one atomic 64-bit store with no lock, so neither can tear or
     block the other. xnu's own last-writer race (a replayed early value can overwrite a newer IOService value) is
     inherited.
   - The values are a `uint32_t` ns from IOService, zero-extended. 0xFFFFFFFF means no restriction; `DELAY_UNSET` (all
     ones, 64-bit) is never passed but still means none.
   - The setters store the value as given, and the getters return it (§5.6). `MachineIdle` normalizes on every read
     (`normalizedLimitNs`), so the getters never report a value the kernel didn't pass. The limits line is
     initialised to "none" in step 10, before the call that makes the setters reachable.
8. **Extent ends.** §5.3 writes the extents with inclusive ends (0xffffff80003f003c, 0xffffff80003f00b8); item 1 and
   `KernelPins25G241.h` use exclusive ends (0xffffff80003f003d, 0xffffff80003f00b9). They cover the same bytes: 493
   and 57.
9. **C0 compares the full `kern.uuid`** with `kPinnedKernelUuid` (1291D44A-C0CD-3AC7-A9E4-CA2749B33959), exactly, all
   36 characters. §3.1 records only the prefix; the full value is the KDK kernel's LC_UUID and the bench's running
   `kern.uuid` (2026-12-12). It is a C0-reported check only. The registering build's gate stays the shapes of §5.3,
   which also hold on a kernel with another UUID but the same functions.

Added 2026-12-12 (CPU#10 part 3, round A), the gate runner (`src/model/PmGate.*`, `PmLatency.h`):

10. **The gate is model code over a platform of hooks.** `PmPlatform` is a struct of function pointers with a
    context, one per external call of §5.2–§5.3. The pins are injected (`PmGatePins`; `kPmGatePins25G241` in the
    build), so the host tests use synthetic functions and C7 can build a wrong pin. The C0 dry run is the template
    argument `PmGateMode::DryRun`: steps 11–12 are compiled only for `PmGateMode::Register`, so a dry-run build holds
    no call of the full `pmKextRegister`. Like the registering gate, the dry run stops at the first failure (a step-1
    mismatch must never reach step 4's call, which panics on another build's version check); later checks report
    "not run". Its `kern.uuid` comparison (item 9) runs after the checks, whatever their result.
11. **Refusal reasons beyond H5's list,** each with its own stable string (`pmGateReasonString`): `common-section`
    (`__DATA,__common` not found, or its slide fails), `block-buffer` (the injected buffer can't hold step 10's
    layout), and separate reasons for each of the five shapes, the two `initComplete` targets, `pmDispatch` at step 2
    and at step 11, and `isInactive()` before step 4 and before step 11.
12. **A CPU without a usable `_CST`** (source HLT, a failed evaluation, a refused package, or no state kept) gets a
    NULL table pointer: §5.5's default, `sti; hlt; cli`. Only gate 9 refuses. Tables are compared field by field
    (`CState` has padding), and CPUs with equal tables share one. The FADT's type-3 drop is applied before the ARAT and
    MWAIT drops. Each shared table carries the BM_STS ports, 0 when type 3 was dropped.
13. **The block layout** (step 10) lives in a wired buffer the caller allocates and never frees: from a base aligned to
    the line size, one line for the two limits, the shared tables rounded up to a line, then one block per CPU
    (MONITOR line, header line, counter lines). The line size is CPUID 5 EBX[15:0], at least 64, rounded up to a power
    of two; a buffer too small for the result is `block-buffer`. The MONITOR lines are never written, not even
    initialised. On the bench the layout is 9728 bytes (8192 before revision 4's counters, item 35).
14. **The FADT hook takes no CPU argument.** §5.2 step 5 reads it from CPU 0's provider, but the CPU set is checked
    only in §5.3 step 3, so the adapter picks the provider.

Added 2026-12-12 (CPU#10 part 3, round B), the PlugIn's kernel code (`src/pm/`):

15. **`getACPITableData` returns a borrowed `OSData`.** IOACPIFamily's `IOACPIPlatformDevice::getACPITableData`
    tail-calls the platform expert's, and `AppleACPIPlatformExpert::getACPITableData` returns `OSDynamicCast(OSData,
    <its table dictionary>->getObject(key))` with no retain (25G241 KDK binaries, read as mnemonics). The adapter
    never releases it; the dictionary lives for the boot.
16. **The C0 switch is one macro, read in one place.** `RCPU_PM_DRYRUN` is read only in `src/pm/PmAdapter.cpp`; it
    picks `PmGateMode::DryRun` and leaves the step-12 hook (`hookRegisterDispatch`, the full `pmKextRegister` call)
    uncompiled, so `registerDispatch` is NULL. The Makefile passes it through `PM_DEFS`, to the PlugIn's own sources
    only. Checked on the bench build: the registering binary has two `pmKextRegister` call sites, the dry-run binary
    one, with a literal NULL table (`xorl %esi, %esi`). This is what item 10 claims.
17. **The PM1 registers are read once, read-only** (§5.2 step 5, §5.5 BM_RLD, §5.7). `PmPlatform` gains
    `readPort16` (a 16-bit `inw`). After a readable FADT, the gate reads PM1a status, PM1b status (if present) and
    PM1a control, logs them as one line and keeps them in the report. It does so before the `CST_CNT` refusal, so a
    refusing C0 still logs BM_RLD. A port of 0 isn't read; nothing is written.
18. **The block arena is sized when `real_ncpus` is read** (§5.3 step 3, which runs after §5.2 step 1's wait, when
    `real_ncpus` is final, §3.5): `pmArenaBytes(line, n, n)` plus one line for the alignment pad, from
    `IOMallocAligned` (wired) aligned to the line (at most a page). It is allocated once. It is freed only when no
    block was built; built blocks stay for the boot and are published, also after a dry run or a step-11 refusal, so
    that `CStates` shows the tables C0 checks.
19. **The worker's workspace** (`PmGateWork`, the retained nubs, the ACPI object view) is one `IOMallocZero` on the
    worker, freed when it ends. If that allocation fails, the refusal is the new reason `worker-memory`, with its one
    fault line. Nothing the kernel keeps points into it: `pmKextRegister` copies the callbacks into it, and the table
    it stores is the kext's constant.
20. **Logging.** The 25G241 Libkern symbol set exports `os_log_create`, so the PlugIn logs to subsystem
    `com.ryzentosh.cpu`, category `pm`, created once in `start()` (OS_LOG_DEFAULT before that). Each line also
    carries the "RyzentoshCPUPM:" prefix. Strings are `%{public}s`, so the reasons aren't redacted. The refusal line
    is the only `os_log_fault`.
21. **`CStates` is computed on read.** The service overrides `serializeProperties`: it serializes a snapshot of its
    property table (`dictionaryWithProperties`) with `CStates` added from the published blocks. The registry never
    holds counters, and nothing runs on a timer. `ioreg -l` and `ioreg -r -c RyzentoshCPUPM` read all properties and
    see it; a single-key lookup (`IORegistryEntryCreateCFProperty`) doesn't. Layout: `Registered`, `Tables` (per
    state: type, method, address, latency, power, target residency), `Usage` and `TimeNs` summed over CPUs by state
    index, and `CPUs` (per CPU: its table and its usage and time per state). A CPU without a table counts its `hlt`
    as state 0.
22. **`CStatesGate`**, set once when the worker ends: the reason, every check's result (`pmGateCheckString`), the
    counts, the CPUID caps, the FADT ports and drop, the PM1 values with BM_RLD, and the CPU map (n, p, a, the `_CST`
    source per nub). It is the ioreg half of C0's "logged and in ioreg".
23. **The sysctl subtree** is `machdep.ryzentosh.cpu.cstate` with three read-only strings: `states` (each shared
    table), `usage` and `time_ns` (summed over CPUs by state index). Since N1 (the A1 PR, ownback/Ryzentosh#92) the
    `machdep.ryzentosh` and `.cpu` nodes are owned by the main kext's `RyzentoshCPUSysctl` service, which registers
    them once and never unregisters them. This PlugIn registers only its `cstate` node and leaves under `.cpu`, found
    at run time over IOKit (§5.1). If the parents are absent it logs one line and registers nothing. No PlugIn
    registers a parent (INTERFACES.md, "sysctl").
24. **Kernel code is read only inside the running kernel's `__TEXT`** (or `__TEXT_EXEC` on a kernel that has one),
    found from `_mh_execute_header` and slid with the same `slideSection` as `__common`. An address outside it reads
    as "no code", which is a shape refusal.
25. **The hot path, as linked** (bench build): `rcpu_pm_machine_idle` calls `_cpu_number` and `_mach_absolute_time`
    only, and the four setters and getters call nothing. BM_STS is cleared only on the status port where it was seen
    set. Round C's `make audit` (H7) turns this into a build check.
26. **The nubs to wait for are found as the platform expert's children** (§5.2 step 1.3). `getMatchingServices`
    returns only services in the matched state (25G241: it passes `kIOServiceMatchedState`, 4, to
    `copyExistingServices`), and AppleACPIPlatform registers its nubs asynchronously (`registerService(0)` at 0x2d57,
    0x3417 and 0x10d3). So right after the expert's `start()` the nubs still matching, the ones step 1.3 waits for,
    wouldn't be listed. The worker takes `IOService::getPlatform()`'s service-plane children (a retained snapshot)
    and calls `waitQuiet()` on each whose `compareName` accepts "processor" or "ACPI0007", the test `IONameMatch`
    applies. Collection (§5.2 steps 2–3) then uses `getMatchingServices`, as every nub it lists is quiet and matched.
    The bench's 24 AppleACPICPU instances are registered and matched (ioreg, 2026-12-12).
27. **`PM_DEFS` is part of the PM objects' inputs.** The Makefile keeps it in a stamp file that changes only when
    the value does, so switching between the registering and the C0 build recompiles the PlugIn's sources (bench:
    3 objects each way, none on a no-op rebuild).

Models: implementer claude-opus-5-5 (round B).

Added 2026-12-12 (CPU#10 part 3, round C), the build audit and the test builds:

28. **H7 is `make audit`** (`tools/kext/audit.sh`, run where the kext builds: it needs `nm` and `otool`).
    - It reads two sources, so neither can hide a call:
      - the disassembly: every `call`/`jmp`/`j<cc>` of the five functions is either an internal branch (a target
        inside the function) or a call or jump to an allowed symbol; an indirect branch fails;
      - the external relocations whose address lies inside one of the five: every import a function uses, data
        references included, even where otool prints a bare displacement.
    - A function's range runs from its symbol to the next defined symbol (or the end of `__text`). As a positive
      control, `MachineIdle`'s `_cpu_number` relocation must fall inside its range.
    - "A call site" of `_pmKextRegister` means a `call` or a `jmp`: the compiler emits both of the registering
      build's sites as tail jumps. This makes items 10 and 16 precise: the C0 binary has exactly one such site
      (the callbacks-only call) and no `hookRegisterDispatch` symbol, while `hookRegisterCallbacksOnly` must be
      present, so that a stripped symbol table can't pass the absence check. `make c0` runs this check (`--c0`).
    - Checked negatively on the bench (2026-12-12): with `_mach_absolute_time` removed from the allow-list it names
      both calls; on a crafted object it names a forbidden import, a tail call, an indirect call and the stack
      protector in each function; `--c0` on the registering build names its two sites and the hook.
    - Bench results: the registering build has 2 sites; C0 has 1; all five builds pass the hot-path checks
      (`MachineIdle` 1024 bytes calling `_cpu_number` once and `_mach_absolute_time` twice; the setters and getters
      call nothing). Revision 4 (f77cd24): 1872 bytes. Revision 5 (2a9c091): 2304 bytes, 603 instructions, the same
      calls, 3 `sti; hlt; cli`.
29. **The test builds** (§8 C0 and C7) are `make c0`, `make c7-pmkextregister`, `make c7-pmcpucontrol` and
    `make c7-setpop`.
    - Each builds the whole bundle into `build/<name>/` with its own `PM_DEFS`, then audits it. `VARIANT=<name>`
      selects the same directory, defines and audit mode for any target, so `make VARIANT=c0 audit kclink` checks
      the bundle without rebuilding it as another variant. `PM_DEFS` can't be passed together with `VARIANT`.
    - **C7's switch is a second macro**, `RCPU_PM_C7_PIN` (1 `pmKextRegister`, 2 `pmCPUControl`, 3 `setPop`), read
      only in `src/pm/PmAdapter.cpp` next to item 16's. It builds a constant copy of the pins in which that one
      expected digest has the low bit of its first byte flipped (`pinWithFlippedDigest`, `KernelShape.h`). The real
      pins (`KernelPins25G241.h`, `kPmGatePins25G241`) are never changed. A C7 build registers in every other respect,
      and a `static_assert` forbids combining it with `RCPU_PM_DRYRUN`. Checked on the bench: each C7 binary holds
      exactly that one flipped byte, and H5 covers the outcome (no PM call for the first two, one callbacks-only call
      for `setPop`).
    - **The build mark is on `CFBundleShortVersionString`** of the PM PlugIn only (0.1.0-c0, 0.1.0-c7-<name>).
      `CFBundleVersion` stays 0.1.0: xnu parses it with its kext version grammar (`OSKextParseVersionString`:
      numbers and dots with an optional d/a/b/fc stage, no `-`) and refuses a kext whose version doesn't parse. That
      is recalled from public xnu, not tested here; the short version string carries no such risk. `kextstat` and `kmutil showloaded` print `CFBundleVersion`, so they don't
      tell the builds apart. The staged Info.plist and the sha256 do, and so does ioreg (`CStatesPhase`,
      `CStatesReason`). The bundle IDs are unchanged.
    - The other two binaries are built from the same sources in every variant and differ only in their LC_UUID (the
      object paths differ).
30. **The C2 target, from bridge 0008** (2026-12-12, Linux on the bench; ownback/Ryzentosh#14).
    - Linux idles at 36.3 W median with all states and 40.4 W with C1 only: a 4.1 W saving. Residency: C3 98.9%,
      C2 0.78%, C1 0.03%.
    - Linux sits about 12 W above macOS's 28.3 W in absolute terms, because of other load and amd-pstate-epp. So
      C2's "within 2 W of Linux's all-states number" is read as a saving: **B1's saving against C1 only must be at
      least 2.1 W** (Linux's 4.1 W less 2 W). The existing "at least 3 W below 28.3 W" stays the binding bar.
    - The C3 ≥ 50% bar is consistent with Linux's 98.9%.
    - **Corrected in revision 5 (item 36):** Linux's "C1 only" run was acpi_idle's MWAIT C1, not HLT, so the 4.1 W
      saving was measured against a shallow C1 that macOS never runs. The 2.1 W and 3 W bars are withdrawn.

Models: implementer claude-opus-5-5 (round C).

Added 2026-12-12 (CPU#10 review fix round; the Fable code review at 6c62596, approve with nits):

31. **State 0 is a C1** (review S1). §5.5 always allows state 0 because "C1 is what the kernel does without us", but
    nothing made state 0 a C1. A firmware whose `_CST` has no C1, or whose C1 the parser drops (a SystemIO C1 at port
    0, an unknown address space), would enter C2 under any latency limit and could enter C3 in the BM_STS re-choice.
    - The rule (`ensureHaltC1`, `CStateTable.h`): after the FADT, ARAT and MWAIT drops and before gate 9, a non-empty
      table whose state 0 isn't type 1 gets a **HALT C1 at index 0**: type 1, `sti; hlt; cli`, latency 0, power 0.
      That is the kernel's own default. Latency 0 keeps the table latency-sorted.
    - A later HALT C1 (a state faster than the firmware's C1) equals the inserted one and is dropped as a duplicate
      (item 4's rule). Otherwise a table already holding 8 states loses its deepest state (the last by latency).
    - An empty table stays empty: that CPU keeps the NULL table and the kernel's `hlt` (item 12).
    - With state 0 of type 1, `selectState(…, maxType 2)` can only return a state of type ≤ 2, so the BM_STS
      re-choice never enters a type-3 state. The hot path is unchanged.
    - `DropReport` counts it (`haltC1Inserted`, `droppedForC1`). The bench's tables already start with its MWAIT C1,
      so nothing changes there (revision 5 enters that C1 by HLT, item 36).
    - Tests: H1 (`c1_*` in `test_cst.cpp`: no C1, C1 dropped by the parser, full table, empty table, a later HALT
      C1); H2 (`idle_bm_rerun_never_type3`); H5 (`pmgate_c1_inserted_when_cst_has_none`,
      `pmgate_c1_inserted_when_c1_dropped`).
32. **The blocks are published by a gate hook** (review S2). The setters dereference `gPmBlocks.limits`, which used
    to be set inside the adapter's `registerDispatch` hook, a line no test pinned.
    - `PmPlatform.publishBlocks(ctx, &arena.blocks)` is a required hook. `runPmGate` calls it once, right after step
      10 has built the blocks and before step 11, in both modes. So it comes before `registerDispatch` in the
      registering gate, and at the same point in the dry run.
    - The adapter sets `gPmBlocks` only in that hook (`hookPublishBlocks` → `publishPmBlocks`). The worker's late
      publish and the publish inside `hookRegisterDispatch` are gone.
    - Because it runs before step 11, a step-11 refusal still shows the tables in ioreg (`CStates`), as before.
    - Tests: `pmgate_hook_order` pins the position (after the three CPUID reads, before step 11's `isInactive`); the
      bench test checks that `registerDispatch` finds the blocks already published, with the same limits line; the dry
      run publishes once; a `block-buffer` refusal publishes nothing.
33. **The review's nits** (N1, moving the `machdep.ryzentosh` parents to the main kext, goes to the A1 follow-up, ownback/Ryzentosh#92):
    - N2: thread-start and worker-memory come before any check. Their fault line carries `kPmNoCheck` and the adapter
      prints it without a "(check …)" suffix.
    - N3: with zero `AppleACPICPU` nubs the gate refuses with `cpu-set-count` just before §5.2 step 5's FADT read
      (which needs CPU 0's provider). The ACPI0007 devices are still collected, so `CStatesGate` reports their
      count; it has no FADT or PM1 entry.
    - N4: `make audit` also fails on an `%xmm`, `%ymm` or `%zmm` operand in the five functions, and on an `sti` that
      isn't immediately followed by `hlt` and `cli`. As a positive control, `MachineIdle` must hold at least one
      `sti; hlt; cli`. Checked negatively on crafted Mach-O objects (the Dell, with `llvm-nm` and `llvm-otool` in
      place of `nm` and `otool`): an `%xmm`, `%ymm` and `%zmm` operand in a setter, `sti; nop`, `sti; hlt; nop`, an
      `sti` before `ret`, an `sti` as a function's last instruction, and no `sti` at all each fail; the same on the
      bench with Apple's `otool`. On the real builds `MachineIdle` holds 3 `sti; hlt; cli` and no vector operand.
    - N5: the sensor kext links only its own model sources (`KEXT_MODEL`: CpuIdentity, ZenThermal, PackagePower,
      RefreshPolicy, SmcEncoding). The static-initializer check covers the model objects of all three binaries.

34. **The Fable re-check's nits** (approve with nits at 5eb9efd; N-a and N-b need `src/` changes, so they wait for the
    ownback/Ryzentosh#91, after the bench round, because the bench is running the tested binaries):
    - N-a: the setters (`rcpu_pm_set_*` in `PmIdle.cpp`) dereference `gPmBlocks.limits` with no check or barrier.
      That is sound only by program order plus x86-64 TSO: `publishBlocks` stores `gPmBlocks` in the gate thread
      before it calls `registerDispatch`, and the kernel can't reach a setter before `pmKextRegister` returns. The
      `gPublished` release store pairs only with the ioreg reader's acquire load, not with the setters. A source
      comment saying so goes in with ownback/Ryzentosh#91.
    - N-b: an inserted HALT C1 leaves no trace in `CStatesGate` (its parsed-state count would read parsed + 1 if it
      showed `ParsedStates` after the insert). The gate report should say it inserted one (ownback/Ryzentosh#91, STATE).
    - N-c (done, no `src/`): `audit.sh` now also rejects `%mm0-7`, x87 `%st` and `f*`/`emms` mnemonics, `%k0-7`,
      `ldmxcsr`/`stmxcsr`, `xsave*`/`xrstor*`, `vzero*` and `popf*`/`iret*`, so the "no floating point or vector
      state" comment holds. `tools/kext/audit-selftest.sh` (by hand, needs clang for x86_64-apple-macos) holds the
      crafted negative cases of items 33 and 34. N-d (done): two host tests in `test_cst.cpp` pin item 31's full
      table with a later HALT C1 and a later non-HALT C1. N-e (done): C0 compares the one shared table.

Models: implementer claude-opus-5-5 (review fix round).

Added 2026-12-12 (bench C2 finding, ADR revision 4):

35. **The predictor kept SMT second threads out of C3** (bench C2 FAIL; diagnosed by an independent Fable review,
    reproduced in a scratch replay of the model). The old rule judged a wake only for the state that was entered.
    - **The mechanism.** One early wake stepped a state down (`early` > `hit`). After that only the CPU's own later
      wakes could release it, through the halving every 32 wakes, which took up to about 192 wakes. The SMT second
      threads wake 17–49 times per 150 s, so C3 (and C2) stayed locked out for minutes. With `_CSD` HW_ALL the core
      follows its shallower sibling.
    - **The bench numbers.** C3 held 31% of idle time (Linux: 98.9%). 158 CPU-seconds were spent in MWAIT C1
      during multi-second sleeps. Package power was 33.6 W against the 28.3 W baseline.
    - **The rule** (§5.5 step 5, Architect decision D1). Each state s ≥ 1 has a miss counter `m[s]` in 0..3. The
      choice steps over a state while `m[s]` ≥ 2. Every wake updates states 1..c, where c is the first choice's
      step-4 candidate, against each state's target residency: a miss counts up, a hit counts down. So one early wake
      no longer locks a state out (one miss allows it), and a burst of short wakes is forgotten after two long
      sleeps.
    - **The hot path** keeps the H7 rules. `candidateState`, `predictState` and `recordWake` are pure,
      `RCPU_HOT_INLINE` functions in `IdleSelect.h`. `MachineIdle` still calls only `cpu_number` and
      `mach_absolute_time`, and its `sti` is always followed by `hlt; cli`. A freestanding `-mkernel` build of
      `PmIdle.cpp` on the Dell shows no vector operand (`-mkernel` implies `-mno-implicit-float`). The Mac `make
      audit` is the binding check.
    - **The block.** `PmCpuCounters` gains `stepDowns[8]`, `budgetCapped`, `limitCapped` and `bmDemotions`. The
      predictor shrinks to 8 bytes. That makes 224 bytes (was 168), four counter lines, a 384-byte stride at 64-byte
      lines, and 9728 bytes of arena on the bench (was 8192). Step 10 zeroes the whole block after the MONITOR line,
      and the layout test now checks every counter byte.
    - **Tests (H2, written first).** Five closed-loop scenarios drive the real functions in `MachineIdle`'s order.
      All counts are on the bench table (C1 MWAIT 1 µs, C2 18 µs, C3 350 µs):
      1. From boot, one 100 µs wake in C3, then 30 ms sleeps with a 33 ms budget: C3 by the 3rd sleep.
      2. 500 × 5 s sleeps, 32 × 100 µs wakes, then 5 s sleeps: at most 2 sleeps out of C3.
      3. The same for C2 → C1 with 5 µs wakes, under a 20 µs limit; and unlimited, where both C3 and C2 step
         down.
      4. BM_STS set before every entry: C2, never C3.
      5. A long run of 10 µs sleeps settles in C1; at most 2 long sleeps out of C3 afterwards.
      On the old predictor 1, 2, 3 and 5 failed (four scenarios, 9 checks). 4 passed on both; it is a guard for step 6. The
      hit/early/halving tests are replaced by miss-counter tests, and a new one covers the cap reasons.
    - **Not changed** (D6; superseded by revision 5, item 36): state 0 stays MWAIT C1, and steps 1–4 and 6 are as
      before. HLT vs MWAIT for C1 is a
      separate decision that may follow from the baseline data.
    - **Test-only experiment `c1halt`** (HLT vs MWAIT for C1; decided by revision 5, item 36, and removed). The matched `hlt`
      baseline (a fail-closed C7 boot, the kernel's HLT idle) is 27.9–28.2 W with no plateau. The first B1 run was a
      two-level trace: about 62% of its samples sat on a flat 35.8–36.1 W plateau, the rest at the `hlt` floor, and
      it kept about one CPU in MWAIT C1 on average. On Linux, MWAIT-C1-only idles at 40.4 W. The hypothesis is that
      MWAIT hint 0 is shallower than the kernel's HLT on this firmware, so any long sleep in state 0 holds the core
      and the package out of their deep states.
      - `make c1halt` (`VARIANT=c1halt`, PM PlugIn version suffix `-c1halt`) defines `RCPU_PM_C1_HALT=1`, read only
        in `PmAdapter.cpp`. In `hookPublishBlocks`, before the blocks are published (so before step 11 and
        registration), a state 0 whose method is MWAIT becomes HLT in every shared table.
      - Its latency and residency stay as parsed, so every choice is the same as the default build's. Only state 0's
        entry instruction differs (`sti; hlt; cli`, which `enterState` already has).
      - ioreg's `CStates` → `Tables` and the sysctl show state 0's method as `hlt`, and the log has one line saying so,
        so the boot identifies itself.
      - It touches no model code, so it has no host test. `make VARIANT=c1halt audit` (the registering mode) checks
        the hot path. The default build never compiles the rewrite.

Models: implementer claude-opus-5-5 (bench C2 fix round).

Added 2026-12-12 (revision 5, the owner's decision on bench report 2):

36. **State 0 is entered by HLT** (bench report 2 on PR #10; the owner's decision of 2026-12-12).
    - **Bench report 2** (head 5c4adf3, builds of f77cd24; package W from `b0-measure.sh`, 120 samples at 12 min):

      | Build | Idle W (mean / median) | W settled | Samples ≥ 33 W | C1 / C2 / C3 share of idle |
      |---|---|---|---|---|
      | `hlt` (a fail-closed C7 boot, the kernel's own idle) | 28.2 / 28.1 | 27.9–28.1 | — | — |
      | First registering build (e5048c9) | 33.6 / 35.9 | — | 75 of 120 | 4.4 / 64.5 / 31.1 % |
      | A: registering, state 0 = MWAIT C1 (f77cd24) | 33.1 / 33.05 | 32.7 | 62 of 120 | 4.6 / 18.7 / 76.7 % |
      | B: `c1halt`, state 0 = HLT (f77cd24) | 28.4 / 28.1 | 28.2 | 1 of 120 | 6.7 / 15.8 / 77.5 % |

      Revision 4's predictor fixed the residency (C3 77%, every CPU in C3). In A, package W follows the per-second
      C1 time (r ≈ 0.5–0.6 at a 1 s lag); in B it doesn't. C8 (timerlat) and C10 (wakeload) showed no difference
      against `hlt`.
    - **Root cause.** On this firmware MWAIT hint 0 is shallower than the kernel's `sti; hlt`: any long sleep in
      state 0 by MWAIT holds the core, and with `_CSD` HW_ALL the package, out of its idle floor. HLT already reaches
      that floor (28.2 W), so B1's deeper states give no measured saving on this board; B1 ships power-neutral, with
      the residency counters and latency limits in place.
    - **Item 30 corrected.** Linux's "C1 only" reference (40.4 W against 36.3 W with all states, #14) was acpi_idle's
      MWAIT C1, the same shallow C1 as build A. Item 30 compared it with macOS's deep HLT, so its 2.1 W bar and §8
      C2's "3 W below 28.3 W" can't be reached here. §8 C2 is restated by the owner: no regression against the
      matched `hlt` baseline (≤ 28.2 W + 0.5 W) and C3 ≥ 50%. Build B met both; the revision-5 build is not booted
      yet.
    - **The rule** (model code, `ensureHaltC1`): after the drops, a type-1 state 0 entered by FFH MWAIT becomes
      HALT (address 0) with its parsed latency and power, so every choice is unchanged (`DropReport.c1MwaitToHalt`).
      A later HALT C1 is then its duplicate and goes. A SystemIO C1 and deeper MWAIT states stay, so `MachineIdle`
      keeps its MWAIT path and MONITOR line. ioreg's `CStates` → `Tables` and the sysctl show the bench's state 0 as
      `C1 hlt 0x0 1us`. The `c1halt` variant (`RCPU_PM_C1_HALT`, `make c1halt`) and its TESTPLAN row are removed.
    - **Review S2** (the tests mirrored the hot path): `chooseIdleState` (`IdleSelect.h`, `RCPU_HOT_INLINE`,
      templated over the counters and the BM_STS probe) runs steps 3–6 with the cap, step-down and BM counters.
      `PmIdle.cpp` and the H2 closed loop both call it, then `recordWake` with the first candidate. Only `PmIdle.cpp`
      calls `cpu_number` and `mach_absolute_time`, and only its probe touches the PM1 ports.
    - **Review N1:** the step-downs of the first choice and the BM_STS re-choice are a bitmask each, ORed, so a state
      stepped over by both counts once per entry.
    - **Review S1** (the predictor counts wakes, not time): with two 10 µs wakes before each 5 s sleep, the counters
      of C2 and C3 saturate and the 5 s sleeps are spent in state 0 (`idle_loop_wakes_not_time`). With state 0 by
      HLT that is the kernel's own idle, power-neutral on the bench, so the test documents the behaviour and the
      rule is unchanged.
    - **Tests** (written first; 5 tests, 12 checks failed before the change): H1/H5 `c1_kept_when_present`,
      `c1_mwait_state0_entered_by_halt`, `pmgate_blocks_layout`, `pmgate_c1_inserted_when_c1_dropped`; H2
      `idle_entry_step_down_counted_once`. Also new: `idle_entry_cap_counters`, `idle_entry_step_down_counters`,
      `idle_entry_bm_demotion`, `idle_loop_wakes_not_time`. 212 tests.
    - **Build** (Mac, 2a9c091): `MachineIdle` 2304 bytes, 603 instructions, 3 `sti; hlt; cli`, calls only
      `_cpu_number` and `_mach_absolute_time`; all five builds pass `audit` and `kclink`.
    - **Review N-d:** on the bench, no surviving state uses MWAIT after the rule (CPUID leaf 5 EDX 0x11, §3.6), so the MONITOR/MWAIT path in `PmIdle.cpp` is kept for other firmware but not exercised here.

Models: implementer claude-opus-5-5 (revision 5 round).
