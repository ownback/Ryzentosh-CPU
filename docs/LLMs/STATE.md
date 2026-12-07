# STATE: Ryzentosh-CPU

Updated: 2026-12-07 evening by the Ryzentosh-CPU Lead (claude-opus-5-5 / high), branch `ci/pcheck-build` (handoff).

## Phase
**Phase 2, handoff (2026-12-07 ~20:00Z).** This Lead ran as a delegated child of the control-plane thread by mistake;
the Orchestrator replaces it with a top-level CPU Lead thread in the Ryzentosh-CPU project. Everything below is the
complete state; nothing lives only in chat.

## Merged
- **CPU#2** (205e641): v0.1 (TCXc/PCPT sensors + MCE block). rc1 live on the bench, 12h27 soak clean.
- **CPU#3** (0a5d175): [PHASE2-PLAN.md](PHASE2-PLAN.md), FINDINGS F-0002 (RyzenHV = Apple's `hv_support_kext` path,
  its extras are workarounds) and F-0003 (PM interface on 25G241, XCPM off, idle = `hlt`, no x86 favoured-core
  scheduler, survey + licences of AMD PM projects, clean-room boundary). All accepted by the Orchestrator: **B first,
  A0 in parallel, X3D CCD steering dropped for parity.**
- **CPU#4** (2775e28): B0, `tools/pcheck/vecload.c` + `b0-measure.sh`, FINDINGS F-0004 (idle 28.3 W / 48 °C; 24-thread
  AVX-512 about 105 W, AVX2 about 112 W, both about 4.8 GHz all-core, 78 °C, below the 162 W PPT).

## Open PR
- **CPU#5** `ci/pcheck-build`: `make pcheck` (smckey/cpufreq/vecload for x86_64, -Werror -Wshadow) in `tools/ci.sh`,
  `bash -n` on the scripts, this handoff STATE and the A0 RE notes. Bench build with the same flags: clean.
  **GitHub Actions creates no runs** in this repo after 19:04:52Z (account-level hold, the Orchestrator is taking it to
  the owner); the Orchestrator merges on a CI run or on the bench evidence.

## A0 (hypervisor RE) status
- A reverse-engineer subagent (claude-opus-5-5) worked on AppleHV's trap tables, callbacks, client policy, commpage,
  shared vCPU state, Hypervisor.framework's checks and Virtualization.framework's needs. It was stopped at the handoff;
  its notes, with OPEN items marked, are in [re/A0-applehv-hvf-abi.md](re/A0-applehv-hvf-abi.md).
- Inputs (Dell, gitignored, never commit): `~/Projects/Ryzentosh/temp/cpu-re/` holds the KDK 25G241 `kernel` +
  `kernel.dSYM`, `AppleHV.kext`, `IOPlatformPluginFamily.kext`, xnu `pmCPU.{c,h}` / `hv_support_kext.{c,h}`, and
  anything A0 extracted.

## Next steps (Orchestrator-approved order)
1. Merge CPU#5.
2. **ADR-0004 (A1/A2, SVM backend)** from A0: PlugIn `RyzentoshCPUHV.kext` taking IOMatchCategory "AppleHV" on
   IOResources above AppleHV's score 0; traps/callbacks registered once at start; lazy SVME per CPU; AppleHV's client
   policy; RyzenHV's MIT core after a license-auditor pass; AppleHV's extra traps (addrspace, io notifiers, MSI,
   in-kernel APIC) for VZ. **The Orchestrator requires the ADR to argue, for the reviewer to rule on, whether taking
   AppleHV's match category and writing the unexported `hv_support_available` through its symbol is a parity path
   or a workaround.**
3. **ADR-0002 (B1, C-states via `pmKextRegister`)** once bridge 0008 returns (`_CST` entry method, idle W all-states vs
   C1-only, ARAT). Bridge 0008 is committed on control-plane main (2ebf80b), Part B pre-approved; the Omarchy boot
   waits on the owner, and the Orchestrator passes the outbox. ADR review before any candidate; the Orchestrator
   schedules candidate boots under the EFI lock.
4. Then B2 (CPPC/EPP), B3 (topology, fewer AMD_Vanilla cache patches, per-CCD keys), the SMU single-owner interface
   for RyzentoshGPU.

## Open questions
- Is `pmDispatch` NULL at run time on this machine (expected: `xcpm_mode` 0)? B1 must read it via its symbol and
  refuse otherwise (`pmKextRegister` panics on re-registration).
- Is SVM enabled in the BIOS (VM_CR.SVMDIS, bridge 0008)? A needs it.
- Why does the package stop at about 112 W / 4.8 GHz under vector load (TDC/EDC or X3D cap)? Linux comparison in 0008.
- Which AppleHV traps/APIC options does Virtualization.framework need on x86 (A0 OPEN items)?
- From v0.1: the kext's `os_log` lines don't show in `log show --last boot`.

## Bench access notes
- `ssh -o HostKeyAlias=10.0.0.64 -i ~/.ssh/ryzentosh_mac ryzentosh@100.116.172.65` (Tailscale); never `ryzentosh-mac`
  (the owner's daily). `/usr/bin/log` (`log` is a zsh function there); zsh does not word-split `$VAR`.
- Read-only plus running our tools as the user is approved; load runs ≤ 2 min; note bench sessions here; no sudo,
  kextload, reboots or writes outside /tmp without asking the Orchestrator; clean /tmp afterwards. Apple binaries stay
  in the Dell's gitignored `temp/`, findings quote symbols/offsets only, redact identity from ioreg/sysctl output.
- Sessions so far (2026-12-07): ~19:00Z KDK/ioreg/sysctl reads; 19:07–19:17Z B0 runs; ~19:40Z pcheck build check.
  Bench /tmp clean after each.

Models used this phase: claude-opus-5-5/high (Lead), claude-sonnet-5-5/medium (web-researcher survey),
claude-opus-5-5 (reverse-engineer A0).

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

