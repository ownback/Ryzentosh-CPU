# STATE: Ryzentosh-CPU

Updated: 2026-12-07 21:55Z by the Ryzentosh-CPU Lead (top-level thread `mcp:launch:93e39b…`, claude-opus-5-5 / max
while designing), branch `research/14-cpu-phase2` (issue ownback/Ryzentosh#14).

## Phase
**Phase 2: ADR-0004 at revision 3 (after Fable reviews 1 and 2, and prior art); waiting for the reviewer's
confirmation. ADR-0002 waits for bridge 0008.** This thread replaced the
delegated CPU Lead at bfbbaa7 (its handoff is in git history of this file).

## Merged
- **CPU#2** (205e641): v0.1 (TCXc/PCPT sensors + MCE block). rc1 live on the bench, 12h27 soak clean.
- **CPU#3** (0a5d175): [PHASE2-PLAN.md](PHASE2-PLAN.md), F-0002, F-0003. Orchestrator-accepted: **B first, A0 in
  parallel, X3D CCD steering dropped for parity.**
- **CPU#4** (2775e28): B0, F-0004 (idle 28.3 W / 48 °C; 24T vector load ~105–112 W at ~4.8 GHz, 78 °C).
- **CPU#5** (bfbbaa7): `make pcheck` in CI, the A0 RE notes, the handoff STATE.

## In flight (branch `research/14-cpu-phase2`, pushed; **draft PR [CPU#6](https://github.com/ownback/Ryzentosh-CPU/pull/6)**)
- **[ADR-0004](decisions/ADR-0004-hvf-svm-backend.md) (proposed)**: RyzentoshCPUHV on `hv_set_traps`/`hv_set_callbacks`.
  The ADR itself is the record of every finding and ruling (§12).
  - **87b9df3, first draft.** Fable review 1 (claude-fable-5-2/high) asked for changes: blocking B1–B3,
    should-fix S1–S10. Its rulings: §3.1 is the parity path; §3.2 is platform enablement, under conditions.
  - **0c2bec7, revision after review 1** (a fork of this Lead). All findings addressed; §12 maps each finding to its
    section. A0c open item 3 is closed (remoted), and F-0002 now points to ADR-0004.
  - **Revision 2, for prior art (this session; Orchestrator ask 2026-12-07).** AMDVirt @84c6a49 and amdhv @627b9f1
    are MIT forks of RyzenHV on the native path; the facts are in ADR §1/§7 and
    `docs/Research/notes/2026-12-07-prior-art-amdvirt-amdhv.md`.
    - §3.2 now finds the address by decoding Apple's exported `hv_get_support()`, as the last step of `start()`. On
      25G241 the whole function is `55 48 89 e5 8b 05 d32 5d c3`, pointing at `_hv_support_available` in
      `__DATA,__common`. The bounds check uses `_mh_execute_header` (kpi.private) and `getsectdatafromheader`
      (kpi.unsupported).
    - So no Lilu, no two-event latch, no TooLate. A-L (the Lilu variant) and F (the forks' form) are recorded as
      rejected.
    - §3.2.1: "IOKit" is published by `IOService::publishPMRootDomain()`, called from `IOPMrootDomain::start`. The one
      residual assumption is that our `start()` runs before launchd; T1 measures it.
    - New 25G241 facts: only `kernel_bootstrap` writes the variable (startup.c:785), and no KDK kext references it
      or `_hv_support_init`. The VZ XPC service imports 20 HVF calls, none from A2, so VZ needs only A1 (plus
      O4/O9/O16).
    - New O16: VZ and MSR 0x49 (AMDVirt's IBPB report).
  - **Review 2** (Fable re-check of 3336bbe, claude-fable-5-2/high, 21:3xZ): **REQUEST CHANGES**, two small
    blocking fixes. The §3.2 ruling carries over to A (platform enablement). §3.2.1 meets review 1's condition only
    with a root-mount guard.
    - N1: `vfs_rootvnode()` must be NULL before the store and is re-read after the fenced store, giving
      `HVSupportOrdered`. A late `start()` then means D instead of a silent late publish.
    - N2: INVD always intercepted.
    - F1–F8: deadline race, `thread_call_cancel_wait` lifetime, the exit-8 state machine, LbrVirt gate, PKRU
      switching, `exitEpoch` downgrade wait, binding at first touch (O17), O16 not absorbing the exit.
    - Review text: scratchpad `adr0004-review2.md`; the record is in ADR §12.
  - **Revision 3 (this commit): all of review 2 addressed.** Bench facts behind it (read-only):
    - host XCR0 = 0x7;
    - `vfs_rootvnode`/`vnode_put` in kpi.bsd, `thread_call_cancel_wait` in kpi.private;
    - Sandbox (Boot KC, depends on AMFI) loads right after `PE_init_iokit()` via `load_security_extensions_function()`
      (bench tags AMFI 28, Sandbox 46, Lilu 57);
    - AppleHV uses `kernel_debug`, not `hv_trace_guest_*`.
  - **Next:** ask the same reviewer (agent `ab372f2a3baa60da9`, while it exists) to confirm revision 3. Then mark
    CPU#6 ready and tell the Orchestrator. O15 for the Orchestrator is now: wired guest memory, and D on boots where
    `start()` comes after the root mount.
- 5c9e3e8 (pushed, in CPU#6): [ADR-0002 draft](decisions/ADR-0002-cstates-pmkextregister.md), the CHANGELOG
  "Documentation" entry, `tools/pcheck/cpuidump.c` + Makefile (`make pcheck`; bench build with the WARN flags OK).
  The Orchestrator asked for the early push (20:4xZ) and wants no reply until CPU#6 is ready for merge.
- **Bench CPUID (native, cpuidump, 20:30Z):** family 19h model 0x61; ARAT 1; MONITOR 1, MWAIT EMX/IBE 1, leaf 5
  EDX 0x11 (MWAIT = C1 only, so deep states must be `_CST` SystemIO entries); TSC-deadline 0; x2APIC not advertised;
  Fn8000_000A NASID 32768 with NP/NRIPS/VmcbClean/FlushByAsid/DecodeAssists/V_SPEC_CTRL/VNMI/AVIC/x2AVIC;
  Fn8000_0021 **VERW_CLEAR 0** (TSA mitigation unavailable on this microcode), AutomaticIBRS 1, SRSO_NO 0.
- **ADR-0002 facts (25G241):** every `pmDispatch` field except `MachineIdle` + the 4 latency hooks stays NULL and
  then each wrapper takes today's path (`exitHaltToOff` NULL → KERN_SUCCESS, which `acpi_sleep_kernel` requires);
  `pmUnRegister` isn't exported; no KDK kext imports `_pmKextRegister`; `machdep.xcpm.mode` 0; latency-limit
  callers include AppleUSBXHCIPCI, AppleGFXHDA, IOUSBMassStorageDriver, IOGPUFamily; `x86_lcpu.rtcPop` at +0x60
  (DWARF). B1 becomes its own PlugIn (`RyzentoshCPUPM`) so it can be rolled back alone.

## Key facts found this session (details in the RE notes)
- **Virtualization.framework refuses every configuration while `kern.hv_support` is 0** (`isSupported` and
  `validateWithError:` both read the sysctl in the app process), so publishing it is required for VZ, Docker (VZ) and
  UTM (VZ). Apple's docs name the sysctl as the availability check. QEMU master doesn't read it.
- AppleHV lives in the System KC; `AppleHVClient` doesn't exist (vestigial key); the traps are the whole interface.
- **EPT pmaps are unusable on AMD**: `pmap_flush_tlbs` runs INVEPT on all CPUs for any EPT pmap, even from
  `pmap_destroy` → #UD. The SVM backend keeps its own NPT and pins guest memory (wired; A3 tracks reclaim).
- Callback contexts: suspend/resume run on the boot CPU with the other CPUs off (resume before they restart);
  dispatch/preempt on every context switch; task_destroy also on exec; memory_pressure is never called.
- `hv_support_available`, `hv_disable`, `pmDispatch`, `pmInitDone` are `(__DATA,__common)` externals in the kernel
  symtab (not exported). Bench `kern.uuid` = KDK kernel UUID 1291D44A-…
- xnu `pmCPU.c`: every `pmDispatch` field is NULL-checked, so a table with only `MachineIdle` keeps all other paths on
  the kernel defaults; `MachineIdle` runs only once `pmInitDone` (set by the `initComplete` callback); it is entered
  with interrupts off and the default path is `sti; hlt; cli`. ACPI processor objects on the bench: PR00–PR17
  (ACPI0007), `_CST` presence not checked yet.

## Next steps
1. ADR-0004: fork's revision → fresh Fable re-check → push, draft PR (docs + cpuidump; record the bench build in the
   PR since Actions creates no runs) → `link_pull_request` → status line to the Orchestrator.
2. ADR-0002 (B1): draft written; finish when the bridge 0008 outbox arrives (`_CST` entry method and
   latencies, idle W all-states vs C1-only, ARAT, SVM BIOS state). Fable review, then tests first, implementation,
   bench build, review, candidate via the Orchestrator (artifact path + sha256).
3. A1 code only after B1 has passed its candidate boot (one EFI change at a time).
4. Later: B2 (CPPC/EPP), B3 (topology), SMU single owner shared with RyzentoshGPU (iGPU stays in the GPU kext).

## Open questions
- Is SVM enabled in the BIOS (VM_CR.SVMDIS)? (bridge 0008 Part A step 3)
- Is `pmDispatch` NULL at run time? Expected yes (`xcpm_mode` 0); B1 reads it through its symbol and refuses otherwise.
- Why does the package stop at ~112 W / 4.8 GHz under vector load? (0008 Part B)
- ADR-0004 open items O4 (which exits `run()` absorbs), O8 (BIOS SVM), O9 (does VZ mask RDRAND/RDSEED exiting by
  capability; SVM can't intercept them), O10, O11.
- From v0.1: the kext's `os_log` lines don't show in `log show --last boot`.

## Bench access notes
- `ssh -o HostKeyAlias=10.0.0.64 -i ~/.ssh/ryzentosh_mac ryzentosh@100.116.172.65` (Tailscale); never `ryzentosh-mac`
  (the owner's daily). `/usr/bin/log` (`log` is a zsh function there); zsh does not word-split `$VAR`. The bench clock
  shows local time; use `date -u`.
- Read-only plus running our tools as the user is approved; load runs ≤ 2 min; no sudo, kextload, reboots or writes
  outside /tmp without asking the Orchestrator; clean /tmp afterwards. Apple binaries stay in the Dell's gitignored
  `temp/`, findings quote symbols/offsets only, redact identity from ioreg/sysctl output.
- Sessions 2026-12-07 (this thread): ~19:30Z sysctl/ioreg reads (kern.uuid, ACPI plane); ~19:35–19:47Z A0c RE
  (shared cache, codesign, SDK headers; /tmp/a0c removed). Earlier thread: ~19:00Z, 19:07–19:17Z, ~19:40Z.

Models used this phase: claude-opus-5-5/max (Lead, design), claude-opus-5-5/high (reverse-engineer ×2: A0b, A0c),
claude-haiku-5-5/medium (web-researcher), claude-fable-5-2/high (reviewer, done: request changes), fork of the
Lead (claude-opus-5-5, ADR-0004 revision, running). Earlier: opus/high Lead,
sonnet/medium survey, opus A0.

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

