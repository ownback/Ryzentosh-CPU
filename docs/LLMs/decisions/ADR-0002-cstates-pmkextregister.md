# ADR-0002: B1, CPU idle states through `pmKextRegister`

- Status: **draft**. The kernel side is settled from the 25G241 kernel and KDK. The firmware side (`_CST` contents,
  ARAT, the Linux idle numbers) waits for bridge 0008. Not reviewed yet; a Fable review follows once 0008 is in.
- Date: 2026-12-07
- Deciders: Ryzentosh-CPU Lead (claude-opus-5-5/max), Root Orchestrator
- Plan: [PHASE2-PLAN.md](../PHASE2-PLAN.md) track B, step B1 (the first EFI candidate of phase 2)

## 1. Context

- Today every idle CPU runs `sti; hlt` (C1), because no power-management kext is registered. xnu's `machine_idle`
  falls back to `hlt` when `pmDispatch` is NULL (F-0003).
- B0 measured the cost on the bench: **28.3 W package and 48 °C at desktop idle** (F-0004).
- The firmware describes deeper idle states in ACPI `_CST`, and Linux on the same machine uses them through
  `acpi_idle`. Bridge 0008 returns the `_CST` contents and the idle W with all states vs C1 only.
- macOS still has the pre-XCPM kext interface for exactly this job: `pmKextRegister`. AppleIntelCPUPowerManagement
  used it on older Macs; XCPM registers its own table through the same `pmDispatch` pointer.

## 2. Parity target

- A real Intel Mac on Tahoe idles in deep core and package C-states, chosen per idle period by XCPM's `MachineIdle`
  behind `pmDispatch`.
- Drivers bound the wake-up latency: `IOService::requireMaxBusStall` and `requireMaxInterruptDelay` reach the
  registered table through `ml_set_maxbusdelay`/`ml_set_maxintdelay`. In the 25G241 KDK these callers include
  AppleUSBXHCIPCI, AppleGFXHDA, IOUSBMassStorageDriver, AppleSDXC, IOAVBStreamingPlugin, IOGPUFamily and
  IOAcceleratorFamily2. A real Mac honours them; so must we.
- The observable for "done":
  - package idle power measurably below the 28.3 W baseline, close to Linux's all-states number (0008 Part A step 8);
  - a latency request from a driver keeps idle in the shallow states while it holds;
  - no regression in sleep/wake, sensors (P1–P8), MCE, boost clocks (F-0001) or stability (soak).
- Out of scope for B1: P-states, CPPC and EPP (B2, ADR-0003), the SMU, and topology (B3). Boost stays the hardware's
  (F-0001).

## 3. Kernel facts (25G241)

Sources: the KDK `kernel` + dSYM (DWARF), public xnu `osfmk/i386/pmCPU.{c,h}` and `iokit/Kernel/IOService.cpp`, the
xnu export lists, and a read-only bench session (ioreg, sysctl, `nm` over the KDK kexts) on 2026-12-07.

### 3.1 Registration

- `pmKextRegister(uint32_t version, pmDispatch_t *, pmCallBacks_t *)` is exported in `com.apple.kpi.unsupported`
  (`config/Unsupported.x86_64.exports`). Version must be `PM_DISPATCH_VERSION` 102.
- It **panics** on a version mismatch and when `pmDispatch` is already set ("Attempt to re-register power management
  interface--AICPM present in xcpm mode?").
- `pmUnRegister` exists but is **not exported**. A table, once registered, stays for the life of the boot.
- `pmKextRegister` fills the callbacks, stores the table, runs `pmCPUStateInit` if topology came early, and installs
  `pmIPIHandler` if set. It does not set `pmInitDone`: only `callbacks->initComplete()` does.
- Layout check against the 25G241 DWARF: `pmDispatch_t` is 0xe8 bytes (29 pointers, `MachineIdle` at +0x10),
  `pmCallBacks_t` is 0xd8 (`initComplete` +0x10, `GetLCPU` +0x18, `GetMyLCPU` +0x38). Both match `pmCPU.h`.
- **Nobody registers today:** `machdep.xcpm.mode` is 0, and no kext in the 25G241 KDK imports `_pmKextRegister`
  (AppleIntelCPUPowerManagement is gone; XCPM is in the kernel). `pmDispatch` is an unexported
  `(__DATA,__common)` symbol (A0b symbol table).

### 3.2 The idle path

- `machine_idle` runs with interrupts disabled. It calls `pmDispatch->MachineIdle(0x7FFFFFFFFFFFFFFF)` only when
  `pmInitDone && pmDispatch && MachineIdle`; otherwise it does `sti; hlt` and then `cli`. It re-enables interrupts at
  its exit, and it ignores `MachineIdle`'s return value.
- So `MachineIdle` is entered with IF=0 and must return with IF=0. A pending interrupt is taken either in an
  `sti; hlt` window (like the default path) or at `machine_idle`'s own `sti`.
- On the first idle after `pmInitDone`, `machine_idle` replays any latency limit that was set before registration
  (`earlyMaxBusDelay`/`earlyMaxIntDelay`) through the dispatch table.
- The next timer pop of each CPU is recorded by `setPop` in its `x86_lcpu`: `rtcPop` (when the timer will fire) and
  `rtcDeadline` (what was asked). 25G241 DWARF: `x86_lcpu` is 0x98 bytes, `cpu_num` +0x44, `state` +0x58,
  `rtcPop` +0x60, `rtcDeadline` +0x68, `pmState` +0x90. `callbacks->GetMyLCPU()` returns the current CPU's.

### 3.3 Every other field may stay NULL

Each kernel wrapper checks its field. With a field NULL, the kernel takes exactly the path it takes today with
`pmDispatch` NULL:

| Field | Kernel default when NULL | Why it matters |
|---|---|---|
| `exitHaltToOff` | `KERN_SUCCESS` | `acpi_sleep_kernel` panics unless every CPU returns success before sleep |
| `exitHalt` | `KERN_INVALID_ARGUMENT` | CPUs restart the slow way (INIT/SIPI), as today |
| `pmCPUHalt` | `wbinvd; hlt` forever (offline, sleep) | sleep and CPU offline unchanged |
| `exitIdle` | send an IPI | wake-up of idle CPUs unchanged |
| `markCPURunning` | kernel sets `LCPU_RUN` | unchanged |
| `pmCPUControl` | returns -1 | X86PlatformPlugin, X86PlatformShim, IOPlatformPluginFamily, AppleHPET import it; they see no change |
| `pmIPIHandler` | `lapic_set_pm_func` not called | unchanged |
| `GetDeadline`/`SetDeadline`/`Deadline` | no PM deadline | timers unchanged |
| `pmTimerStateSave`/`Restore`, `markAllCPUsOff`, `pmCPUSafeMode` | no-op | sleep path unchanged |
| `pmSetRunCount`, `pmChooseCPU`, `pmIsCPUUnAvailable` | scheduler defaults | scheduler unchanged |
| `pmThreadTellUrgency`, `pmActiveRTThreads`, `pmThreadGoingOffCore`, `pmInterruptPrewakeApplicable` | no-op / FALSE | unchanged |
| `getMaxSnoop` | 0 | no 25G241 kext imports `ml_get_maxsnoop` |

### 3.4 Latency constraints

- `IOService::requireMaxBusStall(ns)` and `requireMaxInterruptDelay(ns)` go to `requireMaxCpuDelay`. It keeps one
  entry per requesting service, takes the minimum, and calls `ml_set_maxbusdelay(ns)` or `ml_set_maxintdelay(ns)`
  under a recursive lock. A value of `0xFFFFFFFF` means no restriction.
- The current values are published on the platform expert as `IOPlatformMaxBusDelay` and
  `IOPlatformMaxInterruptDelay` = (ns, holder registry ID). Bench at idle: both "no restriction", holder 0.

### 3.5 CPU nubs

- 24 `AppleACPICPU` nubs (AppleACPIPlatform, `IONameMatch` processor), with `IOCPUNumber` 0–23. Their providers are
  the `IOACPIPlatformDevice` processor objects PR00–PR17 (ACPI0007).
- `IOCPUNumber` is xnu's logical CPU number: IOCPU compares `getCPUNumber()` with `master_cpu`
  (`iokit/Kernel/IOCPU.cpp`).
- X86PlatformPlugin attaches to CPU0 with nothing to manage (empty `CPUCStates`, F-0003). B1 doesn't touch it.

### 3.6 CPU facts (native CPUID on the bench, read-only tool, 2026-12-07)

- Family 19h, model 0x61 (Zen 4 Raphael); no hypervisor bit.
- **ARAT = 1** (leaf 6 EAX bit 2): the local APIC timer keeps running in deep states.
- MONITOR = 1. MWAIT extensions EMX = 1 and interrupt-break IBE = 1 (leaf 5 ECX).
- Leaf 5 EDX = 0x11: MWAIT knows one C0 and one C1 sub-state, nothing deeper. So an FFH entry can only be C1. The
  deep states must come from SystemIO entries in `_CST`, which matches what Linux shows on Zen (to confirm in 0008).
- TSC-deadline mode = 0, so xnu programs the local APIC timer in one-shot mode. `rtcPop` is still the time of the
  next pop. The TSC is invariant (Fn8000_0007 EDX bit 8).
- x2APIC isn't advertised on this firmware (leaf 1 ECX bit 21 = 0).

## 4. Linux ground truth

### 4.1 From bridge 0008 (pending)

- The `_CST` package of every processor: entry method (FFH/MWAIT hint, SystemIO port, HLT), type, latency, power.
- Whether `_CST` depends on the capability bits the OS passes in processor `_OSC`/`_PDC`. If it does, macOS may get a
  different answer than Linux, so B1 logs what it gets on macOS.
- The cpuidle states, idle W with all states vs C1 only, ARAT in the CPU flags, and MSRs C001_0073 (C-state base
  address) and C001_0292/0294/0296 (C-state policy and configuration).
- Any `Notify (PRxx, 0x81)` in the AML (a "C-states changed" event).

### 4.2 How Linux enters the states on Zen (torvalds/linux master, read 2026-12-07)

- `drivers/acpi/processor_idle.c` and `arch/x86/kernel/acpi/cstate.c`:
  - **FFH** entries use MWAIT with the `_CST` hint and `ECX = 1` (an interrupt breaks the wait even with IF=0). If
    the probe fails, a C1 FFH entry falls back to HLT.
  - **SystemIO** entries are a single `inb(port)`. The "dummy wait" read after it is Intel-only
    (`io_idle`: `if (boot_cpu_data.x86_vendor != X86_VENDOR_INTEL) return;`).
  - **Type-3 states on Zen:** `bm_check = 1`, `bm_control = 0`. So there is no cache flush and no ARB_DIS, but BM_STS
    is read before entry; if bus mastering was seen, BM_STS is cleared and the entry is demoted to the safe state.
  - **Timer:** with ARAT the local APIC timer keeps running and no broadcast timer is needed. Without ARAT Linux
    assumes the timer stops in C2 and deeper (and in C1 on CPUs with the AMD C1E bug).
  - **Target residency** = exit latency × `latency_factor` (default 2).
- Linux enters every state with interrupts disabled and enables them after return, the same contract as xnu's
  `machine_idle`.

## 5. Decision

### 5.1 Shape

- A new PlugIn, `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext` (bundle `com.ryzentosh.cpu.pm`), next to
  the MCE block and the HV PlugIn.
  - This changes PHASE2-PLAN, which put B1 in the main kext's plugin-owning instance.
  - Reason: B1 is the first candidate that changes the idle path. As its own OpenCore `Kernel → Add` entry, the
    Orchestrator can switch idle states off alone without losing the sensors.
- Personality: `IOResources`, `IOResourceMatch` IOKit, `IOMatchCategory` RyzentoshCPUPM, `IOClass` RyzentoshCPUPM.
  This is the Lilu-plugin convention, so the kmod start runs before Lilu finalises.
- Libraries: kpi.iokit, kpi.libkern (`sysctlbyname`, an alias of `kernel_sysctlbyname` in `Libkern.exports`),
  kpi.mach (`mach_absolute_time`), kpi.unsupported (`pmKextRegister`, `cpu_number`, `real_ncpus`), kpi.bsd
  (`sysctl_register_oid` for §5.7), `com.apple.iokit.IOACPIFamily` (`evaluateObject`), `as.vit9696.Lilu`.
- Logging: os_log subsystem `com.ryzentosh.cpu`, category `pm`.

### 5.2 Start: build the state tables

- `start()` installs a first-publish notification for `AppleACPICPU` and collects nubs by `IOCPUNumber` until
  `real_ncpus` are present. There are no waits and no timers: each notification adds one CPU.
- For each CPU, it calls `evaluateObject("_CST")` on the provider `IOACPIPlatformDevice` and parses the result with
  Linux's rules (§4.2):
  - Count first. Then per entry: a Register buffer with one Generic Register descriptor, Type 1–3, Latency (µs) and
    Power (mW).
  - FFH (space 0x7F) with class "native C-state beyond HALT" (bit offset 2) → MWAIT with the hint in Address.
  - SystemIO (space 1) → port read.
  - A C1 entry that can't use MWAIT → HLT.
  - States are sorted by latency, with duplicates and malformed entries dropped (and logged). No more than 8 states.
- A CPU without a usable `_CST` gets a single state, C1 = HLT, which is today's behaviour.
- The tables live in wired per-CPU storage, one cache line per CPU, and never change after registration.

### 5.3 Registration gate

The PlugIn registers only when every check passes. Otherwise it logs one fault and leaves the kernel's `hlt` idle in
place.

1. **`pmDispatch` is NULL.** The Lilu `onPatcherLoad` callback (registered in the kmod start, never the Force variant)
   resolves `_pmDispatch`. The address must sit inside the kernel's `__DATA,__common` bounds, and the value must read
   NULL. TooLate, Lilu off, or a resolve failure → no registration.
2. **`machdep.xcpm.mode` is 0** (`sysctlbyname`). This is a public cross-check of the symbol read.
3. **All `real_ncpus` tables are built.**
4. **ARAT** (CPUID 6 EAX bit 2). Without it, every state of type 2 or 3 is dropped. If only C1 is left, the PlugIn
   doesn't register at all: there is nothing to gain over the kernel's `hlt`.
5. **MONITOR/MWAIT usable** (CPUID 1 ECX bit 3, interrupt-break in CPUID 5 ECX, HWCR bit 9 `MonMwaitDis` clear), if
   any table uses FFH. Otherwise an FFH C1 becomes HLT and deeper FFH entries are dropped.
6. **Layout check of the pinned build:** `GetLCPU(i)->cpu_num == i` for every CPU. This checks the `x86_lcpu`
   offsets (§3.2) before anything reads `rtcPop`.

- The patcher callback and the table builder are two independent events. Like ADR-0004 §4.2, a static atomic state
  word records each one (`fetch_or`), and the event that completes the set registers. It happens exactly once, with
  no lock and no wait.
- Registration is `pmKextRegister(102, &dispatch, &callbacks)`, then `callbacks.initComplete()`.
- **It is never undone:** `pmUnRegister` isn't exported. Once registered, the kmod stop returns `KERN_FAILURE` and the
  service refuses `terminate()`.
- Only one table is ever registered, even if IOKit makes more than one instance. A compare-and-swap claim (as in v0.1)
  makes the second instance decline.

### 5.4 The dispatch table

Five fields are set: `MachineIdle`, `setMaxBusDelay`, `getMaxBusDelay`, `setMaxIntDelay`, `getMaxIntDelay`. Every
other field is NULL, so every other kernel path behaves as today (§3.3). The table is a constant object in the kext's
wired data.

### 5.5 `MachineIdle`

Contract:
- It runs on the idling CPU with IF=0 and returns with IF=0.
- It takes no locks, doesn't block, allocate or log, and touches only wired per-CPU data and the constant tables.
- It may run on any CPU at any time after `initComplete`, including right after an S3 wake. The tables survive sleep
  in memory, and the C-state MSRs are the firmware's to restore, as on Linux.

Choosing a state:
1. `now = mach_absolute_time()`. `budget = lcpu->rtcPop − now` (0 if the pop is due, unbounded if no timer is
   armed). `lcpu` is cached per CPU from `GetLCPU()` at registration.
2. `limit = min(maxBusDelay, maxIntDelay)` in ns. A state is allowed only if its exit latency is ≤ `limit`.
3. **Predicted idle** = `budget`, corrected by a per-CPU early-wakeup counter:
   - For each state, count how often the last wake-ups came before that state's target residency.
   - If most did, predict from the next shallower state. Linux's `teo` governor is the reference.
   - The counters decay, so a quiet period lets the CPU go deep again.
4. Pick the deepest allowed state whose target residency (2 × exit latency) is ≤ the predicted idle.
5. **Type 3 only:** read BM_STS (FADT PM1a/PM1b status, SystemIO port computed at start). If it is set, write 1 to
   clear it and use the deepest allowed type-1/2 state instead. There is no ARB_DIS and no WBINVD (Zen, §4.2).

Entering it:
- HLT: `sti; hlt; cli`, the same as the kernel's default.
- FFH: MONITOR on the CPU's own cache line, then `MWAIT(hint, ECX = 1)` with IF=0.
- SystemIO: `inb(port)` with IF=0.
- Afterwards it adds the TSC delta to that state's per-CPU time and usage counters. These feed the observability
  below and the early-wakeup counter.

### 5.6 Latency constraints

- The setters store the value atomically; `MachineIdle` reads it on every entry. Both `0xFFFFFFFF` and the kernel's
  `DELAY_UNSET` mean no limit. The getters return what was stored.
- Effect: while AppleUSBXHCIPCI or AppleGFXHDA holds a bus-stall limit below the deep state's exit latency, the CPUs
  stay in the shallow states. This is the parity behaviour from §2.

### 5.7 Observability

- At start, os_log shows the parsed `_CST` (one line when all CPUs agree), the gate results and the registration.
- A read-only sysctl subtree `machdep.ryzentosh.cpu.cstate` gives the state table and the per-state usage and time,
  summed over CPUs. An IOKit property `CStates` on the service shows the same for ioreg.
- There is no timer and no polling: the counters are read only when someone asks.

### 5.8 What B1 does not do

- No P-state stepping, CPPC or EPP (B2), and no SMU.
- **No MSR writes**: no C-state base-address change like SMCAMDProcessor's C001_0073 write, and no CC6 enable bits.
- No `exitIdle` wake without an IPI, no `pmCPUHalt` deep offline state, no urgency handling.
- No boot-args, no polling, no user-space helper.

## 6. Alternatives considered

| Option | Verdict |
|---|---|
| A. Set the CC6 enable for the HLT action in MSR C001_0296, so plain `hlt` enters CC6 | Rejected. It overrides a firmware setting `_CST` doesn't describe, makes every halt pay the deep exit latency, and can't honour driver latency limits. It is a "magic MSR" workaround. |
| B. A fixed idle routine (compile-time MWAIT, `hlt` or a port read; SMCAMDProcessor) | Rejected. It ignores the firmware's `_CST`, and moving C001_0073 is undocumented (F-0003). |
| C. B1 inside the main kext's plugin-owning instance (PHASE2-PLAN) | Rejected for rollback granularity (§5.1). |
| D. Register without reading `pmDispatch`, relying on `machdep.xcpm.mode` alone | Rejected. A third-party PM kext registering first would turn our call into a boot panic. Lilu is loaded anyway (VirtualSMC). |
| E. Also implement `pmCPUHalt`/`exitHalt` (deep offline, fast restart) or `exitIdle` (MWAIT wake without IPI) | Deferred. They change the sleep and offline paths and give nothing at desktop idle. |
| F. A Linux-style per-CPU idle thread or cpuidle framework | Not applicable. xnu's idle loop already calls `MachineIdle`; that is the Apple interface. |

## 7. Consequences and risks

- **An idle-path bug can hang the boot or the machine.** Mitigations:
  - the registration gate;
  - the `hlt` fallback on any doubt;
  - no MSR writes;
  - the first boot is a candidate through the Orchestrator's USB rollback;
  - the PlugIn's own `Kernel → Add` entry.
- **Deep states add wake latency.** Driver limits are honoured (§5.6). Audio and USB tests are in the test plan.
- **The local APIC timer must keep running in deep states.** That is the ARAT gate.
- **Private dependencies:** a read of `_pmDispatch` through Lilu, and the `x86_lcpu` offsets (`cpu_num`, `rtcPop`).
  Both are checked at run time and re-verified for every pinned macOS build (the same checklist as ADR-0004's
  symbol write).
- **`_CST` may change at run time** (Notify 0x81). Desktop firmware is usually static; 0008's AML tells. Re-evaluation
  on Notify is a follow-up only if the AML has one.
- The PlugIn can't be unloaded after registration. A new build needs a reboot, as with any boot-time kext.

## 8. Test plan

Tests come first: host tests are written before the code.

| # | Test | Where |
|---|---|---|
| H1 | `_CST` parser: fixtures from 0008's AML, plus malformed packages (bad count, wrong types, missing register, unknown space, duplicates, more than 8 states) | host |
| H2 | State choice as a pure function: budget, latency limit, early-wakeup counter, BM_STS demotion, no-timer case | host |
| H3 | Dispatch-table audit: exactly the five fields set; the struct size and offsets match the 25G241 DWARF | host |
| B1 | Bench build; undefined symbols resolve against the KDK and the declared libraries (`make symbols`) | bench |
| C1 | Candidate boot: registration logged, gate results, the state table in `machdep.ryzentosh.cpu.cstate` | candidate |
| C2 | Idle W (`b0-measure.sh`, PCPT) against 28.3 W and against Linux's all-states number; deep-state residency at idle | candidate |
| C3 | Latency limit honoured: with a holder active (`IOPlatformMaxBusDelay` < deep exit latency, e.g. during HDMI audio or USB transfers), residency stays in the shallow states | candidate |
| C4 | Sleep/wake ×10, P1–P8 sensors, no MCE, no panics, 1T/24T clocks unchanged (`cpufreq`) | candidate |
| C5 | 12 h soak with mixed load and idle; no hangs | candidate |
| C6 | Rollback drill: the PlugIn's entry disabled → `hlt` idle, everything else unchanged | candidate |

## 9. Rollback

Disable the PlugIn's `Kernel → Add` entry, or boot the USB EFI. Nothing persists outside memory: no NVRAM, no MSR
changes.

## 10. Open items

| # | Question | Answered by |
|---|---|---|
| O1 | `_CST` contents per processor, and whether `_CST` depends on `_OSC`/`_PDC` bits | 0008 Part A step 6 |
| O2 | ARAT present | **Answered: yes** (native CPUID on the bench, §3.6) |
| O3 | Idle W with all states vs C1 only on Linux (the B1 target) | 0008 Part A step 8, Part B step 1 |
| O4 | C001_0296/0294: which C-state actions enter CC6 | 0008 Part A step 5 |
| O5 | Does BM_STS get set at desktop idle (how often type 3 would be demoted)? | C1/C2 counters on the candidate |
| O6 | Any `Notify (PRxx, 0x81)` in the AML | 0008 Part A step 6 |

Models: design and kernel facts by claude-opus-5-5/max (Lead). No code yet.
