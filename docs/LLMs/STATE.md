# STATE: Ryzentosh-CPU

Updated: 2026-12-13 (A1 milestone M2b in progress, slice 2e, by the Developer claude-opus-5-5), branch `feat/92-amdv-hv-backend`
(issue ownback/Ryzentosh#92, the A1 PR: CPU#14, https://github.com/ownback/Ryzentosh-CPU/pull/14, draft).

## 2026-12-09 — Workflow policy sync

- Instruction files now follow the central ADR-0007 workflow: this component thread is led by a Project Architect; implementation, testing, and independent review are delegated as scoped roles.
- Human issues stay in this component repository. AI-discovered cross-project issues are tracked in `ownback/Ryzentosh` and target this component.
- Driver plans requiring Apple behavior/interface knowledge need a reverse-engineering report before planning; fresh PR threads use concise handoffs.
- No product code, issue, PR, or hardware state was changed in this policy sync. Earlier state below is preserved as the component status snapshot.

## Phase
**Phase 2, A1 under way: the AMD-V backend for Hypervisor.framework** (ownback/Ryzentosh#92, branch
`feat/92-amdv-hv-backend`, PR CPU#14, one PR in milestones M0–M3).
- **B1 is done.** CPU#10 merged on 2026-12-12 (9ab1fe6) after the candidate boot and the owner's sleep/wake test.
  The A1 gate ("A1 code only after B1 has passed its candidate boot") is met.
- **M0 (this PR so far):**
  - **N1.** The `machdep.ryzentosh` and `.cpu` sysctl parents moved into the main kext. The new `RyzentoshCPUSysctl`
    service on IOResources owns them, and the main kext now links `com.apple.kpi.bsd`. The PM PlugIn finds `.cpu`
    at run time through a first-publish notification and `callPlatformFunction`. If the parents are absent it logs
    one line and registers nothing. B1's `cstate` OIDs are unchanged. INTERFACES.md (sysctl) has the details.
  - **Docs.** The ADR-0004 revision 6 draft (O-item table, corrections, A1 decisions, open items O19–O24) and the
    PHASE2-PLAN A1 amendment (MSI delivery moves to A2).
  - **Checks.** `make test` passes: 212 tests on the Dell. `tools/ci.sh` passes on the bench dev install
    (2026-12-13, an rsync clone in `/tmp`, removed afterwards). `symbols` and `kclink` were not run for M0.
  - **License-auditor pass on amdhv: done** (CPU#14): copy allowed with conditions, recorded in ADR-0004 §6.
    kclink feasibility is still open (O24). No amdhv code is copied yet.
- **M1a (this PR, now):**
  - **Docs.** ADR-0004 revision 6 takes in the PR-stage RE (O11, O20, O21 and O22 answered), the audit's
    conditions, and the Architect's decisions D1–D5 (§12, "M1a"). ADR-0002 item 23 and §5.1 now name the main
    kext as the owner of the sysctl parents. A0 Q1 now gives thread traps 3, 4 and 10 by MSR index.
  - **Tests first for M1's pure logic.** `src/model/HvProbe.*`, `HvSupportPublish.*`, `HvTraps.*` and
    `HvStart.*` (with `HvLog.h`) declare the interfaces, with deliberately wrong stub bodies. The new tests in
    `tests/host/test_hv*.cpp` **fail on purpose until M1b implements them**, so `make test` (and so `tools/ci.sh`)
    is red on this branch in between. `make test` on the Dell: 273 tests; the 212 earlier ones pass, and the 61 new
    ones fail against the stubs. The match-category hold has no pure logic; M1b's plist check covers it.
- **M1b (this PR, now):** the Architect's [rulings](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676485738) on M1a applied (ADR-0004 §12 "M1b").
  - **The `RyzentoshCPUHV` PlugIn** (`src/hv/`, `com.ryzentosh.cpu.hv`) holds the AppleHV category (IOResources,
    `IOProbeScore` 1000). It runs the §4.2 probe gates, and `start()` follows §4.2's order through `hvStart`. It
    registers the callbacks, the clock commpage, `kern.hv` and `kern.hv.clock.*`, the properties, and the 14 + 14
    stub traps (`vm_create` answers HV_ERROR). The unload gate is a runtime one (ruling 4).
  - **The §3.2 publish** runs from a thread call (ruling 5), only in `make hv-publish` and the T16 builds
    `hv-t16a-shape`, `hv-t16b-bounds` and `hv-t16c-guard`. The production build never publishes.
  - **Tests.** `make test` on the Dell: 274 tests pass (clang++ and g++), the 61 M1a tests included. Test edits are
    limited to rulings 5 and 6, and add one new test.
  - **Bench** (a `/tmp` clone, removed afterwards): `make kext`, `analyze`, `symbols` (with the AppleHV plist
    comparison), `kclink` (full, mceblock-alone, pm-alone, hv-alone; every `hv_*` import nonzero) and every named
    variant pass. No kext was loaded.
  - **Expected-missing at the M1 boot until M2:** `kern.hv.vmx_*`, VM creation, the policy and kdebug codes
    (ADR-0004 §12 "M1b").
- **M2b (this PR, now): the M2 core, in the brief's item order.** Done so far:
  - **Item 1, the model:** every M2a stub implemented, plus `src/model/HvMitigations` (O26, RE 2 item 6), all in
    `HV_MODEL`. RE 2's facts: MSR index traps by state (`hvMsrManage`, `hvMsrSetAccess`, the 154-entry index table,
    AMD's `msr_all_ids`), the PIO rules (ANY_SIZE skips size and value, only a plain OUT is offered, the full RAX),
    `hv_vm_protect`/`unmap` plans and MAXPROT, guest-memory cuts/merges, the mitigation words. `make test`: 381
    tests, 0 failed now (77 M2a tests pass unchanged but one comment; 27 tests added for RE 2, the VMCB and
    the native-MSR rule).
  - **Item 2, slice a:** the assembler rule, `src/hv/HvSvmRun.S`, `src/model/HvVmcb.h` and `src/hv/HvSvmCpu`
    (refcounted EFER.SVME/VM_HSAVE_PA, the per-VMRUN ensure, the sleep epoch), from amdhv 627b9f1, and
    `test_hvvmcb`. Not called yet. Bench: kext, analyze, symbols, kclink green (HV 310 imports, none at 0).
  - **Found for slice c (guest memory, O17):** `mach_vm_remap`, `vm_map_create`, `vm_fault`,
    `mach_vm_wire_level_monitor`, `vm_page_wire_count` and `thread_set_no_smt` are in com.apple.kpi.private;
    `get_task_map`, `vm_map_wire`/`unwire`, `vm_protect`, `vm_map_deallocate`, `pmap_find_phys` and
    `mach_make_memory_entry_64` in com.apple.kpi.unsupported (KDK symbol sets, 25G241).
    `pmap_create`/`_options` are in no set, and AppleHV's guest map uses `hv_ept_pmap_create` (EPT format, not an
    NPT): a guest vm_map without a usable pmap is an open RE/Architect item; the fallback is pinning from the task
    range (an O17 deviation). For item 3: `sandbox_proc_has_sandbox` comes from `com.apple.security.sandbox`
    (Sandbox.kext, which AppleHV declares), not a kpi set; `cs_identity_get`, `csproc_get_teamid`, `cs_valid`,
    `csproc_hardened_runtime`, `proc_sdk` in com.apple.kpi.private; kclink proof still owed.
  - **Native-MSR switch rule** (Architect, security review): `hvMsrNativeSwitch`/`hvMsrManualSwapList` in the model,
    the per-MSR table in ADR-0004 §4.10; TSC_AUX stays native-capable and is swapped by hand around VMRUN.
  - **Rulings 3 and 4 (M2b checkpoint) in the model:** AMD-only instructions raise #UD, VMCALL is exit 18 through a
    #UD intercept (`hvUdAction`); the binding table is dynamic and merges (`kHvMaxBindings` 2^18, then
    HV_NO_RESOURCES). RE 2: a NULL thread target in traps 3/4/10 answers HV_NO_DEVICE.
  - **Item 2, slice b** (3b443bd, 431898c): `src/model/HvVcpuIf` (the layout, the 0x118 info block, the 17 capability
    words from B9 minus the unimplemented bits, the 149-slot table re-derived from AppleHV) and `src/hv/HvCore`:
    VM/vCPU objects, the regions and the read-only commpage mapped into the task, spaces, thread traps 7/8/9/11/12,
    the kick mask, the callbacks (thread_destroy, task_destroy, volatile_state, suspend/resume). vm_create fails closed
    without a TSC frequency.
  - **Item 2, slice c** (4ab6884, ba3a0a7, 7af077e): `src/model/HvNpt` (NPT entries, the flush rule, per-CPU ASIDs)
    and `src/hv/HvMem`: map/unmap/protect through the model, one NPT per space. Pinning (the 2b/2c rulings): a fault
    on a page no chunk owns pins a chunk (the 64 KiB GPA-aligned window clipped to the binding and to the unowned run,
    `hvPinWindow`) with one IOMemoryDescriptor after `mach_vm_wire_level_monitor(pages in the chunk)`; only the
    faulting 4 KiB page enters the NPT; a chunk the task can't wire whole is retried as the page. Unmap, protect and
    destroy release every chunk they meet, whole: clear its leaves, bump the generation, `mp_cpus_call(SYNC = 0,
    checked in the KDK)` the VM's guest CPUs (only when a leaf was entered), then release; its still-bound pages
    refault. No object capture (no KPI pins from a memory entry): an O17 deviation.
  - **The 2b/2c security fix** (a028c72): space_create and vcpu_create reserve the id (`hvSpaceReserve`; the vCPU
    slot bit), build privately, copy the id out, and only then publish under the lock (or destroy the unpublished
    object). Audit: vm_create already copied out before publishing; notifier add (task traps 8/9) gets the same rule
    in 2e. c7e5b2c makes `make analyze` green again (red since 3b443bd: `commpageDescriptor` is +0).
  - **Item 2, slice d1** (model only): `src/model/HvSvmControls`, the default-deny VMCB intercepts (§4.9) from the
    client's VMX controls, with a randomized test that no client input removes the always-on set.
    `make test` 415 tests; bench kext/analyze/symbols/kclink green, HV 339 imports, none at 0.
  - **Item 2, slice d** (3d1092a, f6ab791, and the 2d4 commit): d1 rest in the model (`HvVmcsState`: the
    guest-state slots <-> VMCB with EFER.SVME/CR4.VMXE hidden, event injection, exit info into slots 81-91;
    `HvFpu`: the XRSTOR-image validator; `HvDeadline`: preemption timer/deadline -> exit 52; `hvTranslateExit` fills
    instruction length, interruption info, error code, #PF linear). d2 `src/hv/HvObjects.h`, `src/hv/HvSvmVcpu`:
    per-vCPU VMCB, host save area, MSRPM, FP areas, thread_call, allocated before publish. d3 the run loop behind
    thread traps 0/1 (prepare -> VMCB -> interrupts-off VMRUN window with XCR0/PKRU/DR/TSC_AUX/SPEC_CTRL swaps,
    FLUSH_CMD under mitigation 0x01, RSB fill -> exit handling -> publish of every slot, the register file and the FP
    image). d4 `src/model/HvGuestWalk` (the guest's linear -> GPA walk, all paging modes, `test_hvwalk`) and
    `memRead` (pinned memory only): a #UD outside event delivery fetches the bytes at RIP, VMCALL is exit 18 (length
    3, RIP unchanged) before the client's bitmap, anything else exit 0 vector 6 or injected. New imports (KDK sets,
    25G241): `hv_ast_pending`, `mp_cpus_kick` (KDK disassembly: KICK IPI, no wait), `hv_get_volatile_state`
    (private); `thread_call_*`, `mach_absolute_time` (mach); `ml_set_interrupts_enabled` (libkern); `cpu_number`
    (unsupported); `IOMallocAligned`/`IOFreeAligned` (iokit). `make test` 451 tests; bench kext/analyze/symbols/kclink
    green, HV 351 imports, none at 0.
  - **EFI candidate:** a vCPU can run from f6ab791 (traps 0/1 enter the guest), but the first candidate is aa78be0
    (f6ab791 lacks the DR7 disarm before the guest DR0-3 load and injects #UD for VMCALL). Not hardware-tested.
    **Smoke tests only, not a VZ boot:** before the 2e MSR commit every MSR is intercepted and the MSR value
    transport is missing, so LSTAR, STAR, CSTAR, SFMASK and KERNEL_GS_BASE never reach the VMCB (no 64-bit guest using
    SYSCALL works under VZ or QEMU), and the TSC-relative option is ignored until the 2e TSC commit. The 2e head
    is the first build with both; it is not hardware-tested either.
  - **2d decisions for the Architect:** a dirty control outside the advertised caps, or an invalid FP image, makes
    the run answer HV_ERROR; MISC no longer advertises HLT activity, so activity != 0 is entry failure 0x80000021; a
    kick, AST or passed deadline before VMRUN synthesizes exit 1/52 without entering; NMI-window exiting is an
    approximation (exit 8 at entry when not blocked; the ADR §4.8 single-step steps 3-4 remain); NPT, NRIP and XSAVE
    are required (`vm_create` answers HV_ERROR without them); an FP image change is detected by comparison with the
    kernel copy, not by pending flag 0x80; DRs, TPR and XCR0 are always taken from the register file; host NMI exits
    are handled like INTR; the timer is armed from the run trap; all MSRs are intercepted until 2e (VZ needs trap 10).
  - **Item 2, slice e, PIO** (75c2128): task traps 8/9 copy in the 0x24-byte block (`hvDecodePioBlock`) and add
    or remove it in a per-VM xnu notifier group (allocated with the VM before it is published, freed at teardown); the
    run loop fires a plain OUT (`hvSvmIoDecode`, `hvPioNotifierEligible`) with the full RAX, KERN_SUCCESS advances
    RIP, anything else is exit 30. Prototypes and `hv_ion_t` (0x20 bytes) from the KDK's DWARF; xnu's add/remove
    failure answers HV_ERROR (design). New imports: `hv_io_notifier_grp_{alloc,free,add,remove,fire}`
    (com.apple.kpi.private). `make test` 452 tests; bench green, HV 356 imports, none at 0, 14 hv_* all nonzero.
  - **Item 2, slice e, TPR threshold:** with the TPR shadow and a non-zero threshold the CR8 write intercept
    (HvSvmControls) is emulated: the TPR takes the class, RIP advances, exit 43 when the class is below the threshold
    (`hvTprBelowThreshold`, `hvTprFromCr8`); the same check right after entry synthesizes exit 43 without entering,
    except with an event to inject (approximation: the guest enters first). `make test` 453 tests; bench green, HV 356
    imports, none at 0.
  - **Item 2, slice e, MSR traps and the value transport** (Architect ruling 1 on e49d8ef: derived from amdhv 627b9f1
    `core/Frontend.cpp`, its layout meanings evidence M, PROVENANCE.md). Thread traps 3/4/10 go to `svmMsrTrap`: the
    model's codes (`hvMsrManage`, `hvMsrSetAccess`; RE 2 items 1-2), then the index's MSRPM bits from its native access
    (`hvMsrNativeOf`, `hvMsrpmApply`). msr_all_ids comes from CPUID 7.0 EDX and 8000_0008 EBX (`hvMsrCpuFactsAmd`).
    The transport is `src/model/HvMsrCache`: the kernel holds indices 1..7 (STAR, LSTAR, CSTAR, SFMASK,
    KERNEL_GS_BASE, TSC_AUX, SPEC_CTRL); pending 0x4 takes every valid rw+0x7d0 value (rw+0xc50 bitmap) in index
    order; going to user space a managed index's value goes to its RO store-list entry (16 bytes {msr, value}, position
    byte at ro+0x58) with its valid bit cleared, every other held index's value to the cache with its valid bit set,
    so a read never misses. STAR..KERNEL_GS_BASE go into the VMCB save area (VMLOAD) and come back after VMSAVE;
    TSC_AUX and SPEC_CTRL (without V_SPEC_CTRL) through the hand swap list (`hvMsrManualSwapList` in `enterGuest`).
    `prepare` now takes the pending flags with an atomic exchange instead of discarding them. The layout constants'
    meanings are named in `HvVcpuIf.h` with `// evidence: amdhv 627b9f1 ... (M); AppleHV RE pending` and pinned in
    `test_hvvcpuif` (`hvvcpuif_msr_and_tsc_transport_pins`), so an RE correction is a constant + test change only.
    After this, LSTAR, STAR, CSTAR, SFMASK and KERNEL_GS_BASE reach the VMCB. `make test` 473 tests (the HvTsc model
    and its tests are in, unused until the TSC commit); bench `kext analyze symbols kclink` green, HV 356 imports,
    none at 0, 14 hv_* nonzero (no new import).
  - **Native-MSR audit (security finding in the e49d8ef handoff).** Every MSR a client can make native on AMD, and
    how its guest value is switched (`hvMsrNativeSwitch`, `hvMsrPassthrough`; HvMsr.h). Two model rules changed:
    TSC_AUX is swapped whatever RDTSCP's intercept (RDPID reads it too and SVM has no RDPID intercept), and DEBUGCTL
    is VMCB-switched under LBR virtualization and never native without it (a hand swap would run host code with the
    guest's BTF/LBR bits).

    | Index | MSR | Native access | Does VMRUN/#VMEXIT switch it? | How the guest value is kept |
    |---|---|---|---|---|
    | 1-4 | STAR, LSTAR, CSTAR, SFMASK | read, write | No | VMLOAD/VMSAVE in `HvSvmRun.S` (GIF clear): VMCB save area, from and to the held values |
    | 5 | KERNEL_GS_BASE | read, write | No | VMLOAD/VMSAVE, as above |
    | 6 | TSC_AUX | read, write | No | Hand swap on every entry, unconditional (RDTSCP, RDPID): host value saved, guest's loaded before VMRUN, read back and the host's restored right after |
    | 7 | SPEC_CTRL (CPUID-enumerated) | read, write | Yes with V_SPEC_CTRL (VMCB field; the hardware restores the host's) | VMCB field; hand swap without V_SPEC_CTRL |
    | 0x90 | TSC | read only (WRITE ignored, RE 2) | TSC_OFFSET applies to reads | Writes always exit to user space |
    | 0x91-0x93 | SYSENTER_CS/ESP/EIP | read, write | No | VMLOAD/VMSAVE; values through slots 55, 79, 80 |
    | 0x94-0x95 | FS_BASE, GS_BASE | read, write | No (VMRUN loads CS/SS/DS/ES only) | VMLOAD/VMSAVE; values through the segment-base slots |
    | 0x96 | DEBUGCTL | read only (trap 10 refuses WRITE) | Yes under LBR virtualization (VMCB DBGCTL) | VMCB, from slot 6; intercepted on a CPU without LBR virtualization |
    | 0x97 | ARCH_CAPABILITIES (if enumerated) | read | No state: read-only MSR | The host's capability word, as on a Mac |
    | 0x98, 0x99 | PRED_CMD, FLUSH_CMD (if enumerated) | write | No state: write-only commands | Nothing to switch |
    | - | EFER, PAT, everything else | never | - | Always intercepted (EFER and PAT in the VMCB) |

    Residual: TSC_AUX and the manual SPEC_CTRL are restored after `rcpu_hv_svm_vmrun` returns, i.e. after STGI with
    IF still 0, so an NMI handler between STGI and the restore sees the guest's values (a few instructions; moving the
    restore before STGI needs an `HvSvmRun.S` change). FS/GS bases from the slot cache reach VMLOAD without a canonical
    check (pre-existing, outside 2e).
  - **2e MSR decisions (OPEN, Architect; AppleHV RE pending):**
    - A client MSR value WRMSR or VMLOAD could #GP on with GIF clear (LSTAR/CSTAR/KERNEL_GS_BASE non-canonical at 48
      bits, or 57 with LA57; TSC_AUX or SFMASK above 32 bits; SPEC_CTRL bits the CPU lacks) fails the run's entry as
      VMX does for its MSR-load list: exit 0x80000022, qualification = the framework MSR index, the values before it
      taken. amdhv stores any value (it masks TSC_AUX to 32 bits).
    - Thread trap 7's argument for an MSR cache miss is not recorded (amdhv's trap 7 refuses anything >= 93): the
      cache is kept valid for every unmanaged held index instead, so the framework never asks.
    - Store-list positions are assigned lowest-free and kept until trap 4 (amdhv never reuses a position, which with
      trap 4 lowering the count would walk past 0xFD); AppleHV's compaction on trap 4 is not recorded.
  - **Item 2, slice e, TSC** (Architect ruling 1 on e49d8ef: derived from amdhv 627b9f1 `svm/TscOffset.hpp` and
    `core/Frontend.cpp` `tVmSyncTsc`/`vcpuRun`, evidence M; PROVENANCE.md). `src/model/HvTsc`: each vCPU keeps a
    relative value r, guest TSC = hv_tsc_clock() + r, and the VMCB TSC_OFFSET = (tsc_clock_last - tsc_base) + r is
    recomputed from the clock commpage (`clockRead`, the A0 Q4 seqlock) in the interrupts-off window before every
    VMRUN. The run takes, in amdhv's order (`hvTscChoose`): a vm_sync_tsc the vCPU doesn't hold yet, else a
    set_tsc_relative request (pending 0x100, rw+0xc78 read once), else the VM's zero point. Task trap 7 (vm_sync_tsc,
    argument = the TSC every vCPU reads now) publishes r = tsc - hv_tsc_clock() in a per-VM sequence cell with a
    generation; every vCPU takes it at its next entry, including one looping in the kernel (no kick, no
    `mp_rendezvous_no_intrs`: the host TSCs are invariant and synchronized). Slot 92 and rw+0xc70 now carry the
    offset of the last entry, rw+0xc68 the guest TSC right after the last #VMEXIT. Resume: nothing is walked; the
    commpage already hides the sleep (suspend: last += rdtsc - base; resume: base = rdtsc), so every guest TSC
    continues from its suspend value at its next entry, as addendum O10 records for AppleHV (whose vm+0x2a0 / vcpu+0x188
    bookkeeping this doesn't mirror). amdhv's host-TSC-loss fold and its flags-after-sync (a write into the client's
    flags word from another thread) are not taken. `make test` 473 tests; bench `kext analyze symbols kclink` green, HV
    356 imports, none at 0 (no new import).
  - **2e TSC decisions (OPEN, Architect; AppleHV RE pending):**
    - The default zero point: with neither a sync nor a relative request the guest TSC is 0 at the VM's first run
      (addendum O10, M/H: the shared snapshot at the first entry, guest TSC = base - snapshot; the initial base isn't
      recorded, 0 assumed). amdhv starts at offset 0 (the host TSC) instead. VZ (set_tsc_relative) and QEMU
      (vm_sync_tsc) don't use the default.
    - rw+0xc68 = the guest TSC at the last exit and rw+0xc70 = the offset: amdhv doesn't write either; the meaning is
      design over A0 Q5's "TSC at the last exit, TSC offset".
    - A sync published while a run is in progress reaches a vCPU in guest mode at its next #VMEXIT, not at once.
    - A relative request captured in the same run as a not-yet-held sync is dropped (the sync wins; amdhv the same).
  - **TPR decision for the Architect:** per Intel SDM §26.2.1.1, with the TPR shadow on and neither "virtualize APIC
    accesses" nor "virtual-interrupt delivery", threshold bits 31:4 must be 0 and threshold[3:0] > VTPR[7:4] is a
    VM-entry check failure, not exit 43 after entry (§26.7.7 needs APIC-access virtualization). b0af40a synthesizes
    exit 43 at entry and ignores bits 31:4. VZ uses threshold 0, so nothing it does is affected.
  - **Paused here (owner's tool migration, 2026-12-13):** 2e steps 1 (MSR traps + transport, ae1cbd9), 2 (TSC_AUX and
    the native-MSR audit, ae1cbd9) and 3 (TSC, the commit after it) are done, host-green and bench-green; no test fails
    on purpose. Next: the Architect's calls on the 2e OPEN items above, then item 3.
  - **Remaining:** slice 2e is done (pending the parallel AppleHV RE pass: a difference in the 2e layout is a constant +
    test change in `HvVcpuIf.h` / `test_hvvcpuif`). Items 3-8: client policy and limits, mitigation sysctls and vm_create flag
    bits, production publishing `kern.hv_support`, HV os_log, `tools/hvcheck`, docs (ADR, INTERFACES.md,
    PROVENANCE.md). The production build still publishes nothing.
- **M2a: the M1 review's findings and the M2 core's tests, written first.**
  - **F1-F7** (ADR-0004 §12 "M2a"): thread trap 13 with no vCPU answers HV_NO_DEVICE; the Makefile refuses a
    publishing HV PlugIn under the production version and `package` with `VARIANT`, and `tools/ci.sh` builds the
    four HV variants; the unload gate goes through the tested `hvUnloadAllowed(HvTrapsGate)`; `start()` runs once per
    boot (`hvStartOnce`); TESTPLAN and §4.2 notes; O26 (the mitigation default). F2 (`vm_create`'s policy) is M2b's.
    The adapter edits weren't compiled on the Dell (no macOS SDK).
  - **Tests first for the M2 core.** `src/model/HvClientPolicy`, `HvLimits`, `HvMsr`, `HvPio`, `HvMap`,
    `HvGuestMem`, `HvExit`, `HvXcr0`, `HvSvmEnable` and `HvTpr` declare the interfaces, with deliberately wrong stubs;
    `tests/host/test_hv{policy,msr,pio,map,mem,exit,xcr0,svm}.cpp` hold 77 tests that **fail on purpose until M2b**,
    so `make test` (and so `tools/ci.sh`) is red until then. The 277 other tests pass. Not in the kext yet
    (`HV_MODEL` unchanged).
  - **From amdhv 627b9f1** (licence-auditor conditions, PROVENANCE.md): `third_party/amdhv/LICENSE`, and three tests
    derived from amdhv's (`test_hvpio.cpp` with the PIO block fixed, `test_hvxcr0.cpp`, `test_hvmsr.cpp`).
- Next milestones:
  - **M2b:** the Architect's answers on M2a's open points, then the implementation against these tests, the policy in
    `vm_create`, the core in the adapter, `tools/hvcheck`; its boot runs T2 and T4.
  - **M1 boots** (the Architect picks the builds; T1 needs `hv-publish`, T16 its three builds): they prove the link
    at boot, T1, O8, O12 and T16.
  - **M2:** the core from amdhv 627b9f1, written tests first, plus `tools/hvcheck`. Its boot runs T2 and T4.
  - **M3:** VZ and Docker (T5, T6), T8 and T15 (each run ≤ 5 min), sleep where it can be reached, and the final
    ADR.

## B1 record (CPU#10, merged 2026-12-12, 9ab1fe6)
- **What shipped.** CPU idle states through `pmKextRegister`, in the PM PlugIn `RyzentoshCPUPM` (ADR-0002 revision
  5). State 0 is entered by HLT; C2 and C3 are `_CST` SystemIO states. 212 host tests.
- **Candidate boot** (rev-5 registering build):
  - C1, C2 and C7 pass. C2's mean was 28.44 W, with C3 at 69.0% of idle time.
  - C8 and C10 (wakeload) showed no difference against `hlt`.
  - The owner ran the sleep/wake test before the merge.
- **Where the detail lives.** The build hashes, review rounds, bench reports and per-part history are in CPU#10 (PR
  #10), TESTPLAN.md and ADR-0002 §11–§12.
- **Follow-ups:**
  - B1 leftovers (C3, C6, C9, the review and rev-5 nits): ownback/Ryzentosh#91.
  - The review's N1 is done in the A1 PR (above).
  - Shutdown stalls on the dev install: ownback/Ryzentosh#97.
  - Bridge 0008 is still pending; SMU reads are its Part C.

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
    cap). Its A2 and UTM wording was corrected by the delta re-check (CPU#9).
- **CPU#10** (9ab1fe6, 2026-12-12): B1, CPU idle states through `pmKextRegister` (ADR-0002 revision 5). Merged after
  the candidate boot (C1, C2, C7 pass) and the owner's sleep/wake test. The leftovers are in ownback/Ryzentosh#91.
- **CPU#9** (689f28e, 2026-12-08 03:02Z): ADR-0002 revision 3 and the ADR-0004 delta fixes.
  - Rev 2 got Fable REQUEST CHANGES: B1, key the tables by `processor-number`, not `IOCPUNumber` (the bench confirmed
    the mismatch); B2, register the callbacks before the identity gate; should-fix 1–10. Rev 3 answered all of them,
    and the re-check (claude-fable-5-2/high, on 22e799e) approved with nits, applied in fe448de. ADR-0002 §11 maps
    each finding to its section.
  - The delta re-check of the #17 edits (REQUEST CHANGES, wording only) is applied: A2 stays owed and comes last in
    track A, UTM reads `kern.hv_support` through VZ, amdhv has more contributors than nofendian17.
  - Orchestrator on the merge: the PM PlugIn links kpi.private only for `_mh_execute_header` (accepted, since delivery
    is by OC injection); C0 covers callbacks-only plus the table build.

## Orchestrator decisions (2026-12-08)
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

## Bench facts (read-only, 2026-12-08)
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
1. A1 (ownback/Ryzentosh#92, CPU#14): the M1 candidate boots (a tester, on bcc1907's builds), then M2b implements
   the M2 core against M2a's failing host tests. Ask the owner to power on the dev Mac at the first
   step that needs it. One EFI change at a time.
2. A2 (ownback/Ryzentosh#93) owns MSI delivery and `HV_VM_ACCEL_APIC`. B1 leftovers: #91. B2: #94. B3: #95. SMU
   single owner: #96.
3. Control plane follow-up: `upstreams.yaml:47` pins amdhv 923cb26, but the A1 base is 627b9f1 (ADR-0004 §3.3).

## Open questions
- Is SVM enabled in the BIOS (VM_CR.SVMDIS)? (bridge 0008)
- Is `pmDispatch` NULL at run time? Expected yes (`xcpm_mode` 0). B1 reads it by decoding `pmCPUControl` and refuses
  otherwise; C0 logs it.
- The bench FADT's PM1a status port (0x800 expected; ADR-0002 O9, C0).
- The bench's microcode patch level (decides mitigation A; bridge 0008 records it, the backend reads MSR 0x8B).
- ADR-0004 at revision 6 (§11):
  - runtime-only, for the M1 boot: O8 and O12;
  - still open: the rest of O11 (`sysctlbyname`'s KPI set) and O19–O24.
  - Answered: O4, O9, O10, O13, O14, O16 and O17.
- From v0.1: the kext's `os_log` lines don't show in `log show --last boot` (C0 and C7 read ioreg's `CStatesGate`
  as the authority).
- O4: the C001_0294/0296 decode needs the family 19h model 61h PPR (F-0005).
- Makefile: `CXX ?= clang++` never applies under GNU make (its built-in `CXX` is g++), so on Linux `make analyze`
  needs `CXX=clang++`. Harmless on macOS, where `make analyze` runs.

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
  switch; task_destroy also on exec; no call site of memory_pressure was found (ADR-0004 O20, open).
- `hv_support_available`, `hv_disable`, `pmDispatch`, `pmInitDone` are `(__DATA,__common)` externals in the kernel
  symtab (not exported). Bench `kern.uuid` = KDK kernel UUID 1291D44A-…
- xnu `pmCPU.c`: every `pmDispatch` field is NULL-checked; `MachineIdle` runs only once `pmInitDone`; entered with
  interrupts off; default path `sti; hlt; cli`.
- Bench CPUID (cpuidump, 2026-12-07): ARAT 1; MWAIT C1 only (deep states are `_CST` SystemIO); TSC-deadline 0;
  Fn8000_000A NASID 32768 with every SVM feature A1 needs; Fn8000_0021 VERW_CLEAR 0 (expected on Zen 4, C9),
  AutomaticIBRS 1, SRSO_NO 0.

## Bench access notes
- `ssh -o HostKeyAlias=10.0.0.64 -i ~/.ssh/ryzentosh_mac ryzentosh@100.116.172.65` (Tailscale). The Dell's
  `ryzentosh-mac` alias reaches **whichever macOS install is booted**. Check before acting:
  `diskutil info / | grep 'Volume Name'` ("Ryzentosh" is the dev install, "Macintosh HD" the daily one). Rounds B
  and C ran on the dev install.
- Build there in a throwaway clone under `/tmp` (rsync of the worktree without `build/` and `.git`), with
  `KDK=$HOME/Developer/KDKs/KDK_26.7.1_25G241.kdk` (not `/Library`). `shapes-check` needs the CLT's llvm tools:
  `PATH=$HOME/Developer/CommandLineTools/usr/bin:$PATH`. Remove the clone afterwards. `/usr/bin/log` (`log` is a zsh function there); zsh does not word-split `$VAR`. The bench clock
  shows local time; use `date -u`.
- Read-only plus running our tools as the user is approved; load runs ≤ 2 min; no sudo, kextload, reboots or writes
  outside /tmp without asking the Orchestrator; clean /tmp afterwards. Apple binaries stay in the Dell's gitignored
  `temp/`, findings quote symbols/offsets only, redact identity from ioreg/sysctl output.
- Sessions 2026-12-08: IOACPIPlane/AppleACPICPU, wire-limit sysctls, machdep.cpu reads; ~01:55Z the PRxx provider
  properties via `ioreg` (all read-only, no /tmp use).
- Sessions 2026-12-07 (this thread): ~19:30Z sysctl/ioreg reads (kern.uuid, ACPI plane); ~19:35–19:47Z A0c RE
  (shared cache, codesign, SDK headers; /tmp/a0c removed). Earlier thread: ~19:00Z, 19:07–19:17Z, ~19:40Z.

Models used this phase: claude-opus-5-5/max (Lead, design and ADR revisions), claude-opus-5-5/high
(reverse-engineer ×2: A0b, A0c; implementer for B1 parts 1–2), claude-haiku-5-5/medium (web-researcher),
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

