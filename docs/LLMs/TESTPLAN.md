# TESTPLAN: Ryzentosh-CPU

| Parity target | Test | Host or device | Status |
|---|---|---|---|
| Tctl decoded as the hardware defines it (range bits, error responses, bounds) | `tests/host/test_thermal.cpp` | host | pass (27 tests / 116 checks, clang + gcc, ASan/UBSan) |
| Package power from RAPL is right and never absurd (wrap, gaps, reset, units) | `tests/host/test_power.cpp` | host | pass |
| SMC encodings match a real Mac's codes (0x20A0, 0x24B8, 0x8000, 0x8100) | `tests/host/test_encoding.cpp` | host | pass |
| Builds clean for the kernel, every import resolves, analyzer clean | `make kext symbols analyze` | bench (CLT + KDK 25G241) | pass 2026-12-07 |
| OpenCore can inject it after Lilu and VirtualSMC | `make kclink` | bench (boot KC copy) | pass 2026-12-07 (310/310 imports) |
| P1 loads; services attached as designed | `kmutil showloaded`, ioreg | candidate boot | pending |
| P2 no AppleIntelMCEReporter, no panic | `kmutil showloaded`, ioreg | candidate boot | pending |
| P3 TCXc (sp78, 0x81) and PCPT (sp96) readable as SMC keys | SMC key reader | candidate boot | pending |
| P4 idle values plausible vs Linux k10temp/rapl (bridge 0007) | compare | candidate boot | pending |
| P5 values follow an all-core load and recover | `yes` × 24, 60 s | candidate boot | pending |
| P6 no CPU time without readers | `top`/`spindump` | candidate boot | pending |
| P7 no regressions; valid values after sleep/wake ×3 | RC checklist | candidate boot / RC soak | pending |

Details and pass criteria: ADR-0001 §8.
