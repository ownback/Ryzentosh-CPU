# INTERFACES: Ryzentosh-CPU

External contracts of RyzentoshCPU.kext v0.1.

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
- `RyzentoshCPUMCEBlock` (PlugIn `com.ryzentosh.cpu.mceblock`) on `IOPlatformExpertDevice`, category
  `AppleIntelMCEInterruptController`, AMD only. Not registered. Needs no other kext.

## OpenCore

Two `Kernel/Add` entries: `RyzentoshCPU.kext` (after Lilu and VirtualSMC) and
`RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUMCEBlock.kext` (independent of the others).

## Consumed

- VirtualSMC ≥ 1.0 plugin API (`VirtualSMCAPI::registerHandler`, `addKey`, `valueWithData`, `SubmitPlugin`).
  Tested against 1.3.8.
- Apple KPIs: iokit, libkern, mach, unsupported (`rdmsr_carefully`), IOPCIFamily; the PlugIn only iokit, libkern, mach.
- Clocks: `mach_absolute_time`, `mach_continuous_time` (sleep detection; no power-management registration).
- Hardware: SMN index/data at config 0x60/0x64 of PCI 00:00.0 (exclusive user in macOS), MSRs C001_0299 / C001_029B.

## Conflicts

Don't load together with SMCProcessorAMD, SMCAMDProcessor or AMDRyzenCPUPowerManagement: they use the same SMN pair
and overlapping keys (PCPT). Don't load together with AppleMCEReporterDisabler (redundant).
