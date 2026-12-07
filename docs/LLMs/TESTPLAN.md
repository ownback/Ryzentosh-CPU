# TESTPLAN: Ryzentosh-CPU

| Parity target | Test | Host or device | Status |
|---|---|---|---|
| Tctl decoded as the hardware defines it (range bits, error responses, bounds) | `tests/host/test_thermal.cpp` | host | pass (37 tests / 171 checks, clang + gcc, ASan/UBSan) |
| Package power from RAPL is right and never absurd (wrap, gaps, reset, units) | `tests/host/test_power.cpp` | host | pass |
| SMC encodings match a real Mac's codes (0x20A0, 0x24B8, 0x8000, 0x8100, PCPT spa5 0x0690); family-19h gate | `tests/host/test_encoding.cpp` | host | pass |
| No polling; one follow-up per baseline; submit only after the first window; a sleep inside a window re-baselines | `tests/host/test_refresh.cpp`, `test_power.cpp` | host | pass |
| Both binaries build clean, every import resolves, PlugIn free of Lilu/VirtualSMC, analyzer clean | `make kext symbols analyze` | bench (CLT + KDK 25G241) | rerun after review fixes |
| OpenCore can inject it after Lilu and VirtualSMC, and the PlugIn alone | `make kclink` | bench (boot KC copy) | rerun after review fixes |
| P1 loads; services attached as designed | `kmutil showloaded`, ioreg | candidate boot | pending |
| P2 no AppleIntelMCEReporter, no panic (weak while the root has board-ix) | `kmutil showloaded`, ioreg | candidate boot | pending |
| P2b as P2 with board-id restored (E-AGDP candidate): the real MCE test | `kmutil showloaded`, ioreg | E-AGDP candidate (post-0.1) | pending |
| P3 TCXc (sp78, 0x81) and PCPT (spa5, 0x81) readable as SMC keys | SMC key reader | candidate boot | pending |
| P4 idle values plausible vs Linux k10temp/rapl (bridge 0007) | compare | candidate boot | pending |
| P5 values follow an all-core load and recover | `yes` × 24, 60 s | candidate boot | pending |
| P6 no CPU time without readers | `top`/`spindump` | candidate boot | pending |
| P7 no regressions; valid values after sleep/wake ×3, no PCPT spike after wake | RC checklist | candidate boot / RC soak | pending |
| P8 first read after idle is the pre-idle value, the next one current (documented) | SMC key reader | candidate boot | pending |

Details and pass criteria: ADR-0001 §8.
