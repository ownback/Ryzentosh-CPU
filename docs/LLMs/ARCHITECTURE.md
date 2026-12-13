# ARCHITECTURE: Ryzentosh-CPU

One kext, **RyzentoshCPU.kext** (`com.ryzentosh.cpu`), with two PlugIns, both kernel KPIs only:
**RyzentoshCPUMCEBlock.kext** (`com.ryzentosh.cpu.mceblock`) and, from B1 on, **RyzentoshCPUPM.kext**
(`com.ryzentosh.cpu.pm`, idle states). v0.1 design: [ADR-0001](decisions/ADR-0001-v0.1-sensors-and-mce.md); B1:
[ADR-0002](decisions/ADR-0002-cstates-pmkextregister.md).

## Components

| Path | What | Runs where |
|---|---|---|
| `src/model/ZenThermal.*` | Tctl and per-CCD register decode, plausibility bounds | pure, host-tested |
| `src/model/PackagePower.*` | RAPL ESU decode and the package power meter (wrap, gaps, resets) | pure, host-tested |
| `src/model/SmcEncoding.*` | SMC sp78/spa5 two's-complement encoding, Apple's error codes | pure, host-tested |
| `src/model/CpuIdentity.*` | CPUID vendor/family/model decode, the family-19h gate, CCD register offset table | pure, host-tested |
| `src/model/RefreshPolicy.*` | Read-triggered refresh delay, the single power follow-up, when to submit to VirtualSMC | pure, host-tested |
| `src/kext/RyzentoshCPU.*` | IOService on PCI 00:00.0 (AMD root complex): SMN access, refresh, VirtualSMC plugin (single-owner claim) | kernel |
| `src/kext/RyzentoshCPUSysctl.*`, `SysctlParents.h` | The `machdep.ryzentosh` and `.cpu` sysctl parents (IOResources service) and how a PlugIn finds them at run time (INTERFACES.md, sysctl) | kernel |
| `src/kext/SensorKeys.*` | The never-freed sensor cache and the `VirtualSMCValue` subclass behind TCXc/PCPT | kernel (readAccess in any context) |
| `src/mceblock/RyzentoshCPUMCEBlock.*`, `Info.plist` | The PlugIn: holds the `AppleIntelMCEInterruptController` match category on IOPlatformExpertDevice (AMD only) | kernel |
| `src/kext/Platform.h` | CPUID, `rdmsr_carefully`, clocks (absolute + time asleep), `os_log` | kernel |
| `src/model/AcpiObject.h`, `CStateTable.*`, `Fadt.*`, `CpuJoin.*` | B1: the `_CST` view and parser, the CPU drops and the C1 rule, the FADT reader, the CPU-to-ACPI0007 join and the CPU-set check | pure, host-tested |
| `src/model/IdleSelect.h`, `PmLatency.h` | B1's hot path: the state choice, the predictor, the two latency limits (header-only, always inlined) | pure, host-tested; inlined into MachineIdle |
| `src/model/PmGate.*`, `PmLayout.h`, `KernelShape.*`, `KernelPins25G241.h`, `Sha256.*` | B1's start and registration gate over `PmPlatform` (a struct of hooks), the per-CPU block layout, the kernel layouts and the build check's shape pins | pure, host-tested |
| `src/pm/RyzentoshCPUPM.*`, `Info.plist` | The PM PlugIn's service: IOResources personality, the single-instance claim, the worker thread, `serializeProperties` (adds `CStates`) | kernel |
| `src/pm/PmAdapter.*`, `PmLog.h` | Every `PmPlatform` hook over IOKit, IOACPIFamily and the kernel KPIs; the `CStatesGate` report, `CStates`, the sysctls; the C0/C7 switches | kernel (worker thread, ioreg, sysctl) |
| `src/pm/PmIdle.*` | `MachineIdle`, the four latency setters/getters, the constant dispatch table, the published block layout | kernel (any CPU, IF=0; audited by `make audit`) |
| `src/kext/Info.plist`, `kmod_info.c` | Sensor personality and libraries; kmod_info for both binaries (unload refusal for the sensor kext only) | kext bundle |
| `third_party/` | Vendored Lilu 1.7.2 / VirtualSMC 1.3.8 SDK headers (BSD-3-Clause) | compile time |

## The PM PlugIn (B1, ADR-0002)

- **Bundle:** `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext`, `com.ryzentosh.cpu.pm`. Its own OpenCore
  entry, so it can be disabled alone (rollback, §9). Kernel KPIs and IOACPIFamily only; it never imports Lilu or
  VirtualSMC, and it shares no code or state with the sensor kext or the MCE PlugIn. Its one run-time contact with the
  main kext is the sysctl parent, found over IOKit (INTERFACES.md, sysctl). The kmod refuses to
  unload: a registered dispatch table can't be withdrawn.
- **Start:** the personality matches IOResources. `start()` takes the single-instance claim, publishes
  `CStatesPhase` "waiting for platform" and starts one kernel thread. Everything else runs on that thread.
- **The gate** (`runPmGate`, model code over `PmPlatform`): wait for the platform expert and for the processor and
  ACPI0007 nubs to go quiet; collect the CPUs, each CPU's `_CST` and the FADT; check the five kernel shapes, the
  `pmDispatch` address, `machdep.xcpm.mode`, the CPU set; `pmKextRegister(102, NULL, &callbacks)`; the callback shapes,
  `GetLCPU`; the CPU drops and the C1 rule; at least one state deeper than C1; build the per-CPU blocks and publish
  them; check again; then `pmKextRegister(102, &table, &callbacks)` and `initComplete`. Any failure registers
  nothing and leaves the kernel's `hlt` idle, with one fault line and `CStatesReason`.
- **The hot path:** the kernel's `machine_idle` calls `rcpu_pm_machine_idle` (MachineIdle) with IF=0 on every idle
  entry. It reads only its CPU's wired block and the shared constant tables, calls only `cpu_number` and
  `mach_absolute_time`, and enters C1 (MWAIT or `sti; hlt; cli`), C2 or C3 (an I/O port read). The four latency
  setters are one atomic store or load each. `make audit` checks the linked binary.
- **Test builds:** `make c0` (the dry run: every check, nothing registered) and `make c7-*` (one shape pin flipped,
  so that check refuses), each into `build/<name>/`.

## Entry points

- `RyzentoshCPU::probe/start` (personality `RyzentoshCPU`: IOPCIDevice, host-bridge class, vendor 1022, bus/dev/fn 0,
  AMD family 19h).
- `RyzentoshCPUSysctl::start` (personality `RyzentoshCPUSysctl`: IOResources) and its `callPlatformFunction`.
- `RyzentoshCPUMCEBlock::probe/start` (personality `RyzentoshCPUMCEBlock`: IOPlatformExpertDevice, category
  `AppleIntelMCEInterruptController`, score 1000).
- `RyzentoshCPUPM::start` (personality `RyzentoshCPUPM`: IOResources) and its worker, `RyzentoshCPUPM::workerMain`.
- The registered dispatch table: `rcpu_pm_machine_idle` and `rcpu_pm_{set,get}_max_{bus,int}_delay`, called by the
  kernel's PM code on any CPU.
- `RyzentoshCPUPM::serializeProperties` (ioreg) and the `machdep.ryzentosh.cpu.cstate` sysctl handlers.
- `CachedKey::readAccess()`: called by VirtualSMC on every SMC read of TCXc/PCPT.
- The timer action `RyzentoshCPU::refresh()` on the kext's own work loop; it submits the plugin to VirtualSMC after the
  first power window.

## Build targets

`make test` (anywhere) · `make kext`, `analyze`, `package`, `audit` (macOS + CLT) · `make symbols`,
`shapes-check` (+ KDK 25G241) · `make kclink` (+ an OpenCore KextInject build; links Lilu → VirtualSMC →
RyzentoshCPU → both PlugIns into a boot KC copy, then each PlugIn alone) · `make c0`, `make c7-pmkextregister`,
`c7-pmcpucontrol`, `c7-setpop` (B1's test builds; `VARIANT=<name>` selects one for any target).
