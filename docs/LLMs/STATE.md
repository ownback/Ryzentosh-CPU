# STATE: Ryzentosh-CPU

Updated: 2026-12-07 20:45Z by the Ryzentosh-CPU Lead (top-level thread `mcp:launch:93e39b…`, claude-opus-5-5 / max
while designing), branch `research/14-cpu-phase2` (issue ownback/Ryzentosh#14).

## Phase
**Phase 2: ADR-0004 written, Fable parity review running; ADR-0002 waits for bridge 0008.** This thread replaced the
delegated CPU Lead at bfbbaa7 (its handoff is in git history of this file).

## Merged
- **CPU#2** (205e641): v0.1 (TCXc/PCPT sensors + MCE block). rc1 live on the bench, 12h27 soak clean.
- **CPU#3** (0a5d175): [PHASE2-PLAN.md](PHASE2-PLAN.md), F-0002, F-0003. Orchestrator-accepted: **B first, A0 in
  parallel, X3D CCD steering dropped for parity.**
- **CPU#4** (2775e28): B0, F-0004 (idle 28.3 W / 48 °C; 24T vector load ~105–112 W at ~4.8 GHz, 78 °C).
- **CPU#5** (bfbbaa7): `make pcheck` in CI, the A0 RE notes, the handoff STATE.

## In flight (branch `research/14-cpu-phase2`, pushed; **draft PR [CPU#6](https://github.com/ownback/Ryzentosh-CPU/pull/6)**)
- 87b9df3: **[ADR-0004](decisions/ADR-0004-hvf-svm-backend.md) (proposed)**: RyzentoshCPUHV PlugIn on
  `hv_set_traps`/`hv_set_callbacks`; holds AppleHV's IOMatchCategory (§3.1) and publishes `kern.hv_support` through
  the resolved `hv_support_available` symbol (§3.2), both argued for the reviewer. Plus RE notes A0b (in
  [re/A0-applehv-hvf-abi.md](re/A0-applehv-hvf-abi.md)), [re/A0c-vz-hvf-bench.md](re/A0c-vz-hvf-bench.md) and the web
  note `docs/Research/notes/2026-12-07-kern-hv-support-consumers.md`.
- **Fable review of ADR-0004 done (20:1xZ): REQUEST CHANGES.** Blocking: B1 the `kern.hv_support` store can't be in
  `start()` (Lilu hands out the patcher only via `onPatcherLoad`, finalised at `PE_initialize_console(kPEEnableScreen)`,
  callbacks in a thread call); B2 isolation invariants missing (double fetch of the shared RW/XSAVE areas, XCR0 validity
  + XSETBV intercept, CLGI/STGI order, forced #DB/#AC, default-deny control area, RDPRU); B3 downgrade ordering
  (store `inGuestCpu` then re-read `tlbGen` with a full fence; fresh ASID on migration; map-over = downgrade; flush on
  `set_addrspace`). Should-fix S1–S10 (wired-memory bound + pin-on-first-NPF, run_until/preemption timer emulation,
  probe gates on every CPUID bit used, DR6/DR7 + per-thread XCR0 restore, suspend/resume registries, never release
  traps, §3.2 hardening, test-plan rows, O4/O9 gate T5/T6 + V_TPR vs TPR shadow, unsupported claims). **Rulings:**
  §3.1 = parity path (conditions: T1 every candidate, no start()-time stealing, strict probe); §3.2 = not a workaround,
  "platform enablement", accepted only if the store is argued before the first reader, no wait in `start()`, S7 and
  fail-closed-to-D in place; otherwise A1 ships D and escalates.
- **Evidence gathered for B1/S7 (20:0x–20:2xZ, bench read-only):** 25G241 kernel: the only caller of
  `PE_initialize_console` is `IOPlatformExpert::setConsoleInfo`; IOPCIFamily (KDK binary) `IOPCIConfigurator::configure`
  calls `setConsoleInfo(0, 7)` before and `setConsoleInfo(NULL, 6 = kPEEnableScreen)` after the boot PCI configuration,
  so Lilu finalises and queues its patcher thread call before any PCI device (the NVMe root) exists. Bench boot log:
  PCI config end 48.368 → boot-uuid-media/BSD root 48.418 (+50 ms) → launchd 48.852 (+484 ms) → remoted 49.363
  (+995 ms). **First reader: `remoted`** (KeepAlive daemon) reads `kern.hv_support` once per process
  (`dispatch_once`) to decide on its "virtualmachine device". No kext in the 25G241 KDK (886 binaries) imports
  `_hv_get_support`/`_hv_support_available`; only AppleHV imports `_hv_set_traps`. `proc_find` is unsafe before
  `procinit` (zeroed smr hash), so no proc-based guard.
- **ADR-0004 revision: a fork of this Lead is running** (claude-opus-5-5). It edits only ADR-0004, A0c (closes open
  item 3 with remoted) and the F-0002 reference, and commits them alone. I also sent it the CPUID facts below for S3.
  Next: read its commit, start a **fresh Fable re-check** (brief + `review1` findings saved in the scratchpad as
  `adr0004-review1.md`; copy them into the brief if the scratchpad is gone), then push + draft PR (docs + cpuidump).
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

