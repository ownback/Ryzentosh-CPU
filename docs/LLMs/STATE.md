# STATE: Ryzentosh-CPU

Updated: 2026-12-07 ~01:58Z by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `feat/v0.1-sensors-mce`.

## Phase
v0.1 (release 0.1.0-alpha, step 5). **Fable re-check 2: APPROVE WITH NITS** (no blockers, no should-fixes). The nits
are fixed in 4dd173a, and CI is green. Waiting for the bench to be free again (NVMe candidate reboot ~01:57Z, idle
until ~02:10Z). Then: bench build, tag rc1.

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
- **Bench, 2026-12-07 ~01:30Z, on b9afb7b and then 565dc4a:**
  - `make test kext symbols analyze kclink package` all pass.
  - symbols: 312/312 imports for RyzentoshCPU and 290/290 for the PlugIn.
  - KextInject links Lilu → VirtualSMC → RyzentoshCPU → PlugIn, and then the PlugIn alone, with 0 imports to
    address 0.
  - The zip is reproducible: two clean builds give sha256
    `a43d309d…` (superseded by the 0edb3be build below).
  - Toolchain: bench CLT + KDK 25G241.
- **macOS CI** is green as well.
- **Fable re-check 1** (REQUEST CHANGES), fixed in 0edb3be:
  - Blocker: probe-declined instances freed by IOKit destroyed the live plugin. Now a single owner claims it with a
    compare-and-swap.
  - The sleep/wake notification had holes. Now the meter detects a sleep from `mach_continuous_time −
    mach_absolute_time`.
  - The kmod name was the literal macro name. Fixed, and the Makefile checks it.
  - Nits.
- **Bench on 0edb3be:** everything passes.
  - Imports: 313/313 for RyzentoshCPU and 290/290 for the PlugIn.
  - kclink passes, both passes.
  - The zip is reproducible: sha256 `ffc5e25e65afa00ba84a4e9c283d4f5a4730f2392a5e83e3c1e55e1b0e5d5754`.
  - CI is green.
- **Fable re-check 2: APPROVE WITH NITS.** Nits fixed in 4dd173a:
  - Tri-state plugin claim.
  - Unreliable clock pairs are skipped.
  - A failing energy read drops PCPT ("not readable") instead of freezing it.
  - `stop()` clears the owner under the work-loop gate.
  - ADR wording on the sleep check.
  - Host tests: 37 tests, 171 checks. CI green.
- **The bench build on 4dd173a was cut off by the reboot.** Rerun after 02:10Z, then tag.
- **Bench scratch clone** `~/tmp-ryzentosh-cpu`: delete it after the rc1 build.

## Next step
1. Bench rebuild.
2. A new Fable re-check through delegate_task (`claude-fable-5-2`, high), given the brief, the findings and the fixes.
3. Tag `v0.1.0-rc1`: **a tag only, no GitHub Release or assets** (Orchestrator 2026-12-07). Every public download
   waits for the owner's OK at the end of the umbrella release. Hand the EFI Lead:
   - the tag;
   - the zip's sha256;
   - the build command: on the bench, `make package` at the tag.
   The EFI changes are two Kernel/Add entries (RyzentoshCPU after Lilu and VirtualSMC, plus
   `Contents/PlugIns/RyzentoshCPUMCEBlock.kext`) and removing SMCProcessorAMD and AppleMCEReporterDisabler. The CPU
   candidate is about 4th in the EFI order: USB → NVMe → hygiene → CPU → SIP/SecureBoot → boot-args → RC.
   The rc1 notes must say that TC0P is lost; PLATFORM backs it later.
4. P1–P8 and P2b (ADR-0001 §8).

## Open questions
- Answered by the Orchestrator (2026-12-07):
  - Q1: losing TC0P is accepted for 0.1; it goes in the rc1 notes, and PLATFORM's Super I/O sensor backs it later.
  - Q2: OK.
  - Q3: no reproduction boot; the CPU candidate's boot proves the block holds.
  - Q4: PCPT under MacPro7,1 is accepted with iMacPro1,1's format (spa5, 0x81), and re-checked if the SMBIOS model
    changes after RB-0003c.
  - P2b is a post-0.1 check (E-AGDP isn't in the 0.1 order).
- The exact Kernel/Add entries went to the EFI Lead on 2026-12-07:
  - A: `RyzentoshCPU.kext`, after Lilu and VirtualSMC.
  - B: `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUMCEBlock.kext`.
  - Both MinKernel 25.0.0, MaxKernel 25.99.99, in SMCProcessorAMD's slot.
  - SMCProcessorAMD and AppleMCEReporterDisabler are removed.

## Blockers
None. Waiting on the Fable re-check. Then tag rc1 and send the EFI Lead (WIP branch `feat/cpu-v0.1`, entries already
applied) all of:
- the tag commit;
- the zip sha256;
- the sha256 of each bundle file (both binaries, both Info.plists);
- the zip's path on the bench.
