# STATE: Ryzentosh-CPU

Updated: 2026-12-07 evening by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `ci/pcheck-build`.

## Phase
**Phase 2: B0 done, A0 (RE) running** (brief from the Root Orchestrator 2026-12-07: CPU before GPU; track A hypervisor, track B power
management). v0.1 is done: PR #2 merged 2026-12-07 05:10Z (205e641, squash), rc1 live on the bench, 12h27 soak clean.

## Phase 2 (in flight)
- **Plan:** [PHASE2-PLAN.md](PHASE2-PLAN.md), merged as CPU#3 (0a5d175), all accepted by the Orchestrator. Recommended order: **B first** (B0 measurement tooling, then B1 C-states
  through `pmKextRegister`), A's RE (A0) in parallel, A's code after B1's candidate boot.
- **Findings:** [F-0002](FINDINGS.md) (RyzenHV native mode = Apple's `hv_support_kext` path; its extras are
  workarounds) and [F-0003](FINDINGS.md) (the PM interface on 25G241, XCPM off, no x86 favoured-core scheduling, survey
  and licences of the AMD PM projects, clean-room boundary).
- **Bridge task 0008** is committed on control-plane main (2ebf80b); Part B is pre-approved. The Orchestrator schedules
  the Omarchy boot and collects the outbox.
- **B0 done** ([F-0004](FINDINGS.md)): `tools/pcheck/vecload.c` + `b0-measure.sh`. Idle 28.3 W / 48 °C; AVX-512
  load about 105 W, AVX2 about 112 W, both about 4.8 GHz all-core, 78 °C. Below the 162 W PPT; Linux comparison in 0008.
  **Bench session 2026-12-07 19:07–19:17Z** (read-only, as the user; three load runs of 60 s), bench /tmp cleaned.
- **A0 running:** a reverse-engineer subagent (claude-opus-5-5) on AppleHV's trap ABI and client policy and on
  Hypervisor/Virtualization.framework, output `docs/LLMs/re/A0-applehv-hvf-abi.md`.
- **Bench use:** read-only, approved by the Orchestrator 2026-12-07. The KDK kernel/dSYM, AppleHV.kext and
  IOPlatformPluginFamily.kext are copied to the Dell's gitignored `~/Projects/Ryzentosh/temp/cpu-re/`, never committed.
  Bench /tmp is clean.

## Next step
1. B0 merged as CPU#4 (2775e28). PR #5 (CI builds tools/pcheck) waits for a CI run: GitHub created no Actions run in
   this repo after 19:04:52Z (none for #4's head/merge or #5); githubstatus green; reported to the Orchestrator.
2. A0 result → commit the RE notes, then ADR-0004 draft (A1/A2), with the parity-vs-workaround argument for taking
   AppleHV's match category and writing `hv_support_available` (Orchestrator: reviewer must rule on it).
3. ADR-0002 (B1 C-states) once 0008 returns `_CST`; its review before any candidate.
4. Still open from v0.1: the kext's `os_log` lines missing from `log show --last boot`.

## Blockers
None. Bridge 0008 gates B1's design (the `_CST` entry method).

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

