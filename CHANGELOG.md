# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/). Release stages: research → alpha → beta → stable.

## [Unreleased]
### Added (phase 2: B1 idle states, in progress; not in any release yet)
- The host-tested core of B1 (ADR-0002):
  - a reader for the firmware's `_CST` idle-state list that keeps only the states this CPU can enter (no ARAT: C1
    only; MWAIT unusable: C1 by HLT);
  - a FADT reader for the bus-master check of C3, which refuses firmware that expects an SMI handshake (CST_CNT);
  - the choice of idle state on each idle entry, from the time to the next timer, the drivers' latency limits and a
    small per-CPU predictor of early wake-ups.
  - 49 new host tests (86 in all).
- The fail-closed build check for B1: the five kernel functions B1 relies on are matched against SHA-256 digests of
  their shapes (relocatable fields masked), generated from the 25G241 KDK kernel by `tools/kshape/gen_pins.py`. The
  repository holds digests and offsets only, no Apple code. `make shapes-check` re-derives them. The same helper
  checks the section bounds for ADR-0004.
- The kernel's PM table layouts, checked at compile time against the KDK's debug information, and the join of the
  CPUs to the firmware's processor devices by `_UID`. 37 new host tests (123 in all).
- The host-tested registration gate for B1: every check of ADR-0002 §5.2–§5.3 in order over an abstract platform, so
  that any failure leaves the kernel's `hlt` idle with exactly one stated reason; a compile-time dry-run variant for
  the first test boot that never registers; the per-CPU idle data laid out one cache line apart; and the drivers'
  latency limits stored as one atomic value each. A reverse-engineering note on the kernel's PM interface confirms
  the design. 58 new host tests (181 in all).
- The idle-state PlugIn itself, `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext` (bundle
  `com.ryzentosh.cpu.pm`, kernel interfaces only, no Lilu or VirtualSMC): it waits on its own thread for the CPU and
  ACPI devices, runs the gate, and registers the kernel's idle hook, or refuses with one logged reason and leaves the
  kernel's `hlt` idle. The idle hook enters C1 by MWAIT or HLT and the deeper states by the firmware's I/O ports,
  holds back from C3 while bus masters are active, and honours the drivers' latency limits. ioreg shows the gate's
  report and, when read, the per-CPU usage of each state; `sysctl machdep.ryzentosh.cpu.cstate` shows the totals. The
  PM1 registers are logged once, read-only. Built and link-checked on the bench; not booted yet (the first boot is the
  dry run). 7 new host tests (188 in all).
- B1's test builds and build audit: `make audit` checks that the idle hook calls only `cpu_number` and
  `mach_absolute_time`, and that the latency setters call nothing and take no lock, allocation or stack guard.
  `make c0` builds the dry run that checks everything and registers nothing; `make c7-pmkextregister`,
  `c7-pmcpucontrol` and `c7-setpop` build one deliberately wrong kernel check each, to prove the PlugIn fails closed.
  Each test build is marked in the PM PlugIn's short version string (e.g. 0.1.0-c0). 1 new host test (189 in all).
- B1 review fixes: a CPU whose firmware lists no usable C1 now gets the kernel's own HLT as its shallowest state, so
  the idle hook never falls back to C2 or C3 when a driver's latency limit or active bus masters rule them out; the
  idle data is published at one tested point before the kernel can reach the latency setters; a machine without CPU
  devices is refused with the right reason; `make audit` also rejects vector registers and any `sti` not followed by
  `hlt; cli` in the idle hook; the sensor kext links only the code it uses. 10 new host tests (199 in all).
- `make audit` also rejects MMX, x87, AVX-512 mask and flags-restoring instructions in the idle hook, with a hand-run
  self-test of crafted objects (`tools/kext/audit-selftest.sh`); 2 more host tests for the C1 rule (201 in all).
- B1's predictor of early wake-ups is replaced: each CPU now keeps a small miss counter per idle state and judges
  every state it could have entered on each wake, so one early wake-up no longer keeps a CPU out of C3 for minutes
  (the bench's idle-power check failed on this). ioreg shows per CPU why idle entries went shallower (the timer
  budget, a driver's latency limit, the predictor, active bus masters), and the gate report records when the worker
  started and when registration completed. 4 new host tests (205 in all).
- B1 enters its shallowest idle state with the kernel's own `hlt` instead of the firmware's MWAIT C1, which on this
  board kept the package about 5 W above plain `hlt` idle (the owner's decision after the second bench run; ADR-0002
  revision 5). The deeper states are unchanged. A test build with the same behaviour idled at the `hlt` level (28.4 W
  against 28.2 W, C3 77% of idle time): no saving on this board, but no cost. The idle hook's per-entry choice is now one tested model
  function, and a state skipped twice in one entry is counted once. The test-only `c1halt` build is removed. 6 new
  host tests and one split in two (212 in all).
- Two bench tools for B1's checks, both user space (`make pcheck`): `tools/pcheck/timerlat` (timer lateness p50/p99/max
  at 1, 2, 5 and 10 ms, for C8) and `tools/pcheck/wakeload` (wake-heavy throughput, 1 ms timer loops on 24 threads,
  run next to `b0-measure.sh`, for C10).

### Documentation (phase 2 design)
- ADR-0004 (proposed, revision 4, approved by the Fable review with its fixes applied): Hypervisor.framework on AMD
  SVM, a `RyzentoshCPUHV` PlugIn on Apple's `hv_set_traps`/`hv_set_callbacks` path that holds AppleHV's match category
  and, from its own `start()`, publishes `kern.hv_support` at the address Apple's exported `hv_get_support()` reads
  (no Lilu), only before the root volume is mounted. Its code will start from amdhv (MIT, a rewrite of RyzenHV), after
  a licence audit. RE notes A0b (AppleHV callbacks, contexts, symbols) and A0c (Virtualization.framework's
  `kern.hv_support` check, remoted as its first reader). A research note on two other AMD-V backends, AMDVirt and
  amdhv (MIT, read only).
- ADR-0002 (draft, waits for bridge 0008): CPU idle states through `pmKextRegister`, choosing from the firmware's
  `_CST` and honouring drivers' latency limits.
- ADR-0002 revision 2:
  - When the CPU object has no `_CST`, it is read from the firmware's ACPI0007 processor device whose `_UID` matches
    the CPU's `processor-id`. With no usable `_CST` anywhere, nothing is registered.
  - Records the BIOS 4005 facts: C1 FFH MWAIT, C2 and C3 SystemIO 0x414/0x415, 1/18/350 µs.
  - No P_BLK path and no SSDT change.
- ADR-0002 revision 3 (the Fable re-check approved it with nits, which are applied):
  - The idle tables are keyed by xnu's CPU number (the provider's `processor-number`) and checked against each CPU's
    APIC ID. AppleACPICPU's `IOCPUNumber` is only its start order.
  - `pmDispatch` is read by decoding the exported `pmCPUControl`, without Lilu. Registration fails closed: on a
    code-shape mismatch (for example a new macOS build) or any failed check, the kernel's `hlt` idle stays and one
    fault line is logged. Test C7 covers it.
  - The CPU and ACPI device lists are joined only after those devices have finished matching, so the result doesn't
    depend on the order in which they appear. Nothing else in the machine is waited for.
  - The idle PlugIn stays loaded for the whole boot.
  - Type-3 states use the FADT's PM1 status port for the bus-master check. BM_RLD is not written.
  - The missing timer-deadline and real-time hooks are recorded as a parity gap, measured by a new timer-lateness test
    (C8) and closed in a follow-up step (B1.1).
  - New tests: gate refusals, the FADT reader, a build audit of the idle path, a dry-run candidate (C0), a panic in
    C3, audio and wake-heavy load, and numeric pass marks for idle power and residency.
  - PHASE2-PLAN's B1 bullet now matches the ADR.
- ADR-0002 §12 records the implementation decisions (hashed shapes, two extra decode checks, the H4 device name).
- ADR-0004 adds a speed test (T15, against Linux KVM on the same machine) and user reports from r/Ryzentosh. On AMD,
  Parallels needs AMFI off, which breaks DRM, and the native path avoids that.
- FINDINGS F-0003 corrected: what trulyspinach's power-management kext writes (HWCR bit 30 at start, bit 25 only from
  its boost switch) and that none of its idle variants is enabled in its checked-in build.
- ADR-0004 revision 5:
  - Finding `kern.hv_support`'s variable through Apple's `hv_get_support()` is now recorded as a deviation from the
    phase 2 plan's first wording, with the reasons (§3.2.2).
  - The publish fails closed: on a code-shape or address-bounds mismatch, for example on a new macOS build, nothing is
    written, `kern.hv_support` stays 0, one fault line is logged, and the rest of the kext keeps working. Test T16
    covers it. The value is also read back through the sysctl itself.
  - Pinned guest memory is now checked against xnu's own global wire limit (`vm.global_user_wire_limit`) instead of a
    budget of the backend's own.
  - The TSA mitigation (VERW before guest entry) now depends on the CPU's microcode patch level, because Zen 3 and
    Zen 4 never report the VERW_CLEAR bit.
  - PHASE2-PLAN's A1 bullet now matches the ADR.
  - QEMU doesn't read `kern.hv_support`. UTM reads it through Virtualization.framework (its new-VM wizard), so VZ
    guests, Docker Desktop and UTM need it.
  - No named client needs the in-kernel APIC or VMCS shadowing (A2). A2 is still owed under the parity rule. It
    lands in phase 2, last in track A, and A1 may ship first.
- PHASE2-PLAN: the SMU mailbox addresses are confirmed by four code bases, and SMN access goes through the 0x60/0x64
  pair, as on Linux.
- PROVENANCE: the planned amdhv row lists every contributor from the full history. The repository LICENSE covers
  all of them, so no upstream issue is opened.
- FINDINGS F-0004: the ~112 W all-core ceiling is the 7900X3D's stock voltage cap, so macOS isn't missing a power
  limit.

### Added
- **RyzentoshCPU.kext v0.1** (ADR-0001), AMD family 19h: CPU die temperature (`TCXc`, sp78, from Tctl, as on
  MacPro7,1) and package power (`PCPT`, spa5, from RAPL, as on iMacPro1,1) served through VirtualSMC without a polling
  thread; replaces SMCProcessorAMD. Unreadable temperature reports Apple's "can't be read" code (0x8000); power with no
  window yet is an SMC read error. The keys are submitted after the first power window; the power window restarts after
  every sleep (detected from the clocks, no notification).
- `RyzentoshCPUMCEBlock.kext` PlugIn (kernel KPIs only): holds the `AppleIntelMCEInterruptController` match category
  on AMD so AppleIntelMCEReporter never attaches, with or without `board-id`; replaces AppleMCEReporterDisabler.
- The release zip carries the BSD-3-Clause texts of the vendored SDK headers.
- Host unit tests for all decoding, the power meter and the SMC encodings; `make kext symbols kclink analyze package`.
- Vendored Lilu 1.7.2 and VirtualSMC 1.3.8 SDK headers (BSD-3-Clause), see PROVENANCE.md.

### Removed (compared with the kexts it replaces)
- SMCProcessorAMD's invented frequency keys (`FCPE`, `FCxE`) and its Tctl copies under proximity/other keys
  (`TC0P`, `TC0E`, …). No real Mac has an SMC frequency key; see ADR-0001 §2.

### Changed
- Scope set to one kext, **RyzentoshCPU.kext**, per the owner's layout decision (2026-11-27). It absorbs SMCProcessorAMD (as VirtualSMC CPU sensor keys), AppleMCEReporterDisabler (as the AppleMCEReporter-blocking personality) and the AMD-V backend for Hypervisor.framework (starting from RyzenHV, MIT). The AMD_Vanilla kernel patches stay in config.plist until this kext can replace some of them.
- README, BRIEF and CLAUDE.md scope lines updated to match.

### Added
- Repository created from the Ryzentosh skeleton (2026-11-27).
