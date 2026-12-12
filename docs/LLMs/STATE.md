# STATE: Ryzentosh-CPU

Updated: 2026-12-12 (revision 5 round, ADR-0002 revision 5, by the implementer claude-opus-5-5; the bench C2 fix
round, the review fix round and rounds A–C earlier that day), branch
`feature/14-b1-cstates` (issue ownback/Ryzentosh#14, draft PR #10).

## 2026-12-09 — Workflow policy sync

- Instruction files now follow the central ADR-0007 workflow: this component thread is led by a Project Architect; implementation, testing, and independent review are delegated as scoped roles.
- Human issues stay in this component repository. AI-discovered cross-project issues are tracked in `ownback/Ryzentosh` and target this component.
- Driver plans requiring Apple behavior/interface knowledge need a reverse-engineering report before planning; fresh PR threads use concise handoffs.
- No product code, issue, PR, or hardware state was changed in this policy sync. Earlier state below is preserved as the component status snapshot.

## Phase
**Phase 2, B1 implementation.**
- CPU#9 (ADR-0002 revision 3) is merged (689f28e). Main is merged into the feature branch (fd94dee).
- B1 host model, part 1 is committed (088a69d): the `_CST` parser and CPU drops, the FADT reader, the idle choice and
  predictor (H1, H2, H6 and the H5 drop cases), written tests first.
- Part 2 is committed (f7ed2f9): the fail-closed build check (SHA-256 pins of masked kernel-function shapes, generated
  from the KDK kernel), the PM layouts (H3) and the CPU join (H4). 123 host tests. ADR-0002 §12 records the
  implementation decisions.
- Part 3 round A is committed (e9b65d8 docs, b94a499 model): the gate runner (H5) with the C0 dry-run variant and the
  latency setters (H3). 181 host tests.
- Part 3 round B is committed: the `RyzentoshCPUPM` PlugIn's kernel code (`src/pm/`), built and checked on the bench
  (`make kext symbols kclink analyze shapes-check` all pass). 188 host tests.
- Part 3 round C is committed (a9d50ea, docs 04c92cf): `make audit` (H7), `make c0`, `make c7-*`. 189 host tests.
- Tester and Fable code review at 6c62596: approve with nits. C0 (tree e15c3948…) **passed on the bench 2026-12-12** (Orchestrator).
- The review fix round is committed (S1, S2, S3, N2–N5; N1 goes to A1). 199 host tests. Draft PR: CPU#10.
- Bench tools for TESTPLAN C8 and C10 are added (`tools/pcheck/timerlat.c`, `wakeload.c`; in `make pcheck`; user space only,
  the kext trees above are unchanged). Built and smoke-run on the dev install. Note: even without B1, default-QoS
  timers there run about 40% of the interval late (about 400 µs at 1 ms); compare builds with the same tool, don't
  read the absolute figures against the 400 µs margin.
  `timerlat --rt` (real-time thread policy) removes that leeway: dev-install p50 about 2 µs at 1 and 2 ms, but 24 and 192 µs at 5 and 10 ms (200 samples).
- Fable re-check nits (ADR-0002 §12 item 34): N-c `audit.sh` rejects MMX, x87, `%k`, `ldmxcsr`/`xsave*`, `popf*`/`iret*`
  too, with `tools/kext/audit-selftest.sh` (by hand; 19 cases pass on the Dell with llvm-nm/llvm-otool; all five Dell
  builds still pass); N-d two `test_cst.cpp` tests (201 tests, 14566 checks); N-e the C0 wording. No `src/` or
  `build/` change, so the tree hashes above hold.
- **A1 follow-up** (needs `src/`, after the bench): N-a the setters' ordering comment (program order of
  `publishBlocks` before `registerDispatch` plus TSO; `gPublished` pairs only with the ioreg reader); N-b a HALT C1
  inserted by `ensureHaltC1` leaves no trace in `CStatesGate` (add the `DropReport` counts to the report, so
  `ParsedStates` can't read parsed + 1); N1 (the `machdep.ryzentosh` parents move to the main kext). Rev-5 review follow-ups: S-a (the `_CST of nub` log line prints mwait before the rule, and `c1MwaitToHalt` is not exposed), N-a (the rule is keyed on index 0 only), N-b (HLT-state time includes handler time); bench checks deferred: C3, C6, C9.
- Bridge 0008 is pending (SMU reads are now its Part C). A1 code waits for B1.
- **Bench C2 FAILED** on the registering build (C3 31% of idle time vs Linux 98.9%; 33.6 W vs 28.3 W). Cause: the
  §5.5 step 5 predictor locked SMT second threads out of C3 for minutes (ADR-0002 §12 item 35). **Revision 4 fix
  round:**
  - Tests first (d31a509): five closed-loop H2 scenarios; 4 of them failed on the old predictor (9 checks).
  - Fix (0f532c9): a 2-bit miss counter per state, judged on every wake for states 1..candidate; per-CPU ioreg
    `BudgetCapped`, `LimitCapped`, `PredictorStepDowns`, `BMDemotions`; `CStatesGate` `WorkerStartNs`,
    `RegisteredAtNs`. `PmCpuCounters` 168 → 224 bytes (stride 384, bench arena 9728).
  - `make test`: 205 tests, 0 failed (g++ and clang++). A freestanding `-mkernel` build of `PmIdle.cpp` on the Dell:
    MachineIdle calls only `_cpu_number` and `_mach_absolute_time`, 3 `sti; hlt; cli`, no vector operand.
    `audit-selftest.sh` passes.
  - Docs: ADR-0002 §5.5 step 5, §5.7, §8 H2/H4, §11 revision 4, §12 item 35; TESTPLAN H2, H4, C1, C2.
  - Test-only `c1halt` (f77cd24; `make c1halt`, suffix `-c1halt`, `RCPU_PM_C1_HALT` read only in `PmAdapter.cpp`):
    registers like the default build but enters state 0 by HLT instead of MWAIT hint 0, for the HLT-vs-MWAIT C1
    question (matched `hlt` baseline 27.9–28.2 W; B1 33.6 W with a 35.8–36.1 W plateau). ADR §12 item 35, TESTPLAN C2a.
  - **Mac pass** (2026-12-12 ~06:00Z, dev install, `git archive` of f77cd24 in `/tmp/rcpu-r4`, removed afterwards):
    `make kext symbols kclink analyze shapes-check audit` pass with no source change (imports 313/290/338, all
    resolved; kclink full and each PlugIn alone). `make c0`, the three `make c7-*` and `make c1halt`, each followed by
    `make VARIANT=<name> audit kclink`, pass. `_pmKextRegister` sites: C0 1 (no `hookRegisterDispatch`), the other
    five 2. In all six `MachineIdle` is 1872 bytes (was 1024), 513 instructions, 3 `sti; hlt; cli`, calls only
    `_cpu_number` and `_mach_absolute_time`, no vector operand. `audit-selftest.sh` passes under Apple's `otool`.
  - Tree sha256 (recipe below) and PM binary sha256, all six copied to the Dell's `build/` and re-hashed there
    (match). These supersede every e5048c9 and a9d50ea hash below. **Superseded** by the revision-5 builds (2a9c091,
    below); the Dell's `build/` no longer holds them, and `build/c1halt/` is removed.
    - Registering (`build/RyzentoshCPU.kext`): b3a52730570598c165d9620561701fd36a4306888dee7cb1d4295e123814a61c; PM
      73aa8a894865ee6934ba0be5cacdad628f4c7071a1edc9579e130898d0177075.
    - c0 (`build/c0/`): 013fc75a1b3dd568aeab01e596a99de56509c73ca246418d0187676862824815; PM
      1b8d3d8955de3ad99b006e00f1054305191502d88d34a840002d04972984951f.
    - c7-pmkextregister: e1bf924d1be37fef21ea082a9ad716fd9a2146b5644c8f3b1e99c7940211e8ad; PM
      7234deaf7406125e185de919367875591ca7629a87d9f404d8aa254b93a4cc9e.
    - c7-pmcpucontrol: 5a85b856e354352f959459d792765f88795ce3d446b34a71f71f51204d7a5e37; PM
      d7819dd01ec41ad619936f40d189fe6732ac7671dcb1667efa7b086cd9e4cb76.
    - c7-setpop: 82472548980ce8d882a86e691f8a88aa68176d9f044ba7ad09c0d494daa7a69b; PM
      a53216ab15db7ca0455f178b592d67e9c30e8ba8ac84b46b847a6bffe0af4a15.
    - c1halt (`build/c1halt/`): 6685114c10476c383f9ff0b808306d872c6b6cf69fb32675cfe02dc984596a30; PM
      e2dcece22425315d238fbea416489ba42fbf6fdbce49de5fb84d7a51b75d5abe.
  - Next: review, then the C2 re-run (registering build) and C2a (`c1halt`) against the C7 `hlt` reference.
    Done in bench report 2 (PR #10): MWAIT C1 33.1 W, `c1halt` 28.4 W, `hlt` 28.2 W; C3 77% in both.
- **Revision 5** (the owner's decision of 2026-12-12: ship B1 with state 0 entered by HLT; ADR-0002 §11, §12 item 36):
  - Commits: e4b7ead (review S2: `chooseIdleState` in `IdleSelect.h`, shared by `PmIdle.cpp` and the H2 tests; S1's
    scenario as a test), 07dc43b (tests first: 5 tests, 12 checks failed), 2a9c091 (the fix: `ensureHaltC1` makes a
    type-1 MWAIT state 0 enter by HLT with its parsed latency; N1 step-downs counted once; `c1halt` and
    `RCPU_PM_C1_HALT` removed; N5 `<kern/clock.h>` removed). Deeper MWAIT states stay, so `MachineIdle` keeps its
    MWAIT path. 212 tests pass (g++ and clang++).
  - Docs: ADR-0002 §5.3 step 8, §5.5, §5.9 item 3 (reverted to "C1 stays `hlt`"), §8 C2 restated (≤ 28.2 W + 0.5 W
    and C3 ≥ 50%), §11 revision 5, §12 items 13, 28, 30, 35, 36; TESTPLAN C1 and C7 pass, C2 restated, C2a history,
    C4 one cycle by the owner, C5 and C10 audio cancelled, C3 and C9 deferred to A1, C8 and C10 wakeload no
    difference against `hlt`.
  - **Mac pass** (2026-12-12 ~07:30Z, `git archive` of 2a9c091 in `/tmp/rcpu-r5`, removed afterwards): `make kext
    symbols kclink analyze shapes-check audit` pass (imports 313/290/338, all resolved; kclink full and each PlugIn
    alone). `make c0` and the three `make c7-*`, each followed by `make VARIANT=<name> audit kclink`, pass.
    `_pmKextRegister` sites: C0 1, the others 2. In all five `MachineIdle` is 2304 bytes, 603 instructions, 3
    `sti; hlt; cli`, calls only `_cpu_number` and `_mach_absolute_time`. `audit-selftest.sh` passes (19 cases) under
    Apple's `otool`.
  - Tree sha256 and PM sha256, copied to the Dell's `build/` and re-hashed there (match). Not booted yet.
    - Registering (`build/RyzentoshCPU.kext`): 0e64d4435801a49af4e76a2a8c431ccfa0b46523426f87820a80e931993646cf; PM
      6e9fd3bf031c7a3067a54c209ac1a380c0fc169e72977c54166f8ec90ed3f770.
    - c0 (`build/c0/`): 11d8b2d6d757fd1d00b2f670a7237f585d75e504cd5370ebf26bee8c9c9c3f67; PM
      24b0462d5d1c3db62c235905bc6ce3858a408f268e6d5d90b32db5a1bcf0d9df.
    - c7-pmkextregister: 429ed41a83cd35afbd8be965cfa19c7227356b9df0a252eb486155206ff5590b; PM
      86b9f074f77f8009b9723ba691101910ebd592fce4111648029d45e35bf748a7.
    - c7-pmcpucontrol: 75e7ce4591c7d8b8161b010a8e35ca6dafbbf0b703dbb91401ef197939e7379e; PM
      8eda5e93e423d4ce783e4b366668ce4ff5305ef11a1061122ee62f63003ba1ea.
    - c7-setpop: 2fad166c505717a35707f5dd3acab0e8bc3ad5a99192e019c96de78113e8cd06; PM
      c0c667599bf87c763f57055e2f0b502bd0e339a580b571b54df00a5cd5eeca56.
  - Next: a short re-review, then one registering boot with one ≤ 5-min power read (C2 restated), one sleep/wake by
    the owner (C4), C6.
- **Bench, revision 5** (2026-12-12): C1 pass, C2 pass (mean 28.44 W, C3 69.0%), C7 pass, C8 measured with no difference against `hlt`, C10 wakeload no difference (audio cancelled). C3, C6 and C9 deferred to A1; C4 (one sleep/wake by the owner) pending; C5 cancelled.

## Merged
- **CPU#2** (205e641): v0.1 (TCXc/PCPT sensors + MCE block). rc1 live on the bench, 12h27 soak clean.
- **CPU#3** (0a5d175): [PHASE2-PLAN.md](PHASE2-PLAN.md), F-0002, F-0003. Orchestrator-accepted: **B first, A0 in
  parallel, X3D CCD steering dropped for parity.**
- **CPU#4** (2775e28): B0, F-0004 (idle 28.3 W / 48 °C; 24T vector load ~105–112 W at ~4.8 GHz, 78 °C).
- **CPU#5** (bfbbaa7): `make pcheck` in CI, the A0 RE notes, the handoff STATE.
- **CPU#6** (e751ac7, 2026-12-07 22:02Z): ADR-0004 revision 4 (Fable reviews 1, 2 and the confirmation; amdhv as the
  A1 base after a licence audit), ADR-0002 draft, A0b/A0c RE notes, the prior-art note, `tools/pcheck/cpuidump`.
- **CPU#7** (123e7da, 2026-12-08): the #15 field reports (ADR-0004 §2/§7/§12, F-0002) and **T15** (speed against
  Linux KVM on the same machine; CPU-bound within 10%).
- **CPU#8** (5854592, 2026-12-08 01:42Z): ADR-0004 revision 5.
  - §3.2.2 "Deviation from PHASE2-PLAN": decode plus bounds instead of the plan's "resolved symbol (Lilu)".
  - Fail closed (condition 6, T16) and the read-back through the `kern.hv_support` OID (`sysctlbyname` is KPI).
  - O15: xnu's mlock preflight on each pin, with pageable memory (A3) as the parity target. D is accepted for a late
    `start()`; T1 tallies those boots, and more than 1 in 10 goes back to the Orchestrator.
  - The TSA microcode gate (MSR 0x8B ≥ 0x0A60120A).
  - Fable re-check: approve with nits, "Ruling on §3.2.2: accepted".
  - Then the #17 audit's facts: the SMU triples and SMN through 0x60/0x64, and F-0004 answered (the X3D voltage
    cap). Its A2 and UTM wording was corrected by the delta re-check (CPU#9).
- **CPU#9** (689f28e, 2026-12-08 03:02Z): ADR-0002 revision 3 and the ADR-0004 delta fixes.
  - Rev 2 got Fable REQUEST CHANGES: B1, key the tables by `processor-number`, not `IOCPUNumber` (the bench confirmed
    the mismatch); B2, register the callbacks before the identity gate; should-fix 1–10. Rev 3 answered all of them,
    and the re-check (claude-fable-5-2/high, on 22e799e) approved with nits, applied in fe448de. ADR-0002 §11 maps
    each finding to its section.
  - The delta re-check of the #17 edits (REQUEST CHANGES, wording only) is applied: A2 stays owed and comes last in
    track A, UTM reads `kern.hv_support` through VZ, amdhv has more contributors than nofendian17.
  - Orchestrator on the merge: the PM PlugIn links kpi.private only for `_mh_execute_header` (accepted, since delivery
    is by OC injection); C0 covers callbacks-only plus the table build.

## In flight: CPU#10, B1 implementation (branch `feature/14-b1-cstates`, from fe448de; main merged at fd94dee; draft PR #10)
- **Part 1** (088a69d; implementer claude-opus-5-5/high, reviewed by the Lead): pure model code in `src/model`,
  written tests first.
  - `AcpiObject.h`: a non-owning view of an evaluated ACPI object. The kext adapter builds it from the OSObject tree.
  - `CStateTable.*`: `parseCst` (ADR-0002 §5.2 step 4) with a per-entry report; `applyCpuIdleCaps` (§5.3 steps 7–8);
    `hasDeepState` (gate 9).
  - `Fadt.*`: `readFadt` over the whole table (§5.2 step 5). Refuses when the table is unreadable or CST_CNT ≠ 0;
    returns the type-3 drop with its reason.
  - `IdleSelect.h`: MachineIdle's hot path, header-only and always inlined: the latency limit, the budget from
    `rtcPop`, the choice and the predictor (§5.5).
  - Tests: `test_cst.cpp` (20), `test_fadt.cpp` (14), `test_idle.cpp` (15); 86 tests and 10627 checks with g++ and
    clang++ under ASan/UBSan. The freestanding `-mkernel -fapple-kext` compile has no undefined symbols at -O2 and
    -Os (the kext builds at -O2) and no static initializers. `--analyze` is clean.
  - PROVENANCE: a "studied, not copied" row for Linux processor_idle.c, cstate.c and teo.c.
  - Choices beyond the ADR's text, for the implementation note in part 2:
    - a HALT entry's address is stored as 0, so two HALT C1s are duplicates;
    - after the MWAIT→HALT fallback, a HALT state equal to an earlier one is dropped;
    - an MWAIT hint beyond 32 bits is unusable (it doesn't fit EAX);
    - a present PM1b block that isn't SystemIO, or is above 0xFFFF, also drops type 3;
    - the predictor's step-down skips states above `maxType`;
    - `readFadt` only reports the type-3 drop; the per-CPU pipeline (part 2) applies it before gate 9.
- **Part 2** (f7ed2f9; implementer claude-opus-5-5/high, reviewed by the Lead):
  - `Sha256.*`: FIPS 180-4, streaming, kernel-safe, with the NIST examples.
  - `KernelShape.*`: masked whole-function shape pins, the RIP-target decode, and ADR-0004 condition 3's slide and
    bounds checks. It is the one helper B1 and A1 share.
  - `tools/kshape/gen_pins.py` → `KernelPins25G241.h`: extents, masks, SHA-256 digests, DWARF layout numbers and the
    LC_UUID (1291D44A-C0CD-3AC7-A9E4-CA2749B33959); no Apple code bytes. `make pins` / `make shapes-check` (local).
    The Lead recomputed all five digests from the kernel file with an independent parser; the `_pmDispatch` and
    `_pmInitDone` decodes resolve.
  - `PmLayout.h`: our own `pmDispatch_t`/`pmCallBacks_t` declarations, static_asserted against the DWARF and the
    pinned instructions; `makeDispatchTable` sets the five B1 fields only.
  - `CpuJoin.*`: the CPU-set gate and the `_CST` source per CPU.
  - `HotPath.h`: the one definition of `RCPU_HOT_INLINE`.
  - 123 tests and 11261 checks, g++ and clang++; the freestanding build has no undefined symbols outside our own
    code and no static initializers; `--analyze` is clean; `shapes-check` passes.
  - ADR-0002 §12 records the implementation notes: hashed shapes; `initComplete`'s two decoded targets are checked
    too; `getsegbynamefromheader` (kpi.private) for condition 3; part 1's parser choices; the H4 typo (C00C); no
    stack arrays on the idle path (the stack protector would add `___stack_chk_fail`).
- **Part 3, round A** (done 2026-12-12; implementer claude-opus-5-5): model code and host tests only, no kext code.
  - Docs (e9b65d8): the B1 RE note in `re/B1-pm-interfaces.md` (host paths scrubbed; addendum: the bench's
    `kern.uuid` is the full pinned UUID, read 2026-12-12); F-0003 updated; ADR-0002 §12 items 7–9 (setters live
    before `initComplete` and concurrent, 32-bit values; extent-end convention; C0 compares the full `kern.uuid`).
  - Model (b94a499): `PmGate.*`, the start claim and the gate runner over `PmPlatform` (one function pointer per
    external call), §5.2 steps 1–6 and §5.3 steps 1–12 in order, one reason per refusal from a closed enum with
    stable strings; the C0 dry run as `runPmGate<PmGateMode::DryRun>` (through step 10, every check reported, no
    full `pmKextRegister` instantiated, `kern.uuid` reported only); step 10's shared tables and per-CPU blocks in a
    caller-provided wired buffer (8192 bytes on the bench). `PmLatency.h`: the setters and getters (one relaxed atomic
    store or load). ADR-0002 §12 items 10–14 record the choices.
  - H3's mirrors, static_asserts and `makeDispatchTable` were already in part 2 (`PmLayout.h`); round A adds the
    latency half and an explicit every-other-slot-NULL test.
  - 181 tests and 12875 checks, g++ and clang++ under ASan/UBSan.
  - Open to the Lead: is the C0-only, reported-not-refused `kern.uuid` check right (§12 item 9)?
- **Part 3, round B** (done 2026-12-12; implementer claude-opus-5-5): the PlugIn's kernel code.
  - Model (f84585f, tests first): `PmPlatform.readPort16`, the PM1 registers read once and read-only after the FADT
    and logged (BM_RLD), `pmGateCheckString`, the reason `worker-memory`. 7 new tests, 188 in all.
  - `src/pm/`: `RyzentoshCPUPM` (bundle `com.ryzentosh.cpu.pm`, IOResources personality, kpi.private/bsd and
    IOACPIFamily per §5.1, no Lilu/VirtualSMC); `start()` = claim, phase, retain, `kernel_thread_start`,
    `thread_deallocate`; the worker runs `runPmGate` and ends with `thread_terminate(current_thread())`; the kmod
    refuses unload. `PmAdapter.cpp`: every `PmPlatform` hook over IOKit, IOACPIFamily and the kernel KPIs, the
    `CStatesGate` report, `CStates` (computed in `serializeProperties`), and the `machdep.ryzentosh.cpu.cstate` sysctls
    (after registration only). `PmIdle.cpp`: `MachineIdle` (HLT `sti; hlt; cli`, FFH MONITOR + `MWAIT(hint, ECX=1)`,
    SystemIO `inb`, BM_STS `inw` + write-1-to-clear and a re-choice for type 3), the counters, the four setters and
    getters, the constant dispatch table.
  - C0 hook-up for round C: `PM_DEFS=-DRCPU_PM_DRYRUN=1` (Makefile) is read only in `PmAdapter.cpp`; the dry-run
    binary has one `pmKextRegister` call, with a NULL table (bench-checked).
  - Bench build (2026-12-12, clone in `/tmp/rcpu-b1` on the dev install, removed afterwards): `make kext symbols
    kclink analyze shapes-check` pass; the PlugIn's 338 imports resolve against the declared libraries and in the
    KC link (also alone); the linked `MachineIdle` calls only `_cpu_number` and `_mach_absolute_time`, the setters
    nothing. The adapter (not the hot path) imports `___bzero`, `___stack_chk_*`, `_snprintf` and `_strnlen`, all
    from Libkern. ADR-0002 §12 items 15–27 record the choices.
  - Open for C0: v0.1's "os_log lines don't show in `log show --last boot`" may hide the PlugIn's log too;
    `CStatesGate` in ioreg carries the same report.
- **Part 3, round C** (done 2026-12-12; implementer claude-opus-5-5): the build audit and the test builds.
  - Model (tests first): `pinWithFlippedDigest` (`KernelShape.h`) and a gate test over C7's three flipped pins. 189
    tests in all.
  - `make audit` (H7, `tools/kext/audit.sh`): `MachineIdle` calls only `_cpu_number` and `_mach_absolute_time`; the
    setters and getters call nothing; no indirect or out-of-function branch; no lock, allocator, stack-protector or
    mem* reference. It checks both the disassembly and the external relocations. `--c0` adds exactly one
    `_pmKextRegister` call site (call or jmp), no `hookRegisterDispatch`, and `hookRegisterCallbacksOnly` present.
    Seen failing on purpose (narrowed allow-list, crafted object, `--c0` on the registering build).
  - `make c0` and `make c7-pmkextregister|c7-pmcpucontrol|c7-setpop` build into `build/<name>/` and audit;
    `make VARIANT=<name> audit kclink` checks one. C7's `RCPU_PM_C7_PIN` is read only in `PmAdapter.cpp` and flips one
    digest in a constant copy of the pins. The PM PlugIn's `CFBundleShortVersionString` carries `-<name>`;
    `CFBundleVersion` stays 0.1.0 (xnu's kext version grammar has no `-`; recalled, not tested), so `kextstat` doesn't
    show the mark.
  - Bench (2026-12-12, `/tmp/rcpu-c` on the dev install, removed): `make kext symbols kclink analyze shapes-check
    audit` pass; each test build passes `audit` (C0 mode for c0) and `kclink` (338/338 PM imports, full and alone).
    Registering build: 2 `_pmKextRegister` sites; C0: 1.
  - The C0 build is on the Dell at `build/c0/RyzentoshCPU.kext` (gitignored), built from a9d50ea's sources. sha256:
    PM binary a8182fc84244bf5a0a4621ae0e1499751aa5402278f1118bab175e6522d75cdf, PM Info.plist
    d8c80c7e15dfef230bb5b827027dc8399b4850a9220c8fd1793f84ca9986a7a0; tree (sha256 of the sorted per-file list of
    the three binaries and three Info.plists) e15c3948f3efc9e4e1c215c6719767146ad59c0b167fd950d343f2a8a72ae6bf.
  - Docs: TESTPLAN B1 rows (H1–H7, B1, C0–C10); ADR-0002 §12 items 28–30 (the audit, the test builds, the C2 target
    from 0008: a saving of at least 2.1 W against C1 only); §10 O3 answered, O4 raw; FINDINGS F-0005.
- **Next:** the tester, the Fable code review, then C0 staging (the Orchestrator boots it).
- **Review** (2026-12-12, at 6c62596). Tester (sonnet): `make test` 189/13213 with g++ and clang++; the Mac builds,
  audits and kclinks all pass; all five tree hashes reproduce. Fable (claude-fable-5-2/xhigh): **approve with nits**,
  nothing blocking C0 or C1. C0 is staged with e15c3948 (S4: the staging tester audits the staged copy with `--c0`
  and compares its sha256 with this file).
- **Review fix round** (2026-12-12; implementer claude-opus-5-5). ADR-0002 §12 items 31–33.
  - S1: after the drops, state 0 is a C1. `ensureHaltC1` (`CStateTable.*`) inserts a HALT C1 (latency 0, power 0)
    at index 0 of a non-empty table that lacks one. A later HALT C1 goes as its duplicate; otherwise a full table
    drops its deepest state; an empty table stays empty (kernel `hlt`). So the BM_STS re-choice never picks type 3.
    The hot path is unchanged.
  - S2: `PmPlatform.publishBlocks`. `runPmGate` calls it once, right after step 10 builds the blocks, before
    step 11 and `registerDispatch`, and at the same point in the dry run. The adapter sets `gPmBlocks` only there.
    Pinned by `pmgate_hook_order`; the bench test checks that `registerDispatch` sees the blocks published.
  - S3: the PM PlugIn is in ARCHITECTURE.md and INTERFACES.md (bundle, thread, gate, hot path, properties, sysctls,
    log, VARIANT builds); this header is current.
  - N2: thread-start and worker-memory fault lines carry `kPmNoCheck`, printed without "(check …)". N3: zero CPU
    nubs is `cpu-set-count` before the FADT read; `CStatesGate` omits FADT/PM1 then. N4: `make audit` rejects
    `%xmm`/`%ymm`/`%zmm` operands and an `sti` not immediately followed by `hlt; cli`, with MachineIdle's
    `sti; hlt; cli` as a positive control; each new rule was seen failing on crafted Mach-O objects (Dell,
    `llvm-nm`/`llvm-otool`). N5: the sensor kext links only `KEXT_MODEL`; the static-initializer check covers the
    model objects of all three binaries.
  - `make test`: 199 tests, 14527 checks, with g++ and clang++ (10 new: 6 H1, 1 H2, 3 H5).
  - Mac pass (2026-12-12, dev install, `git archive` of e5048c9 in `/tmp/rcpu-fix`, removed afterwards): `make kext
    symbols kclink analyze shapes-check audit` pass (imports 313/290/338, all resolved in the KC link, full and each
    PlugIn alone); `make c0` + `make VARIANT=c0 audit kclink` pass (1 `_pmKextRegister` site, no
    `hookRegisterDispatch`); the three `c7-*` pass `audit` and `kclink` (2 sites each). In every build `MachineIdle`
    is 1024 bytes with 3 `sti; hlt; cli` and no vector operand. With Apple's `otool`, the N4 crafted objects fail as
    on the Dell (exit 1 each), the clean one passes.
  - **Superseded** by the revision-4 Mac pass above (f77cd24); the Dell's `build/` now holds those builds.
  - Tree sha256 (sorted per-file `shasum -a 256` list of the three binaries and three Info.plists, from inside the
    kext; this recipe reproduces e15c3948 on the Dell copy). The PM binary's sha256 follows each.
    - C0 from a9d50ea (Dell `build/c0/`): e15c3948f3efc9e4e1c215c6719767146ad59c0b167fd950d343f2a8a72ae6bf, **C0
      passed on the bench 2026-12-12** (Orchestrator). Unchanged on the Dell.
    - Registering, e5048c9 (Dell `build/RyzentoshCPU.kext`, the C1 candidate):
      8eb2dbc28c8b241461e3e75e3b87af01992c9f68eeda09d83cb53b90c1181428; PM
      49516e5a3136577daf3a6bdd3251d6226fadee2d6e738d1acc93dfe2784479d6.
    - C0, e5048c9 (built and audited on the Mac, not copied; the bench's C0 stays e15c3948):
      1e6a80bfcc335e71b186722f2282abf04dcc329620ea34a490a6d01fb60e9a5a; PM
      049aab3faf8491e3e8cea283e4d42d0dceeb990a886c79d13d0e7fd5b01018ba.
    - c7-pmkextregister (Dell `build/c7-pmkextregister/`): 752ebe771e026e5469481f3999cc492ae47073c7ec669e9662b41a033394aa5b;
      PM 08688094f388ea0bb132c528b641c7e8a2c6ea9c0c418fbd7a381cce4a3073c2.
    - c7-pmcpucontrol (Dell `build/c7-pmcpucontrol/`): f6130ca1951111c502827119e1e21be54f1a459dded3ecebad28c6afeed76f18;
      PM 7cf08c5871a8a9f8e92ae0fc25350fca554f72d155a2755bb5b922e1c50fb2db.
    - c7-setpop (Dell `build/c7-setpop/`): 3e2775792550f98173ab2d4706f4fa0adb31d2f890ec70d9fc0963a668d966af; PM
      e2adc4ee009e68fbfbe73a5ebec066cfc4ef2aca73dfcf73ed5422078566dd0b.
    - The Dell copies were re-hashed after the copy and match.

## Orchestrator decisions this session (2026-12-08)
- **ADR-0002 `_CST`: option (a), generic.** Lookup order:
  1. `_CST` on the AppleACPICPU provider;
  2. else the ACPI0007 device whose `_UID` equals the provider's `processor-id`;
  3. else HLT for that CPU.
  - No usable `_CST` anywhere: register nothing, one fault line. No SSDT change.
- **ACPI#3 (PblkAddress) doesn't block B1.** B1 never reads P_BLK. The Orchestrator stages ACPI#3 in its own
  candidate boot, never together with B1.
- amdhv upstream: no issue needed. The MIT LICENSE covers every file: SPDX + the Illia Haidai notice + one PROVENANCE
  row per file. **The ruling covers every contributor** (Orchestrator's STATE, later 12-08). I fetched the full
  history into the scratchpad (219 commits at 627b9f1; the shared clone under `repositories/` stays shallow), and
  PROVENANCE lists the GitHub contributors and the git author names.
- **ADR-0002: `pmDispatch` by decoding `pmCPUControl`, no Lilu**, as a deviation from PHASE2-PLAN that fails closed
  (ADR-0002 O8, §5.9).
- **ADR-0004 O18: A2 lands in phase 2, last in track A.** A1 may ship first, with the A2 matrix rows partial.
- One Fable re-check for both fix sets (ADR-0002 rev 3 and the ADR-0004 delta fixes).
- 01:43Z: an Orchestrator message sent after CPU#8's merge repeated its first O15(a) wording ("xnu's own wire limits
  apply", from 2026-12-07). Its revised ruling (mlock preflight on each pin) is in its own STATE and in the merged
  ADR, so the revised ruling stands. I flagged this back to it.
- SMU reads: control plane bridge 0008 Part C (results in `outbox/0008-cpu-pm-svm/`).
- B1 candidate: tell the Orchestrator when ready; it stages under efi-lock and schedules the boot.

## Bench facts read this session (read-only, 2026-12-08)
- IOACPIPlane: `\_SB.PLTF` (ACPI0010) has 24 registered IOACPIPlatformDevice children C000–C017 (ACPI0007,
  `_UID` "0"–"23").
  - PR00–PR17 have `processor-id` 0,2,4,…,22,1,3,…,23, and unit addresses equal to the APIC IDs (0–B, 10–1B).
  - AppleACPICPU has `IOCPUNumber` 0–23. So PR01 maps to C002, not C001.
  - ~01:55Z: each PRxx provider carries `processor-number`, `processor-id`, `processor-lapic` and
    `processor-index` (number/id/lapic, then index):
    - PR00 0/0/0, index 0; PR01 2/2/2, index 1; PR0C 1/1/1, index 12;
    - PR06 12/12/16, index 6; PR0B 22/22/26, index 11; PR12 13/13/17, index 18; PR17 23/23/27, index 23.
  - So `processor-number` is xnu's APIC-sorted CPU number, and on this board it equals the MADT UID. The LAPIC differs
    on CCD1 (0x10–0x1B).
  - `IOCPUNumber` follows the start order instead (PR01's AppleACPICPU is 1, but it is xnu CPU 2). This confirms
    ADR-0002 review finding B1.
- `hw.memsize` 48 GiB; `vm.global_user_wire_limit` = `vm.user_wire_limit` = 40 716 289 966;
  `vm.global_no_user_wire_amount` 10 823 317 586; `ulimit -l` unlimited.
- `machdep.cpu.signature` 0xA60F12 (19h/61h stepping 2); `machdep.cpu.microcode_version` 186 (AMD_Vanilla constant).

## Next steps
1. Done: C0 passed on the bench 2026-12-12 with the e15c3948 build (Orchestrator).
2. Done: the first C2 run (it failed, ADR-0002 §12 item 35), the revision-4 fix, bench report 2, and revision 5
   (state 0 by HLT, the owner's decision; five builds of 2a9c091). Next: re-review, one registering boot with a
   ≤ 5-min C2 read, the owner's sleep/wake (C4), C6.
3. A1 code only after B1 has passed its candidate boot (one EFI change at a time).
4. Later: B2 (CPPC/EPP), B3 (topology), SMU single owner shared with RyzentoshGPU (iGPU stays in the GPU kext).

## Open questions
- Is SVM enabled in the BIOS (VM_CR.SVMDIS)? (bridge 0008)
- Is `pmDispatch` NULL at run time? Expected yes (`xcpm_mode` 0). B1 reads it by decoding `pmCPUControl` and refuses
  otherwise; C0 logs it.
- The bench FADT's PM1a status port (0x800 expected; ADR-0002 O9, C0).
- The bench's microcode patch level (decides mitigation A; bridge 0008 records it, the backend reads MSR 0x8B).
- ADR-0004 open items O4, O8, O9, O10, O11, O12, O13, O14, O16, O17.
- From v0.1: the kext's `os_log` lines don't show in `log show --last boot` (C0 and C7 read ioreg's `CStatesGate`
  as the authority).
- O4: the C001_0294/0296 decode needs the family 19h model 61h PPR (F-0005).
- Makefile: `CXX ?= clang++` never applies under GNU make (its built-in `CXX` is g++), so on Linux `make analyze`
  needs `CXX=clang++`. Harmless on macOS, where `make analyze` runs.

## Key facts (details in the RE notes and ADRs)
- **Virtualization.framework refuses every configuration while `kern.hv_support` is 0**, so publishing it is required
  for VZ, Docker (VZ) and UTM: its new-VM wizard asks `VZVirtualMachine.isSupported`, even for QEMU VMs. QEMU
  itself doesn't read it.
- No named client needs A2 (the in-kernel APIC, VMCS shadowing). It is still owed under the parity rule, lands in
  phase 2 and comes last in track A (Orchestrator, ADR-0004 O18). A1 may ship first with the A2 rows partial.
- F-0004: the ~112 W all-core ceiling is the stock X3D voltage cap (V-Cache CCD at ~1.0 V), not a missing PPT.
- AppleHV lives in the System KC; `AppleHVClient` doesn't exist; the traps are the whole interface.
- **EPT pmaps are unusable on AMD** (INVEPT from `pmap_flush_tlbs`, even on `pmap_destroy` → #UD). The SVM backend keeps
  its own NPT and pins guest memory (wired, within xnu's global wire limit; A3 tracks pageable memory).
- Callback contexts: suspend/resume run on the boot CPU with the other CPUs off; dispatch/preempt on every context
  switch; task_destroy also on exec; memory_pressure is never called.
- `hv_support_available`, `hv_disable`, `pmDispatch`, `pmInitDone` are `(__DATA,__common)` externals in the kernel
  symtab (not exported). Bench `kern.uuid` = KDK kernel UUID 1291D44A-…
- xnu `pmCPU.c`: every `pmDispatch` field is NULL-checked; `MachineIdle` runs only once `pmInitDone`; entered with
  interrupts off; default path `sti; hlt; cli`.
- Bench CPUID (cpuidump, 2026-12-07): ARAT 1; MWAIT C1 only (deep states are `_CST` SystemIO); TSC-deadline 0;
  Fn8000_000A NASID 32768 with every SVM feature A1 needs; Fn8000_0021 VERW_CLEAR 0 (expected on Zen 4, C9),
  AutomaticIBRS 1, SRSO_NO 0.

## Bench access notes
- `ssh -o HostKeyAlias=10.0.0.64 -i ~/.ssh/ryzentosh_mac ryzentosh@100.116.172.65` (Tailscale). The Dell's
  `ryzentosh-mac` alias reaches **whichever macOS install is booted**. Check before acting:
  `diskutil info / | grep 'Volume Name'` ("Ryzentosh" is the dev install, "Macintosh HD" the daily one). Rounds B
  and C ran on the dev install.
- Build there in a throwaway clone under `/tmp` (rsync of the worktree without `build/` and `.git`), with
  `KDK=$HOME/Developer/KDKs/KDK_26.7.1_25G241.kdk` (not `/Library`). `shapes-check` needs the CLT's llvm tools:
  `PATH=$HOME/Developer/CommandLineTools/usr/bin:$PATH`. Remove the clone afterwards. `/usr/bin/log` (`log` is a zsh function there); zsh does not word-split `$VAR`. The bench clock
  shows local time; use `date -u`.
- Read-only plus running our tools as the user is approved; load runs ≤ 2 min; no sudo, kextload, reboots or writes
  outside /tmp without asking the Orchestrator; clean /tmp afterwards. Apple binaries stay in the Dell's gitignored
  `temp/`, findings quote symbols/offsets only, redact identity from ioreg/sysctl output.
- Sessions 2026-12-08: IOACPIPlane/AppleACPICPU, wire-limit sysctls, machdep.cpu reads; ~01:55Z the PRxx provider
  properties via `ioreg` (all read-only, no /tmp use).
- Sessions 2026-12-07 (this thread): ~19:30Z sysctl/ioreg reads (kern.uuid, ACPI plane); ~19:35–19:47Z A0c RE
  (shared cache, codesign, SDK headers; /tmp/a0c removed). Earlier thread: ~19:00Z, 19:07–19:17Z, ~19:40Z.

Models used this phase: claude-opus-5-5/max (Lead, design and ADR revisions), claude-opus-5-5/high
(reverse-engineer ×2: A0b, A0c; implementer for B1 parts 1–2), claude-haiku-5-5/medium (web-researcher),
claude-fable-5-2/high (reviewer). Earlier: opus/high Lead, sonnet/medium survey, opus A0.

## v0.1 record
### rc1
- **Tag:** `v0.1.0-rc1`, annotated (object 4d91701), on commit `9ccab28ce844c622b805c9ceab7a18db3aa7798f`. The tag
  message carries the notes and hashes.
- **Zip:** `RyzentoshCPU-0.1.0.zip`, sha256 `b050e5a3b66758752ee227a7888c0a60d93668bf4071abdbb154ab8cf32264a5`. It is
  reproducible: `make package` at the tag on the bench (CLT + KDK 25G241); the mtimes come from the tag commit's time.
- **Per-file sha256:**
  - `RyzentoshCPU` binary: de2d74b1…
  - its Info.plist: 316f06f6…
  - `RyzentoshCPUMCEBlock` binary: 613ba831…
  - its Info.plist: d9d5a85a…
  - Full hashes are in the tag message.
- **EFI:** the EFI Lead has applied the spec on its WIP branch `feat/cpu-v0.1` (ownback/Ryzentosh-EFI):
  - Two Kernel/Add entries in SMCProcessorAMD's slot: `RyzentoshCPU.kext` after Lilu and VirtualSMC, then
    `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUMCEBlock.kext`.
  - Both 25.0.0–25.99.99, x86_64.
  - SMCProcessorAMD and AppleMCEReporterDisabler are removed.

### Done (v0.1)
- **Design:** [ADR-0001](decisions/ADR-0001-v0.1-sensors-and-mce.md).
  - Keys: TCXc (sp78, 0x81, MacPro7,1) from Tctl; PCPT (spa5, 0x81, iMacPro1,1; Q4 accepted) from RAPL.
  - AMD family 19h only. No polling.
  - The plugin record has a single owner (compare-and-swap claim).
  - A sleep is detected from the clocks in the power meter.
  - MCE block: its own PlugIn, kernel KPIs only.
- **Reviews (Fable, claude-fable-5-2):**
  - Review 1: REQUEST CHANGES, fixed in 565dc4a.
  - Re-check 1: REQUEST CHANGES (blocker: declined instances freed the live plugin), fixed in 0edb3be.
  - Re-check 2: APPROVE WITH NITS, nits fixed in 4dd173a.
- **Tests:**
  - Host: 37 tests, 171 checks, clang and gcc, ASan/UBSan.
  - macOS CI green.
  - Bench: test, kext, symbols (313/313 and 290/290), analyze, kclink (full chain, then the PlugIn alone), package.
- **Licences:** SMCProcessorAMD is BSD-3, studied for its key list only. AppleMCEReporterDisabler has no licence; it
  was studied only, nothing copied. The zip ships the vendored headers' BSD-3 texts.
- **Orchestrator answers (2026-12-07):**
  - Q1: losing TC0P is accepted (it's in the rc1 notes); PLATFORM backs it later.
  - Q2: per-CCD values stay unpublished.
  - Q3: no reproduction boot.
  - Q4: PCPT is accepted, and re-checked if the SMBIOS model changes after RB-0003c.
  - P2b is post-0.1.

