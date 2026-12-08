# STATE: Ryzentosh-CPU

Updated: 2026-12-08 by the Ryzentosh-CPU Lead (top-level thread, claude-opus-5-5 / max while designing), branch
`research/14-adr0004-deviation` (issue ownback/Ryzentosh#14).

## Phase
**Phase 2.**
- CPU#8 (ADR-0004 revision 5) passed its Fable re-check (approve with nits, applied). It also carries the #17
  audit's facts (items 4, 6, 7) and is ready for the Orchestrator to merge.
- CPU#9 (ADR-0002 revision 2) is in its first Fable review.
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

## In flight: CPU#8 (branch `research/14-adr0004-deviation`, from main 123e7da, docs only)
ADR-0004 revision 5, at the Orchestrator's request:
- **§3.2.2 "Deviation from PHASE2-PLAN".** The plan first said "resolved symbol (Lilu), never by decoding code".
  - Why decode plus bounds wins here: no Lilu dependency, no TooLate case.
  - Why it isn't the forks' workaround: an exact shape match on the pinned build, section bounds, a single write, an
    ordering proof.
  - PHASE2-PLAN's A1 bullet now points to it.
- **Fail closed** (condition 6, **T16** with three test-only builds: shape, bounds, guard): nothing is written,
  `kern.hv_support` stays 0, one fault line, everything else keeps working. Host tests for every refusal path.
- **OID read-back.** `sysctlbyname` *is* KPI (kpi.libkern, an alias of `kernel_sysctlbyname`; xnu
  `config/Libkern.exports`). So steps 2 and 4 also read `kern.hv_support` through its OID. My pre-compaction note
  that it isn't exported was wrong; it never reached a doc or the Orchestrator.
- **O15 answered by the Orchestrator** (2026-12-08):
  - (a) Each pin runs xnu's own global mlock check: `vm_page_wire_count` (kpi.private) + request ≤
    `vm.global_user_wire_limit` (read through `sysctlbyname`). No budget of our own. §8 names pageable memory (A3)
    as the real parity target.
    - Evidence: xnu limits only user wiring ("Wiring on behalf of the kernel never fails", `vm_map_wire_count_add`).
    - `munlock(2)` can undo a task charge.
    - AppleHV wires nothing: it imports `hv_ept_pmap_create`/`vm_map_create`/`mach_vm_remap`/`vm_fault`.
  - (b) D accepted for a late `start()`. T1 tallies such boots; more than 1 in 10 goes back to the Orchestrator.
- **C9 (TSA):** mitigation A gates on the microcode patch level (MSR 0x8B, ≥ 0x0A60120A for 19h/61h/2).
  `machdep.cpu.microcode_version` = 186 is AMD_Vanilla's constant (`_cpuid_set_generic_info` patch), not the patch
  level.
- **Fable re-check (claude-fable-5-2/high, on cf92e57): approve with nits. "Ruling on §3.2.2: accepted"**, platform
  enablement, not a workaround. Its nits are applied in the follow-up commit:
  - a symbol-table walk is rejected too;
  - the read-back isn't a distinction;
  - RyzenHV's daemon runs at boot, not "after login" (also fixed in F-0002);
  - amdhv's toggle and un-publish;
  - more host refusal paths;
  - kclink proves the Libkern link;
  - the pin race;
  - the `mlock` side effect;
  - the TSA stepping, per-CPU check, VERW form and PROVENANCE row.
- **The #17 assumption audit, items 4, 6 and 7** (Orchestrator, 2026-12-08, after the re-check; facts only, no design
  change, so not re-reviewed):
  - item 4: the SMU triples are confirmed in {msg, rsp, args} order. PHASE2-PLAN already had the right labels and
    this repo's STATE never listed them; the swapped labels were in the control plane's notes, and #15 lists the
    values in DrogaBox's {msg, arg, rsp} order. SMN goes through 0x60/0x64, as on mainline Linux.
  - item 6: F-0004 answered. The ~112 W ceiling is the stock X3D voltage cap; macOS isn't missing PPT.
  - item 7: no named client needs A2 (ADR-0004 §5, PHASE2-PLAN). Also corrected: current QEMU and UTM don't read
    `kern.hv_support` (ADR-0004 §2 item 1 and §12, F-0002). Re-checked against qemu@1774f22, UTM@3d4b8d8, amkillam
    `smu.c` and RyzenHV issue 4, which native mode (traps plus sysctl) fixed.
- CPU#8 is marked ready; the Orchestrator merges.

## In flight: CPU#9 (branch `research/14-adr0002-cst`, from main 123e7da, docs only)
- ADR-0002 revision 2:
  - `_CST` lookup option (a): provider `_CST`, then the ACPI0007 device with `_UID` == `processor-id`, then HLT;
    nothing registered if no CPU has one;
  - §3.5 corrected (PRxx are SSDT-CPUR `Processor ()` objects);
  - §3.7 firmware facts;
  - no P_BLK and no SSDT change (§5.8);
  - alternatives G and H;
  - host test H4.
- Committed without switching this worktree (plumbing), so the working tree of the CPU#8 branch still shows ADR-0002
  as modified. Drop that copy after CPU#8 merges. STATE and CHANGELOG lines for it follow after CPU#8 merges.
- Next: the first Fable review → fix → mark ready.

## Orchestrator decisions this session (2026-12-08)
- **ADR-0002 `_CST`: option (a), generic.** Lookup order:
  1. `_CST` on the AppleACPICPU provider;
  2. else the ACPI0007 device whose `_UID` equals the provider's `processor-id`;
  3. else HLT for that CPU.
  - No usable `_CST` anywhere: register nothing, one fault line. No SSDT change.
- **ACPI#3 (PblkAddress) doesn't block B1.** B1 never reads P_BLK. The Orchestrator stages ACPI#3 in its own
  candidate boot, never together with B1.
- amdhv upstream: no issue needed. The MIT LICENSE covers every file: SPDX + the Illia Haidai notice + one PROVENANCE
  row per file.
- SMU reads: control plane bridge 0008 Part C (results in `outbox/0008-cpu-pm-svm/`).
- B1 candidate: tell the Orchestrator when ready; it stages under efi-lock and schedules the boot.

## Bench facts read this session (read-only, 2026-12-08)
- IOACPIPlane: `\_SB.PLTF` (ACPI0010) has 24 registered IOACPIPlatformDevice children C000–C017 (ACPI0007,
  `_UID` "0"–"23").
  - PR00–PR17 have `processor-id` 0,2,4,…,22,1,3,…,23, and unit addresses equal to the APIC IDs (0–B, 10–1B).
  - AppleACPICPU has `IOCPUNumber` 0–23. So PR01 maps to C002, not C001.
- `hw.memsize` 48 GiB; `vm.global_user_wire_limit` = `vm.user_wire_limit` = 40 716 289 966;
  `vm.global_no_user_wire_amount` 10 823 317 586; `ulimit -l` unlimited.
- `machdep.cpu.signature` 0xA60F12 (19h/61h stepping 2); `machdep.cpu.microcode_version` 186 (AMD_Vanilla constant).

## Next steps
1. CPU#8: done (re-check passed, nits applied, #17 items 4/6/7 folded in, ready).
2. ADR-0002 revision (CPU#9, written). Folds in:
   - the `_CST` path above;
   - the firmware facts (C1 FFH MWAIT 0, C2 SystemIO 0x414 18 µs, C3 0x415 350 µs, `_CSD` HW_ALL, no `_OSC`/`_PDC`,
     no Notify 0x81, `_LPI` ignored);
   - "no P_BLK path";
   - O1/O6 answered.

   Fable review running.
3. **Switch to implementation** (tell the Orchestrator): the B1 host side by an implementer subagent
   (claude-opus-5-5/high), tests first.
   - `_CST` parser fixtures from the BIOS 4005 package;
   - state selection with latency limits;
   - the ARAT gate;
   - the PRxx→ACPI0007 matcher against the bench topology.

   Then bench build, review, B1 candidate via the Orchestrator (artifact path + sha256).
4. A1 code only after B1 has passed its candidate boot (one EFI change at a time).
5. Later: B2 (CPPC/EPP), B3 (topology), SMU single owner shared with RyzentoshGPU (iGPU stays in the GPU kext).

## Open questions
- Is SVM enabled in the BIOS (VM_CR.SVMDIS)? (bridge 0008)
- Is `pmDispatch` NULL at run time? Expected yes (`xcpm_mode` 0). B1 reads it through its symbol and refuses otherwise.
- The bench's microcode patch level (decides mitigation A; bridge 0008 records it, the backend reads MSR 0x8B).
- ADR-0004 open items O4, O8, O9, O10, O11, O12, O13, O14, O16, O17.
- From v0.1: the kext's `os_log` lines don't show in `log show --last boot`.

## Key facts (details in the RE notes and ADRs)
- **Virtualization.framework refuses every configuration while `kern.hv_support` is 0**, so publishing it is required
  for VZ, Docker (VZ) and UTM's Apple backend. QEMU master and UTM's QEMU backend don't read it (UTM hard-codes
  support on macOS).
- No named client needs A2 (in-kernel APIC, VMCS shadowing); it waits for one (VirtualBox NEM is the one to check).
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
- Sessions 2026-12-08: IOACPIPlane/AppleACPICPU, wire-limit sysctls, machdep.cpu reads (read-only, no /tmp use).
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

