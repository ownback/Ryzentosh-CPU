# STATE: Ryzentosh-CPU

Updated: 2026-12-07 ~01:50Z by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `feat/v0.1-sensors-mce`.

## Phase
v0.1 (release 0.1.0-alpha, control plane `docs/LLMs/RELEASE-0.1.md` step 5). The first Fable review asked for changes;
all of them are fixed and pushed (d4d989c). Next: a macOS rebuild on the bench, then a Fable re-check.

## Done
- **Design:** [ADR-0001](decisions/ADR-0001-v0.1-sensors-and-mce.md) (proposed, revised after the review). Keys:
  - **TCXc** (sp78, 0x81), as on MacPro7,1.
  - **PCPT** (spa5, 0x81), as on iMacPro1,1. A real MacPro7,1 has no PCPT; this is parity question Q4.
  - No frequency key. Per-CCD values are detected but not published.
  - MCE: its own PlugIn, `RyzentoshCPUMCEBlock.kext` (`com.ryzentosh.cpu.mceblock`), using kernel KPIs only. It sits
    on IOPlatformExpertDevice in category `AppleIntelMCEInterruptController`.
- **Licences:**
  - SMCProcessorAMD is BSD-3-Clause; I studied only its key list.
  - AppleMCEReporterDisabler has no licence; study-only, nothing copied.
  - The zip carries the vendored headers' BSD-3 texts.
- **Fable review 1** (REQUEST CHANGES), fixed in d4d989c:
  - B1: PCPT type and attributes.
  - S1: PCI nub over-release, and an unsubmitted plugin is now freed.
  - S2: MCE PlugIn split.
  - S3: family 19h only.
  - S4: submit only after the first window; PCPT is SmcNotReadable without a value; wake re-baseline through
    `registerPrioritySleepWakeInterest`; new host-tested `RefreshPolicy` model.
  - S5: licences.
  - All nits except two, kept on purpose: the kernel has no `os_log_create`, and the IOPCIMatch breadth is harmless.
- **Host tests:** 34 tests, 159 checks (clang and gcc, ASan/UBSan).
- **Bench build of the pre-review code** (dev install, CLT + KDK 25G241): kext, symbols, analyze, kclink and package
  all passed; 310/310 imports resolved.

## In flight
- **PR:** https://github.com/ownback/Ryzentosh-CPU/pull/2
- **macOS CI is green on 23f9c07** (Xcode 16.4, SDK 15.5): host tests, both kext binaries, plist and version checks,
  no Lilu/VirtualSMC imports in the PlugIn, analyzer clean. The plugin record is now constant-initialised static
  storage, which also fixed the analyzer finding on the old heap version.
- **Still needs the bench:** `symbols` (KDK 25G241) and `kclink` (boot-KC copy, full chain plus the PlugIn alone).
  I'm waiting for the Orchestrator's slot ("bench back"). Then, niced, in `~/tmp-ryzentosh-cpu`:
  - `git fetch --depth 1 origin feat/v0.1-sensors-mce && git reset --hard FETCH_HEAD`
  - `make test kext symbols analyze kclink package`
- **Bench scratch clone** `~/tmp-ryzentosh-cpu`: delete it after the rc1 build.

## Next step
1. Bench rebuild.
2. A new Fable re-check through delegate_task (`claude-fable-5-2`, high), given the brief, the findings and the fixes.
3. Tag `v0.1.0-rc1` as a pre-release (zip + sha256) and hand it to the EFI Lead:
   - Two Kernel/Add entries: RyzentoshCPU after Lilu and VirtualSMC, plus `Contents/PlugIns/RyzentoshCPUMCEBlock.kext`.
   - Remove SMCProcessorAMD and AppleMCEReporterDisabler.
4. P1–P8 and P2b (ADR-0001 §8).

## Open questions (sent to the Orchestrator)
1. btop-style apps that read only TC0P lose the CPU temperature. Accept for 0.1; PLATFORM could back TC0P later.
2. Per-CCD temperatures stay unpublished until the topology work.
3. The AppleIntelMCEReporter panic isn't reproduced on 25G241; the block is defensive. P2b (board-id restored) is the
   real test.
4. **PCPT under MacPro7,1** (parity call): publish with iMacPro1,1's tuple (recommended), or TCXc only?

## Blockers
None. Waiting on a bench slot.
