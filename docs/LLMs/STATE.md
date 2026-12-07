# STATE: Ryzentosh-CPU

Updated: 2026-12-07 ~01:10Z by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `feat/v0.1-sensors-mce`.

## Phase
v0.1 (release 0.1.0-alpha, control plane `docs/LLMs/RELEASE-0.1.md` step 5): implementation done and bench-built;
in review.

## Done
- **Design:** [ADR-0001](decisions/ADR-0001-v0.1-sensors-and-mce.md) (proposed). Keys **TCXc** (sp78, MacPro7,1) and
  **PCPT** (sp96, iMac19,1); no frequency key (no real Mac has one); per-CCD values detected, not published.
  MCE: personality on IOPlatformExpertDevice in category `AppleIntelMCEInterruptController` (Apple's 25G241 plist read
  on the bench).
- **Licences:** SMCProcessorAMD BSD-3-Clause (studied for its key list only); AppleMCEReporterDisabler has no licence
  (study-only, nothing copied). Rows for the control plane's upstreams.yaml were sent to the Orchestrator.
- **Code:** pure model + host tests (27 tests / 116 checks, clang and gcc, ASan/UBSan); kext (`RyzentoshCPU`,
  `RyzentoshCPUMCEBlock`). Bench (dev install, CLT + KDK 25G241): `make kext symbols analyze kclink package` all pass:
  310/310 imports resolve; OpenCore's KextInject links Lilu → VirtualSMC → RyzentoshCPU into a boot-KC copy.
- **Bench facts (read-only, 2026-12-07):** root still `board-ix` (no `board-id`); AppleIntelMCEReporter not loaded;
  GNBD@0 = 1022:14d8 host bridge, no driver attached; SMCProcessorAMD 1.0.1 loaded.

## In flight
- PR on `feat/v0.1-sensors-mce` (link in the Orchestrator report), Fable review next.
- Bench scratch clone `~/tmp-ryzentosh-cpu` on the dev install (delete after the rc1 build).

## Next step
Fable review → fixes → tag `v0.1.0-rc1` (zip + sha256) → hand to the EFI Lead for the bench candidate (RyzentoshCPU in,
SMCProcessorAMD + AppleMCEReporterDisabler out) → P1–P7 (ADR-0001 §8).

## Open questions (sent to the Orchestrator)
1. btop-style apps that read only TC0P lose the CPU temperature (no proximity sensor in the CPU). Accept for 0.1;
   PLATFORM could back TC0P with the Super I/O CPU sensor later.
2. Per-CCD temperatures stay unpublished until the topology work (no Apple key exists).
3. The AppleIntelMCEReporter panic on 25G241 isn't reproduced; the block is defensive.

## Blockers
None.
