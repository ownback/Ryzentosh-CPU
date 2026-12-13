# INTERFACES: Ryzentosh-CPU

External contracts of RyzentoshCPU.kext v0.1, and of the PM PlugIn that B1 adds (ADR-0002; not in a release yet).

## SMC keys (served through VirtualSMC)

| Key | Type | Attr | Value | Real-Mac reference |
|---|---|---|---|---|
| `PCPT` | spa5 | 0x81 | CPU package power, W (RAPL); read error SmcNotReadable until the first window and for about 0.5 s after the first read following a sleep | iMacPro1,1 (MacPro7,1 has none: ADR-0001 §9 Q4) |
| `TCXc` | sp78 | 0x81 | CPU die temperature, °C (Tctl); 0x8000 "can't be read" when the register is unreadable | MacPro7,1 |

A key is absent when its source didn't read correctly at start. The keys appear in VirtualSMC about 0.5 s after start
(after the first power window). A read returns the cached value and triggers a refresh (≥ 100 ms apart): the first read
after an idle returns the pre-idle value.

## IOKit

- `RyzentoshCPU` on `GNBD@0` (IOPCIDevice 1022:14d8 here), registered. Properties: `SMCKeys` (string, the keys served;
  set once VirtualSMC accepted the plugin),
  `CCDTemperatureSensors` (number, diagnostic for the topology work).
- `RyzentoshCPUSysctl` (main kext, `com.ryzentosh.cpu`) on `IOResources`, category `RyzentoshCPUSysctl`, registered.
  No properties. It owns the `machdep.ryzentosh` sysctl parents (see sysctl below).
- `RyzentoshCPUMCEBlock` (PlugIn `com.ryzentosh.cpu.mceblock`) on `IOPlatformExpertDevice`, category
  `AppleIntelMCEInterruptController`, AMD only. Not registered. Needs no other kext.
- `RyzentoshCPUPM` (PlugIn `com.ryzentosh.cpu.pm`, B1) on `IOResources`, category `RyzentoshCPUPM`. Needs no other
  kext. Its properties (ADR-0002 §5.7, §12 items 21–22):

| Property | Type | When | Value |
|---|---|---|---|
| `CStatesPhase` | string | from `start()`, updated by the worker | `waiting for platform`, `collecting`, `checking`, then `registered`, `refused` or `dry run complete` |
| `CStatesRegistered` | bool | from `start()` (false); true after `pmKextRegister` and `initComplete` | whether B1's MachineIdle is the kernel's idle |
| `CStatesReason` | string | on a refusal only | one stable reason (`pmGateReasonString`), e.g. `no-deep-state`, `cpu-set-count`, `shape-pmKextRegister`, `fadt-cst-cnt` |
| `CStatesGate` | dictionary | once, when the worker ends | the gate's report: `Reason`, `Checks` (each check: `passed`, `failed`, `not run`), the counts, `CPUID`, `FADT`, `PM1` (with `BM_RLD`), `CPUMap` (per nub: n, p, a, the `_CST` source), `WorkerStartNs` and, when registered, `RegisteredAtNs` (`mach_absolute_time`, ns since boot) |
| `CStates` | dictionary | computed when the properties are serialized (`ioreg -l`, `ioreg -r -c RyzentoshCPUPM`), once the blocks are published; a single-key lookup doesn't see it | `Registered`, `Tables` (per state: type, method, address, latency, power, target residency), `Usage` and `TimeNs` summed by state index, `CPUs` (per CPU: its table, `Usage` and `TimeNs` per state, `BudgetCapped`, `LimitCapped`, `PredictorStepDowns` per state, `BMDemotions`; ADR-0002 §5.7) |

## sysctl (B1)

Read-only strings under `machdep.ryzentosh.cpu.cstate`, created only after a registration (ADR-0002 §12 item 23):
`states` (each shared table: type, method, address, exit latency), `usage` (entries per state, summed over CPUs) and
`time_ns` (time per state in ns, summed over CPUs).

**The parents (review N1, done in A1, ownback/Ryzentosh#92).** The main kext owns the `machdep.ryzentosh` and
`machdep.ryzentosh.cpu` nodes (same names, flags and descriptions as B1's). Its `RyzentoshCPUSysctl` service registers
them once in `start()` and then publishes itself. The PlugIns register only their own node under `.cpu`. B1's
`cstate` node and its three leaves keep their names, types, access and handlers.

- **Mechanism: a runtime lookup over IOKit, with no link dependency** (`src/kext/SysctlParents.h`).
  - A PlugIn installs a first-publish notification for `RyzentoshCPUSysctl`, which fires now or later, so load order
    doesn't matter.
  - In the handler it calls `callPlatformFunction("RyzentoshCPUSysctlCpuList", …)` to get the `.cpu` children list.
  - It sets its node's `oid_parent` to that list and registers the node and leaves, once (a compare-and-swap).
- **Why not the alternatives:**
  - *Symbol export* would mean an OSBundleLibraries dependency on `com.ryzentosh.cpu`. That pulls in VirtualSMC and
    Lilu, which the PlugIns must not need (ADR-0001 §5, ADR-0002 §5.1). It would also break `make kclink`'s
    PlugIn-alone links.
  - *Walking `sysctl__machdep_children` by name* runs without xnu's sysctl lock and depends on xnu's private list
    layout.
  - *Publishing the pointer as a property* would show a kernel address in `ioreg`.
- **Absent parents fail closed.** If the main kext isn't loaded or its service never starts, the PM PlugIn logs one
  line (`… the cstate sysctls wait for it`) and registers nothing. The parents can't already be present twice: a
  PlugIn never registers a parent.
- **Unload rule.** The main kext never unregisters a parent: there is no `stop`/`free` path, and the kmod refuses to
  unload (`RCPU_REFUSE_UNLOAD=1`, Makefile `kmod_cpu.o`). So the parents outlive every child. A PlugIn that can unload
  must unregister its own children first. The PM PlugIn never unloads (`RCPU_REFUSE_UNLOAD=1`, Makefile:122).
- The main kext links `com.apple.kpi.bsd` for `sysctl_register_oid` and `sysctl__machdep_children`.

## Logging

- RyzentoshCPU and the MCE PlugIn: `os_log` default log, lines prefixed `RyzentoshCPU:` (Platform.h).
- The PM PlugIn: subsystem `com.ryzentosh.cpu`, category `pm` (OS_LOG_DEFAULT until `start()` created it), each line
  prefixed `RyzentoshCPUPM:`. A refusal is exactly one `os_log_fault` line, `refused: <reason> (check <check>); the
  kernel's hlt idle stays`, without the check for `thread-start` and `worker-memory`.

## Build variants (B1 test builds, never shipped)

`make c0`, `make c7-pmkextregister`, `make c7-pmcpucontrol`, `make c7-setpop` (or `make VARIANT=<name> …`) build the
whole bundle into `build/<name>/`. Only the PM PlugIn differs, and its `CFBundleShortVersionString` carries the mark
(`0.1.0-c0`, `0.1.0-c7-<name>`); `CFBundleVersion` and the bundle IDs are unchanged.
- `c0` (`RCPU_PM_DRYRUN=1`): every check through the block build, the callbacks-only `pmKextRegister` call included;
  nothing registered; `CStatesPhase` ends `dry run complete`.
- `c7-*` (`RCPU_PM_C7_PIN=1|2|3`): a registering build with the expected digest of `pmKextRegister`, `pmCPUControl`
  or `setPop` flipped, so it refuses with `shape-pmKextRegister`, `shape-pmCPUControl` or `shape-setPop`.

## OpenCore

`Kernel/Add` entries: `RyzentoshCPU.kext` (after Lilu and VirtualSMC),
`RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUMCEBlock.kext` and, with B1,
`RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext`. Each PlugIn is independent of the others; disabling the PM
entry is B1's rollback (ADR-0002 §9).

## Consumed

- VirtualSMC ≥ 1.0 plugin API (`VirtualSMCAPI::registerHandler`, `addKey`, `valueWithData`, `SubmitPlugin`).
  Tested against 1.3.8.
- Apple KPIs: iokit, libkern, mach, unsupported (`rdmsr_carefully`), IOPCIFamily; the MCE PlugIn only iokit, libkern,
  mach. The PM PlugIn: bsd, iokit, libkern, mach, private (`_mh_execute_header`, `getsegbynamefromheader`),
  unsupported, IOACPIFamily; through them `pmKextRegister`, `pmCPUControl`, `sysctlbyname`, `cpu_number`,
  `mach_absolute_time`, `os_log_create`.
- B1 hardware and firmware (PM PlugIn): `_CST` of the ACPI0007 devices, the FADT (PM1 ports, read once, never
  written by the gate), CPUID leaves 1, 5, 6; MachineIdle uses MONITOR/MWAIT, HLT, the `_CST` I/O ports and the PM1
  status ports (BM_STS, write-1-to-clear).
- Clocks: `mach_absolute_time`, `mach_continuous_time` (sleep detection; no power-management registration).
- Hardware: SMN index/data at config 0x60/0x64 of PCI 00:00.0 (exclusive user in macOS), MSRs C001_0299 / C001_029B.

## Conflicts

Don't load together with SMCProcessorAMD, SMCAMDProcessor or AMDRyzenCPUPowerManagement: they use the same SMN pair
and overlapping keys (PCPT). Don't load together with AppleMCEReporterDisabler (redundant).
