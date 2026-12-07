# INTERFACES: Ryzentosh-CPU

External contracts of RyzentoshCPU.kext v0.1.

## SMC keys (served through VirtualSMC)

| Key | Type | Attr | Value | Real-Mac reference |
|---|---|---|---|---|
| `PCPT` | sp96 | 0x80 | CPU package power, W (RAPL); 0 until the first valid window | iMac19,1 |
| `TCXc` | sp78 | 0x81 | CPU die temperature, °C (Tctl); 0x8000 "can't be read" when the register is unreadable | MacPro7,1 |

A key is absent when its source didn't read correctly at start.

## IOKit

- `RyzentoshCPU` on `GNBD@0` (IOPCIDevice 1022:14d8 here), registered. Properties: `SMCKeys` (string, the keys served),
  `CCDTemperatureSensors` (number, diagnostic for the topology work).
- `RyzentoshCPUMCEBlock` on `IOPlatformExpertDevice`, category `AppleIntelMCEInterruptController`. Not registered.

## Consumed

- VirtualSMC ≥ 1.0 plugin API (`VirtualSMCAPI::registerHandler`, `addKey`, `valueWithData`, `SubmitPlugin`).
  Tested against 1.3.8.
- Apple KPIs: iokit, libkern, mach, unsupported (`rdmsr_carefully`), IOPCIFamily.
- Hardware: SMN index/data at config 0x60/0x64 of PCI 00:00.0 (exclusive user in macOS), MSRs C001_0299 / C001_029B.

## Conflicts

Don't load together with SMCProcessorAMD, SMCAMDProcessor or AMDRyzenCPUPowerManagement: they use the same SMN pair
and overlapping keys (PCPT). Don't load together with AppleMCEReporterDisabler (redundant).
