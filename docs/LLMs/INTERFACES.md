# INTERFACES: Ryzentosh-CPU

External contracts of RyzentoshCPU.kext v0.1, of the PM PlugIn that B1 adds (ADR-0002), and of the HV PlugIn that A1
adds (ADR-0004; milestone M1, a skeleton). Neither PlugIn is in a release yet.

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

- `RyzentoshCPUHV` (PlugIn `com.ryzentosh.cpu.hv`, A1, ADR-0004 §4.1) on `IOResources` (`IOResourceMatch` "IOKit"),
  category **`AppleHV`**, `IOProbeScore` 1000, registered. AppleHV's personality has the same provider and match keys
  and no `IOProbeScore`, so this one holds the category and AppleHV doesn't attach. `probe()` declines unless the
  CPU passes ADR-0004 §4.2's gates (AMD family 19h, SVM, VM_CR.SVMDIS 0, NP, LbrVirt, NRIPS, VmcbClean,
  FlushByAsid, DecodeAssists, V_SPEC_CTRL, VNMI, ≥ 64 ASIDs); then AppleHV attaches as today. Needs no other kext.
  No user client. Properties:

| Property | Type | When | Value |
|---|---|---|---|
| `HVBuild` | string | from `start()` | `production`, `publish-test`, `t16a-shape`, `t16b-bounds` or `t16c-guard` |
| `HVSupportPublished` | bool | from `start()` (false); updated by the publish thread call | whether this PlugIn stored `kern.hv_support` = 1 |
| `HVSupportReason` | string | from `start()`; updated on a thread-table failure or by the publish | `not-in-this-build` (production: never published at M1), `pending` (before the thread call ran), `none` (published), `thread-traps`, or a refusal: `shape`, `bounds`, `initial-value`, `root-mounted`, `read-back` |
| `HVSupportOrdered` | bool | after a publish only | true when the root wasn't mounted yet at step 5 (ADR-0004 §3.2.1) |

  Once its task trap table is registered the service can't be terminated and the kmod refuses to unload (a runtime
  gate; before that it unloads normally).

## Hypervisor.framework (A1, M1)

- **Traps** (`machdep` syscalls 0x3000000 | 0 and | 1): 14 task and 14 thread traps are registered (`hv_set_traps`),
  with the callbacks (`hv_set_callbacks`). At M1 they are stubs:
  - task trap 0 (`hv_vm_create`) answers HV_ERROR (0xfae94001), as AppleHV does on this CPU today;
  - with no VM, task traps 1, 4 and 12 answer HV_NO_DEVICE (A0), and with no vCPU thread trap 13 does (O13); the
    other task traps HV_NO_DEVICE and every other thread trap HV_ERROR (provisional, ADR-0004 O25);
  - if the thread table failed to register, every task trap answers HV_ERROR.
- **`kern.hv_support`**: the production build leaves it 0. Only the `hv-publish` build (and the T16 builds, which
  refuse on purpose) run the ADR-0004 §3.2 publish, from a thread call entered at the end of `start()`.
  `kern.hv_vmm_present` is never touched.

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

**`kern.hv` (A1, the HV PlugIn; AppleHV's names, ADR-0004 §4.11).** Registered by `start()`, never removed once the
trap tables are registered: `kern.hv` and `kern.hv.clock` (nodes), `kern.hv.clock.tsc_base` and
`kern.hv.clock.tsc_clock_last` (quad, read-only), `kern.hv.clock.generation` (int, read-only, ≥ 1). They mirror the
clock commpage, which suspend and resume update. `kern.hv.vmx_mitigations` and `kern.hv.vmx_supported_mitigations`
come with M2 (§4.13).

## Logging

- RyzentoshCPU and the MCE PlugIn: `os_log` default log, lines prefixed `RyzentoshCPU:` (Platform.h).
- The PM PlugIn: subsystem `com.ryzentosh.cpu`, category `pm` (OS_LOG_DEFAULT until `start()` created it), each line
  prefixed `RyzentoshCPUPM:`. A refusal is exactly one `os_log_fault` line, `refused: <reason> (check <check>); the
  kernel's hlt idle stays`, without the check for `thread-start` and `worker-memory`.
- The HV PlugIn: subsystem `com.ryzentosh.cpu`, category `hv`, each line prefixed `RyzentoshCPUHV:`. The first
  `probe()` of a boot logs one line: `probe: SVM usable (NASID …, SVM EDX …, VM_CR …)`, or on a no-go one
  `os_log_fault`,
  `probe declined: <reason> (VM_CR …, read …); AppleHV takes the category`. Every start or publish failure is exactly
  one fault line (`start failed at <step>…`, `the thread trap table didn't register…`, `kern.hv_support not
  published: <reason>…`, or the step-5 `…root was mounted by step 5…`). The publish builds also log the kernel header
  and `__TEXT` vmaddr (O12), the publish address and `mach_absolute_time`, and `hv_get_support()` before and after
  the attempt.

## Build variants (test builds, never shipped)

No variant is selected by a boot-arg. `make <name>` (or `make VARIANT=<name> …`) builds the whole bundle into
`build/<name>/RyzentoshCPU.kext`. Only one PlugIn differs, and its `CFBundleShortVersionString` carries the mark
(`0.1.0-<name>`); `CFBundleVersion` and the bundle IDs are unchanged. Check one further with
`make VARIANT=<name> symbols kclink`.

**HV PlugIn (A1, M1; ADR-0004 §3.2, §9 T1 and T16).** The default `make kext` is the production build
(`build/RyzentoshCPU.kext`, HV `0.1.0`): everything registered, `kern.hv_support` never published.
- `make hv-publish` → `build/hv-publish/RyzentoshCPU.kext` (HV `0.1.0-hv-publish`, `RCPU_HV_PUBLISH=1`): the §3.2
  publish from a thread call entered at the end of `start()` (T1).
- `make hv-t16a-shape` → `build/hv-t16a-shape/…` (`RCPU_HV_T16=1`): the decoder expects one byte of the frame form
  changed; refuses with `shape`.
- `make hv-t16b-bounds` → `build/hv-t16b-bounds/…` (`RCPU_HV_T16=2`): the bounds check uses `__DATA,__data`;
  refuses with `bounds`.
- `make hv-t16c-guard` → `build/hv-t16c-guard/…` (`RCPU_HV_T16=3`): the thread call is entered 30 s after
  `start()`, after the root mount; refuses with `root-mounted`.
- Guards (reviewer F3 on M1): only `VARIANT` sets `HV_DEFS` (set any other way, from the command line or the
  environment, the Makefile stops); `make kext` fails if the HV binary imports `_hv_get_support` without a variant
  suffix; `make package` refuses any `VARIANT`. `tools/ci.sh` builds all four on the macOS runner.

**PM PlugIn (B1).**

`make c0`, `make c7-pmkextregister`, `make c7-pmcpucontrol`, `make c7-setpop` (each also audited).
- `c0` (`RCPU_PM_DRYRUN=1`): every check through the block build, the callbacks-only `pmKextRegister` call included;
  nothing registered; `CStatesPhase` ends `dry run complete`.
- `c7-*` (`RCPU_PM_C7_PIN=1|2|3`): a registering build with the expected digest of `pmKextRegister`, `pmCPUControl`
  or `setPop` flipped, so it refuses with `shape-pmKextRegister`, `shape-pmCPUControl` or `shape-setPop`.

## OpenCore

`Kernel/Add` entries: `RyzentoshCPU.kext` (after Lilu and VirtualSMC),
`RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUMCEBlock.kext` and, with B1,
`RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext` and, with A1,
`RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUHV.kext` (MinKernel/MaxKernel 25.x, like the MCE block). Each PlugIn is
independent of the others; disabling the PM entry is B1's rollback (ADR-0002 §9), disabling the HV entry is A1's
(ADR-0004 §10: AppleHV takes the category again).

## Consumed

- VirtualSMC ≥ 1.0 plugin API (`VirtualSMCAPI::registerHandler`, `addKey`, `valueWithData`, `SubmitPlugin`).
  Tested against 1.3.8.
- Apple KPIs: iokit, libkern, mach, unsupported (`rdmsr_carefully`), IOPCIFamily; the MCE PlugIn only iokit, libkern,
  mach. The PM PlugIn: bsd, iokit, libkern, mach, private (`_mh_execute_header`, `getsegbynamefromheader`),
  unsupported, IOACPIFamily; through them `pmKextRegister`, `pmCPUControl`, `sysctlbyname`, `cpu_number`,
  `mach_absolute_time`, `os_log_create`. The HV PlugIn: bsd, iokit, libkern, mach, private, unsupported; through them
  `hv_set_traps`, `hv_set_callbacks`, `hv_release_callbacks`, `sysctl_register_oid` under `sysctl__kern_children`,
  `rdmsr_carefully` (VM_CR), `IOBufferMemoryDescriptor` (the commpage), and in the publish builds `hv_get_support`,
  `_mh_execute_header`, `getsegbynamefromheader`, `getsectdatafromheader`, `vfs_rootvnode`, `vnode_put`,
  `sysctlbyname`, `thread_call_*`.
- B1 hardware and firmware (PM PlugIn): `_CST` of the ACPI0007 devices, the FADT (PM1 ports, read once, never
  written by the gate), CPUID leaves 1, 5, 6; MachineIdle uses MONITOR/MWAIT, HLT, the `_CST` I/O ports and the PM1
  status ports (BM_STS, write-1-to-clear).
- Clocks: `mach_absolute_time`, `mach_continuous_time` (sleep detection; no power-management registration).
- Hardware: SMN index/data at config 0x60/0x64 of PCI 00:00.0 (exclusive user in macOS), MSRs C001_0299 / C001_029B.
- HV PlugIn hardware (read only at M1): CPUID leaves 0, 1, 8000_0000, 8000_0001 and 8000_000A and MSR C001_0114
  (VM_CR, through `rdmsr_carefully`) in `probe()`; `rdtsc` for the clock commpage. Nothing writes EFER or any SVM MSR.

## Conflicts

Don't load together with SMCProcessorAMD, SMCAMDProcessor or AMDRyzenCPUPowerManagement: they use the same SMN pair
and overlapping keys (PCPT). Don't load together with AppleMCEReporterDisabler (redundant). Don't load the HV PlugIn
together with another hypervisor backend (RyzenHV, AMDVirt, amdhv): xnu takes one trap table per kind.
