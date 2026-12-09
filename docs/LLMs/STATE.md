# STATE: Ryzentosh-CPU

## 2026-12-09 — Workflow policy sync

- Instruction files now follow the central ADR-0007 workflow: this component thread is led by a Project Architect; implementation, testing, and independent review are delegated as scoped roles.
- Human issues stay in this component repository. AI-discovered cross-project issues are tracked in `ownback/Ryzentosh` and target this component.
- Driver plans requiring Apple behavior/interface knowledge need a reverse-engineering report before planning; fresh PR threads use concise handoffs.
- No product code, issue, PR, or hardware state was changed in this policy sync. Earlier state below is preserved as the component status snapshot.

Updated: 2026-12-08 by the Ryzentosh-CPU Lead (top-level thread, claude-opus-5-5 / max while designing), branch
`research/14-adr0002-cst` (issue ownback/Ryzentosh#14).

## Phase
**Phase 2.**
- CPU#8 (ADR-0004 revision 5) is merged.
- CPU#9 (ADR-0002 revision 3, plus the ADR-0004 delta fixes and the Orchestrator's rulings): the Fable re-check
  approved with nits, and they are applied. It is ready for the Orchestrator's merge.
- Then the B1 host side, tests first, by an implementer subagent at Opus 5.5/high.
- Bridge 0008 is pending (SMU reads are now its Part C). A1 code waits for B1.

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
    cap). Its A2 and UTM wording was corrected by the delta re-check (CPU#9, below).

## In flight: CPU#9 (branch `research/14-adr0002-cst`, docs only; main merged in at 6876cb6)
- ADR-0002 revision 2:
  - `_CST` lookup option (a): provider `_CST`, then the ACPI0007 device with `_UID` == `processor-id`, then HLT;
    nothing registered if no CPU has one;
  - §3.5 corrected (PRxx are SSDT-CPUR `Processor ()` objects);
  - §3.7 firmware facts;
  - no P_BLK and no SSDT change (§5.8);
  - alternatives G and H;
  - host test H4.
- Also in this PR:
  - ADR-0004 §3.3 item 4 is closed: no upstream issue for amdhv, per the Orchestrator;
  - PROVENANCE gets a planned amdhv row with the note it asked for;
  - STATE and CHANGELOG record CPU#8's merge.
- This worktree is now on the CPU#9 branch. The merged CPU#8 branch stays on the remote.
- **Delta re-check of the #17 edits** (claude-fable-5-2/high, on 06d13dd + 241bbad): REQUEST CHANGES, wording only.
  The §3.2 rulings stand. The fixes are applied here (ADR-0004 §12 has the list):
  - "A2 may shrink to nothing" broke the parity rule. A2 now comes last in track A and is still owed, and the phase
    is the Orchestrator's call (O18).
  - UTM reads `kern.hv_support` through VZ: its new-VM wizard asks `VZVirtualMachine.isSupported`. RyzenHV's
    sysctl write is a separate switch.
  - amdhv has more contributors than nofendian17 (bluefield-creator's SVM commits are in files A1 would copy).
  - Nits: the PROVENANCE intro, the A0 note's answers, PM tables 14 not 18.
- **ADR-0002 rev 2 review** (claude-fable-5-2/high): REQUEST CHANGES.
  - B1 (blocking): `IOCPUNumber` is AppleACPICPU's start-order counter, not xnu's CPU number. Key the tables by the
    provider's `processor-number`, cross-checked against `ml_get_apicid`. The bench confirms the mismatch (below).
  - B2 (blocking): gate 6 needs GetLCPU, which exists only after `pmKextRegister` fills the callbacks. Register the
    callbacks first (NULL table), run the gate, then register the table.
  - Should-fix 1–10:
    - decode `pmCPUControl` instead of using Lilu (Orchestrator asked: (a) decode, (b) keep Lilu);
    - a fail-closed build check plus a T16-like test;
    - an order-independent `_CST` join;
    - the deadline/urgency/RT hooks as recorded parity gaps plus a timer-latency test;
    - type-3 BM_RLD and FADT reading;
    - the `MachineIdle` defaults;
    - the predictor (GPL study-only);
    - the PHASE2-PLAN deviations (PlugIn, `rtcPop`, C1 MWAIT);
    - lifecycle;
    - tests.
  - Plus nits.
- **ADR-0002 revision 3** (written 2026-12-08, all review 1 findings; §11 maps each to its section):
  - tables keyed by `processor-number`, with a `processor-lapic` == `ml_get_apicid` cross-check;
  - `pmKextRegister(102, NULL, &callbacks)` first, then the identity gate, then the table;
  - `pmDispatch` by decoding `pmCPUControl`, re-read just before registering;
  - a fail-closed build check: whole-function shapes of `pmKextRegister`, `pmCPUControl` and `setPop` (which pins
    the `rtcPop` offsets), plus test C7;
  - the join runs on one kernel thread, once the root nub has finished matching and the processor and ACPI0007
    nubs are quiet;
  - the FADT through `getACPITableData`, BM_RLD not written, and the predictor constants;
  - the parity gap (deadline, urgency and RT hooks) recorded, measured by C8 and closed in B1.1;
  - §5.9 lists the PHASE2-PLAN deviations, and the PHASE2-PLAN B1 bullet now matches;
  - the PlugIn never unloads: the worker blocks without bound, a registered table can't be withdrawn, and no
    linked KPI joins a kernel thread. kpi.private is linked only for `_mh_execute_header`, as in ADR-0004;
  - tests H5–H7, C0 (dry run), C7–C10 and numeric marks.
- **Re-check** (claude-fable-5-2/high, on 22e799e): APPROVE WITH NITS. Six should-fix items and 13 nits, all text or
  test plan. Verified and applied (ADR-0002 §11 has the map):
  - `IOResources` sits under the root nub (bench), so the wait now covers only the processor and ACPI0007 nubs;
  - `_mh_execute_header` is only in kpi.private;
  - C0 runs through §5.3 step 10;
  - the build check also matches `GetLCPU` and `initComplete`;
  - a non-zero `CST_CNT` is a refusal;
  - there are per-CPU counters;
  - OverlordDev is added to the amdhv contributors.
- Next: mark CPU#9 ready, then the B1 host side.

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
1. CPU#8: merged (5854592).
2. ADR-0002 revision 3 (CPU#9, written): the Fable re-check, its fixes, then mark CPU#9 ready.
3. **Switch to implementation** (tell the Orchestrator): the B1 host side by an implementer subagent
   (claude-opus-5-5/high), tests first (ADR-0002 §8 H1–H7).
   - `_CST` parser fixtures from the BIOS 4005 package, and the FADT reader;
   - state choice, latency limits and the predictor;
   - the gates and the fail-closed build check, with the decode helper shared with ADR-0004 §3.2;
   - the `processor-number`/`processor-lapic` join against the bench table.

   Then bench build, review, the C0 dry-run candidate via the Orchestrator (artifact path + sha256), then the
   registering candidate.
4. A1 code only after B1 has passed its candidate boot (one EFI change at a time).
5. Later: B2 (CPPC/EPP), B3 (topology), SMU single owner shared with RyzentoshGPU (iGPU stays in the GPU kext).

## Open questions
- Is SVM enabled in the BIOS (VM_CR.SVMDIS)? (bridge 0008)
- Is `pmDispatch` NULL at run time? Expected yes (`xcpm_mode` 0). B1 reads it by decoding `pmCPUControl` and refuses
  otherwise; C0 logs it.
- The bench FADT's PM1a status port (0x800 expected; ADR-0002 O9, C0).
- The bench's microcode patch level (decides mitigation A; bridge 0008 records it, the backend reads MSR 0x8B).
- ADR-0004 open items O4, O8, O9, O10, O11, O12, O13, O14, O16, O17.
- From v0.1: the kext's `os_log` lines don't show in `log show --last boot`.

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
- `ssh -o HostKeyAlias=10.0.0.64 -i ~/.ssh/ryzentosh_mac ryzentosh@100.116.172.65` (Tailscale); never `ryzentosh-mac`
  (the owner's daily). `/usr/bin/log` (`log` is a zsh function there); zsh does not word-split `$VAR`. The bench clock
  shows local time; use `date -u`.
- Read-only plus running our tools as the user is approved; load runs ≤ 2 min; no sudo, kextload, reboots or writes
  outside /tmp without asking the Orchestrator; clean /tmp afterwards. Apple binaries stay in the Dell's gitignored
  `temp/`, findings quote symbols/offsets only, redact identity from ioreg/sysctl output.
- Sessions 2026-12-08: IOACPIPlane/AppleACPICPU, wire-limit sysctls, machdep.cpu reads; ~01:55Z the PRxx provider
  properties via `ioreg` (all read-only, no /tmp use).
- Sessions 2026-12-07 (this thread): ~19:30Z sysctl/ioreg reads (kern.uuid, ACPI plane); ~19:35–19:47Z A0c RE
  (shared cache, codesign, SDK headers; /tmp/a0c removed). Earlier thread: ~19:00Z, 19:07–19:17Z, ~19:40Z.

Models used this phase: claude-opus-5-5/max (Lead, design and ADR revisions), claude-opus-5-5/high
(reverse-engineer ×2: A0b, A0c; implementer for B1 next), claude-haiku-5-5/medium (web-researcher),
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

