# ARCHITECTURE: Ryzentosh-CPU

One kext, **RyzentoshCPU.kext** (`com.ryzentosh.cpu`). v0.1 design: [ADR-0001](decisions/ADR-0001-v0.1-sensors-and-mce.md).

## Components

| Path | What | Runs where |
|---|---|---|
| `src/model/ZenThermal.*` | Tctl and per-CCD register decode, plausibility bounds | pure, host-tested |
| `src/model/PackagePower.*` | RAPL ESU decode and the package power meter (wrap, gaps, resets) | pure, host-tested |
| `src/model/SmcEncoding.*` | SMC sp78/sp96 two's-complement encoding, Apple's error codes | pure, host-tested |
| `src/model/CpuIdentity.*` | CPUID vendor/family/model decode, CCD register offset table | pure, host-tested |
| `src/kext/RyzentoshCPU.*` | IOService on PCI 00:00.0 (AMD root complex): SMN access, refresh, VirtualSMC plugin | kernel |
| `src/kext/SensorKeys.*` | The never-freed sensor cache and the `VirtualSMCValue` subclass behind TCXc/PCPT | kernel (readAccess in any context) |
| `src/kext/RyzentoshCPUMCEBlock.*` | Holds the `AppleIntelMCEInterruptController` match category on IOPlatformExpertDevice (AMD only) | kernel |
| `src/kext/Platform.h` | CPUID, `rdmsr_carefully`, clock, `os_log` | kernel |
| `src/kext/Info.plist`, `kmod_info.c` | Personalities, libraries, unload refusal | kext bundle |
| `third_party/` | Vendored Lilu 1.7.2 / VirtualSMC 1.3.8 SDK headers (BSD-3-Clause) | compile time |

## Entry points

- `RyzentoshCPU::probe/start` (personality `RyzentoshCPU`: IOPCIDevice, host-bridge class, vendor 1022, bus/dev/fn 0).
- `RyzentoshCPUMCEBlock::probe/start` (personality `RyzentoshCPUMCEBlock`: IOPlatformExpertDevice, category
  `AppleIntelMCEInterruptController`, score 1000).
- `CachedKey::readAccess()`: called by VirtualSMC on every SMC read of TCXc/PCPT.
- The timer action `RyzentoshCPU::refresh()` on the kext's own work loop.

## Build targets

`make test` (anywhere) · `make kext`, `analyze`, `package` (macOS + CLT) · `make symbols` (+ KDK 25G241) ·
`make kclink` (+ an OpenCore KextInject build; links Lilu → VirtualSMC → RyzentoshCPU into a boot KC copy).
