# STATE: Ryzentosh-CPU

Updated: 2026-12-07 ~05:12Z by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `feat/v0.1-sensors-mce`.

## Phase
v0.1 (release 0.1.0-alpha, step 5): **hardware-verified.**
- EFI#34 (CPU) is KEPT as the dev baseline; the USB candidate (#35) runs on top of it.
- `p-checks.sh` @99fb2dd on #35 (boot 05:04:05Z): **all pass, 0 FAILs**, P0–P5 plus P8.
- PR #2 has been reported to the Orchestrator for merging.
- [FINDINGS F-0001](FINDINGS.md): the CPU boosts under macOS without PM (1 thread 5268 MHz; 24 threads median 4958
  MHz). The low power comes from the light load.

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
- **PR:** https://github.com/ownback/Ryzentosh-CPU/pull/2 stays open. **The Orchestrator merges it once the candidate
  passes P1–P8.**
- **P-check script:** `tools/pcheck/p-checks.sh`, pinned at commit 7b7ea45 (sha256 c29f2371…), with
  `tools/pcheck/smckey.c`, a read-only AppleSMC reader.
  - It covers P0–P5 and P8. P6 is covered by design; P7 sleep is N/A for 0.1 (the firmware framebuffer blocks sleep).
  - The command and the expected values went to the Orchestrator.
  - A dry run on the dev EFI worked; the reader decoded SMCProcessorAMD's PCPT.
- **Bench scratch clone:** deleted 2026-12-07 ~05:10Z, after the passing run.

## Next step
1. The Orchestrator merges PR #2 (without deleting the branch).
2. Open item to look at: the kext's own `os_log` lines (e.g. "serving PCPT TCXc through VirtualSMC") didn't show up in
   `log show --last boot` on the bench. The kext works; the cause could be early-boot kernel log retention.
3. After 0.1, from F-0001:
   - idle power vs the Linux baseline (C-states);
   - CPPC / X3D CCD-aware scheduling;
   - a vector load to check PPT.
   Also: P2b with board-id (E-AGDP), per-CCD keys (topology), PM, AMD-V.

## Blockers
None.
