# STATE: Ryzentosh-CPU

Updated: 2026-12-07 ~02:15Z by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `feat/v0.1-sensors-mce`.

## Phase
v0.1 (release 0.1.0-alpha, step 5). **`v0.1.0-rc1` is tagged** (git tag only, no public download). Handed to the EFI
Lead. Waiting for the CPU candidate's hardware test, about 4th in the EFI order: USB → NVMe → hygiene → CPU →
SIP/SecureBoot → boot-args → RC.

## rc1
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

## Done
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

## In flight
- **PR:** https://github.com/ownback/Ryzentosh-CPU/pull/2 is open. I asked the Orchestrator whether to merge now or
  after the hardware test.
- **Bench scratch clone** `~/tmp-ryzentosh-cpu`: it holds the rc1 zip until the EFI Lead has copied it out. **Delete
  it after that.**

## Next step
1. When the EFI Lead confirms the copy, delete `~/tmp-ryzentosh-cpu` on the bench.
2. CPU candidate boot (the EFI Lead and the Orchestrator run it): ADR-0001 §8 P1–P8. Evaluate the results; fix
   anything that fails as rc2.
3. Merge the PR when the Orchestrator says.
4. After 0.1: P2b with board-id restored (E-AGDP), per-CCD keys with the topology work, PM, AMD-V.

## Blockers
None.
