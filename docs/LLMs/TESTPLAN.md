# TESTPLAN: Ryzentosh-CPU

| Parity target | Test | Host or device | Status |
|---|---|---|---|
| Tctl decoded as the hardware defines it (range bits, error responses, bounds) | `tests/host/test_thermal.cpp` | host | pass (37 tests / 171 checks, clang + gcc, ASan/UBSan) |
| Package power from RAPL is right and never absurd (wrap, gaps, reset, units) | `tests/host/test_power.cpp` | host | pass |
| SMC encodings match a real Mac's codes (0x20A0, 0x24B8, 0x8000, 0x8100, PCPT spa5 0x0690); family-19h gate | `tests/host/test_encoding.cpp` | host | pass |
| No polling; one follow-up per baseline; submit only after the first window; a sleep inside a window re-baselines | `tests/host/test_refresh.cpp`, `test_power.cpp` | host | pass |
| Both binaries build clean, every import resolves, PlugIn free of Lilu/VirtualSMC, analyzer clean | `make kext symbols analyze` | bench (CLT + KDK 25G241) | rerun after review fixes |
| OpenCore can inject it after Lilu and VirtualSMC, and the PlugIn alone | `make kclink` | bench (boot KC copy) | rerun after review fixes |
| P1 loads; services attached as designed | `tools/pcheck/p-checks.sh` | EFI#34 / #35 boot | **pass** 2026-12-07 |
| P2 no AppleIntelMCEReporter, no panic (weak while the root has board-ix) | `tools/pcheck/p-checks.sh` | EFI#34 / #35 boot | **pass** 2026-12-07 |
| P2b as P2 with board-id restored (E-AGDP candidate): the real MCE test | `kmutil showloaded`, ioreg | E-AGDP candidate (post-0.1) | pending |
| P3 TCXc (sp78, 0x81) and PCPT (spa5, 0x81) readable as SMC keys | `tools/pcheck/smckey.c` | EFI#34 / #35 boot | **pass** 2026-12-07 |
| P4 idle values plausible (49 °C, 29 W); the Linux comparison is open | `tools/pcheck/p-checks.sh` | EFI#35 boot | **pass** (ranges) 2026-12-07 |
| P5 values follow an all-core load and recover (relative criteria; 29 → 77 W, 49 → 64 °C, back) | `tools/pcheck/p-checks.sh` @99fb2dd | EFI#35 boot | **pass** 2026-12-07; all-core 4958 MHz (FINDINGS F-0001) |
| P6 no CPU time without readers | design + review | n/a | by design (not measured) |
| P7 no regressions; sleep/wake | RC checklist | RC soak | sleep N/A for 0.1 (the firmware framebuffer blocks system sleep) |
| P8 first read after idle is the pre-idle value, the next one current (documented) | `tools/pcheck/p-checks.sh` | EFI#35 boot | **seen** 2026-12-07 (49.1 → 62.4 °C) |

Details and pass criteria: ADR-0001 §8.

## B1: idle states through `pmKextRegister` (ADR-0002 §8; `com.ryzentosh.cpu.pm`)

Host rows run with `make test` (any C++17 compiler, ASan/UBSan). Bench rows run on the dev install in a `/tmp` clone
with `KDK=$HOME/Developer/KDKs/KDK_26.7.1_25G241.kdk` and, for `shapes-check`, the CLT's llvm tools on `PATH`.
Candidate rows run on a staged EFI after the Orchestrator's boot; the ioreg/log reads are read-only.

| # | Pass mark (ADR-0002 §8) | Commands | Where | Status |
|---|---|---|---|---|
| H1 | `_CST` parser: the BIOS 4005 package parses to §3.7's three states; malformed packages (bad count, wrong types, missing register, unknown space, duplicates, more than 8 states) are refused or dropped as specified; after the drops, state 0 is a C1 (a HALT C1 inserted where the `_CST` has none or its C1 was dropped, ADR-0002 §12 item 31) | `make test` (`tests/host/test_cst.cpp`) | host | pass (199 tests, 2026-12-12) |
| H2 | State choice: budget (`rtcPop` 0 = unbounded, past = 0), latency limit (under 1 µs still allows C1; initial limit none), predictor constants, BM_STS demotion (never to a type-3 state once state 0 is a C1) | `make test` (`test_idle.cpp`) | host | pass |
| H3 | Dispatch table: exactly the five fields set; sizes and offsets equal the 25G241 DWARF; 0x1590 + 0x60 = 0x15f0, 0x1590 + 0x68 = 0x15f8 | `make test` (`test_pmlayout.cpp`, `test_pmlatency.cpp`); `make shapes-check` (bench) | host, bench | pass |
| H4 | The join keyed by `processor-number` (CPU 2 → C002, CPU 1 → C001, CPU 12 → C00C); provider `_CST` wins; no/two devices → HLT with reason; gaps, duplicates, out-of-range or APIC mismatch → refusal | `make test` (`test_cpujoin.cpp`) | host | pass |
| H5 | Every refusal of §5.2–§5.3: no registration and exactly one reason (incl. the C7 flipped pins: no PM call for pmKextRegister/pmCPUControl, one callbacks-only call for setPop; zero CPU nubs is `cpu-set-count` before the FADT read); the drop rules and the C1 insertion; `publishBlocks` once, before `registerDispatch` (and in the dry run); the single-instance claim | `make test` (`test_pmgate.cpp`) | host | pass |
| H6 | FADT reader over whole tables: revision 1/2 vs ≥ 3 blocks, short table, no PM1b; type 3 dropped for hardware-reduced, non-SystemIO PM1a, PM1a 0, PM1_EVT_LEN < 4; unreadable or `CST_CNT` ≠ 0 → refusal | `make test` (`test_fadt.cpp`) | host | pass |
| H7 | Linked PlugIn: `rcpu_pm_machine_idle` calls/jumps only to `_cpu_number` and `_mach_absolute_time`; the four setters/getters call nothing; no indirect or out-of-function branch; no `lck_*`, `IOLock*`, `IOSimpleLock*`, `IOMalloc*`, `kalloc*`, `kfree*`, `OSMalloc*`, `___stack_chk_*`, `mem*`/`bzero` reference; no `%xmm`/`%ymm`/`%zmm` operand; every `sti` immediately followed by `hlt; cli` (MachineIdle holds at least one). C0 mode: exactly one `_pmKextRegister` call site, no `hookRegisterDispatch` | `make audit`; `make c0` (runs `audit --c0`); `make VARIANT=<name> audit` | bench (nm, otool) | **pass** 2026-12-12: registering build 2 call sites; C0 1; C7 ×3 hot path pass. The `sti` and vector rules (review fix round): fail as they should on crafted objects; the real builds pending the Mac pass |
| B1 | Builds clean; every import resolves against the KDK and the declared libraries; OpenCore's injector links it (full, and each PlugIn alone); analyzer clean; pins match the KDK | `make kext symbols kclink analyze shapes-check audit`; per test build `make c0` / `make c7-<name>` then `make VARIANT=<name> audit kclink` | bench | **pass** 2026-12-12 (all five builds; PM PlugIn 338/338 imports) |
| C0 | **Dry run** (`build/c0/`, PlugIn `CFBundleShortVersionString` 0.1.0-c0): every check through step 10 passes; 24 CPUs and 24 ACPI0007 devices after the wait; the (n, p, a) map equals §3.5; 24 tables equal §3.7; `CST_CNT` 0; PM1a 0x800 or the logged value explained (O9); the pinned shapes match the running kernel; nothing registered | `ioreg -lw0 -c RyzentoshCPUPM`: `CStatesPhase` = "dry run complete", `CStatesRegistered` = No, no `CStatesReason`, `CStatesGate` (`Checks` all passed, `CPUNubs`/`ACPI0007Devices` 24, `CPUMap`, `FADT` with `CST_CNT` 0 and `PM1aStatusPort`, `PM1` with BM_RLD), `CStates` (`Tables`); `/usr/bin/log show --last boot --predicate 'subsystem == "com.ryzentosh.cpu"'`; `sysctl kern.uuid` = 1291D44A-C0CD-3AC7-A9E4-CA2749B33959 exactly (report-only, §12 item 9); `sysctl machdep.xcpm.mode` = 0. `log show` may miss kext lines (as with v0.1), so ioreg's `CStatesGate` is the authority | candidate | pending (build ready) |
| C1 | Registration logged; `machdep.ryzentosh.cpu.cstate` shows the table; C2 and C3 entries increase on all 24 CPUs; time from boot to registration recorded | `sysctl machdep.ryzentosh.cpu.cstate`; `ioreg -lw0 -c RyzentoshCPUPM` (`CStatesRegistered` = Yes, `CStates` → `CPUs`) twice, 10 s apart | candidate | pending |
| C2 | Package idle ≥ 3 W below 28.3 W (binding); B1's saving against C1 only ≥ 2.1 W (Linux: 4.1 W, §12 item 30); C3 ≥ 50% of idle time at desktop idle; every CPU has non-zero C2 and C3 entries; mean time per C2/C3 entry ≥ that state's exit latency | `tools/pcheck/b0-measure.sh idle` (30 s settle, 120 s); `sysctl machdep.ryzentosh.cpu.cstate` (`usage`, `time_ns`) and `ioreg` `CStates` before and after | candidate | pending |
| C3 | With a latency holder active (`IOPlatformMaxBusDelay` < 350 µs, e.g. HDMI audio or a USB transfer), two counter reads taken while it holds show zero new C3 entries | `ioreg -lw0 \| grep IOPlatformMaxBusDelay`; `sysctl machdep.ryzentosh.cpu.cstate` twice | candidate | pending |
| C4 | Sleep/wake ×10: after each wake residency and idle W return to C2's values; P1–P8 sensors, no MCE, no panics; 1T/24T clocks within 1% | as C2, plus `tools/pcheck/p-checks.sh`, `tools/pcheck/cpufreq.c` | candidate | pending |
| C5 | 12 h soak, mixed load and idle: no hang, no panic | soak, then `log show` / panic reports | candidate | pending |
| C6 | Rollback drill: the PlugIn's `Kernel → Add` entry disabled → `hlt` idle, everything else unchanged | `kmutil showloaded \| grep ryzentosh`; `ioreg -c RyzentoshCPUPM` empty; `tools/pcheck/p-checks.sh` | candidate | pending |
| C7 | **Fail-closed builds** `build/c7-pmkextregister/`, `c7-pmcpucontrol/`, `c7-setpop/` (suffix `-c7-<name>`): the first two fail before any PM call, the third after the callbacks-only call; each boots with `hlt` idle, exactly one fault line naming the check, `CStatesRegistered` = No, everything else working | `ioreg -lw0 -c RyzentoshCPUPM`: `CStatesReason` = "shape-pmKextRegister", "shape-pmCPUControl" or "shape-setPop" respectively, `CStatesGate` → `Checks` (that check failed, later ones not run); the fault line in `log show` (ioreg authoritative); `tools/pcheck/p-checks.sh` | candidate | pending (builds ready) |
| C8 | Timer lateness (new `tools/pcheck/timerlat.c`, 10 000 samples at 1, 2, 5, 10 ms, B1 vs C1 only): B1's p99 and max exceed C1-only's by ≤ 400 µs at each interval | `timerlat` (to be written) | candidate | pending |
| C9 | A forced panic while the CPUs idle in C3 reaches the panic log and the reboot | the Orchestrator's method | candidate | pending |
| C10 | 30 min HDMI and USB audio at idle with zero dropouts; a wake-heavy benchmark (24 threads, 1 ms timer loops) within 5% of C1-only throughput at no more package power | audio playback; benchmark (to be chosen) with `b0-measure.sh` | candidate | pending |
