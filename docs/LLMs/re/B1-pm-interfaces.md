# B1: CPU PM interfaces on 25G241 (pmKextRegister, pmDispatch_t, machine_idle, leaf callees, OpenCore patch overlap)

- **Date:** 2026-12-12. Ryzentosh-CPU PR #10, B1 (ADR-0002 rev 3). Reverse-engineer, read-only.
- **Build:** macOS 26.7.1 (25G241); "Darwin Kernel Version 25.6.0, xnu-12377.161.15.700.19~2/RELEASE_X86_64", built
  2026-08-18.
- **KDK:** KDK_26.7.1_25G241. Kernel `System/Library/Kernels/kernel`; DWARF
  `System/Library/Kernels/kernel.dSYM/Contents/Resources/DWARF/kernel` (both KDK-relative).
- **Kernel LC_UUID:** `1291D44A-C0CD-3AC7-A9E4-CA2749B33959`. The dSYM UUID is identical.
- **Tools:** `llvm-objdump`, `llvm-nm`, `llvm-dwarfdump`, `llvm-otool`, `llvm-symbolizer` (Linux); in-memory
  `python3 -I` parsers (Mach-O, relocations, split-seg-info, masked patterns); `tools/kshape/gen_pins.py`. No rizin, no
  REA.
- **Rules:** no Apple bytes and no AMD_Vanilla bytes (that upstream has no license); only offsets, mnemonics and
  digests. Addresses are unslid KDK VAs. "+0xNN" is relative to the function's start.

## 1. Identity

| Fact | Value | Evidence | Conf. |
|---|---|---|---|
| Kernel LC_UUID | 1291D44A-C0CD-3AC7-A9E4-CA2749B33959 | `llvm-dwarfdump --uuid` on kernel and DWARF | high |
| dSYM | same UUID; version.plist xnu SourceVersion 12377161015700019 | same; plist | high |
| sha256 | kernel 7004ebc1…0a08; DWARF 96834fea…e819 | `sha256sum` | high |
| How the KDK is found | `Makefile` 112, 121–124: `KDK ?= /Library/Developer/KDKs/KDK_26.7.1_25G241.kdk`, `SHAPES_KERNEL ?= $(KDK)/System/Library/Kernels/kernel`, `SHAPES_DWARF ?= $(SHAPES_KERNEL).dSYM/Contents/Resources/DWARF/kernel`. `gen_pins.py` has no discovery of its own (`--kernel`/`--dwarf`) | read | high |
| Copy on this host | no KDK bundle (Linux); a copy of the KDK's `System/Library/Kernels` in the control plane's gitignored `<control-plane>/temp/cpu-re/Kernels/` | `ls` | high |
| Pins reproduce | `gen_pins.py … --out /dev/stdout` is byte-identical to `src/model/KernelPins25G241.h` at 9ea42e8; all five cross-checks pass | `diff` | high |
| Code section | `__TEXT,__text` 0xffffff8000202000 +0x8cf360, file 0x2000. **No `__TEXT_EXEC` in this kernel.** It has `LC_SEGMENT_SPLIT_INFO` v2 (165,629 kind-3 RIP-delta sites in `__text`) for kmutil's relink | Mach-O parse | high |
| Darwin version for OC Min/MaxKernel | 25.6.0 | version string | high |

Not established from the binary: the "25G241" string. The kernel embeds only the Darwin and xnu versions; the build rests
on the KDK name and the bench `kern.uuid` prefix `1291D44A` (ADR §3.1). Medium.

## 2. Registration: `pmKextRegister` (0xffffff80003efe50, DWARF [..efe50, ..f003d), 493 B)

- **Version** (high): `cmpl $0x66,%edi` at +0x04; `jne` → +0x1ab → `panic("Version mis-match between Kernel and CPU
  PM @%s:%d")`, line immediate 0x417, call at +0x1c0.
- **NULL callbacks** (high): `test %rdx` at +0x0d → the **same** panic (version-mismatch message).
- **Callbacks first, before any table check** (high): 27 × `leaq disp(%rip),%rax; movq %rax,off(%rdx)` at
  +0x16–+0x158. The highest store is +0xd0, so it writes exactly **0xd8 bytes** = DWARF `sizeof(pmCallBacks_t)`.
  `PmLayout.h`'s `PmCallbacks` is 0xd8 (static_assert), large enough.
- **Slots** (high; static names from `llvm-symbolizer` on the dSYM), +0x00 to +0xd0 in steps of 8:
  `setPop` (..eb900), `pmReSyncDeadlines`, **`pmInitComplete` (..f0080)**, **`pmGetLogicalCPU` (..ef640)**,
  `pmGetCore`, `pmGetDie`, `pmGetPackage`, `pmGetMyLogicalCPU` (..ef670), `pmGetMyCore`, `pmGetMyDie`,
  `pmGetMyPackage`, `pmGetPkgRoot`, `pmLockCPUTopology`, `pmCPUGetHibernate`, `pmLCPUtoProcessor`, `thread_bind`,
  `pmGetSavedRunCount`, `pmSendIPI`, `pmGetNanotimeInfo`, `pmThreadGetUrgency`, `pmTimerQueueMigrate`,
  `rtc_clock_adjust`, **`&topoParms` (+0xb0, a data pointer)**, `lapic_is_interrupt_pending`, `lapic_is_interrupting`,
  `lapic_interrupt_counts`, `lapic_disable_timer`.
- **NULL table** (high): `test %rsi` at +0x15f (0x..effaf) → `je` to `ret`. Nothing else happens.
- **With a table** (high):
  - `cmpq $0,_pmDispatch` (+0x164); non-zero → `panic("Attempt to re-register power management interface--AICPM
    present in xcpm mode? …")`, line 0x41c, call at +0x1e8.
  - Otherwise it stores the table (+0x16e).
  - If `earlyTopology` (`__DATA,__bss` 0x..eb9f14) == 1 and `table+0x00` is non-NULL, it calls `pmCPUStateInit` and
    clears the flag.
  - If `table+0xc0` (`pmIPIHandler`) is non-NULL, it stores it at 0x..eba3d8 (an inlined LAPIC PM-handler set).
  - `pmInitDone` is untouched.
- **Exports** (high; `llvm-nm` on `<control-plane>/temp/cpu-re/kpi/`): Unsupported has `_pmKextRegister`, `_pmCPUControl`,
  `_cpu_number`, `_ml_get_apicid`; Mach has `_mach_absolute_time`; nothing exports `_pmUnRegister`.

## 3. `pmDispatch_t` (DWARF: 0xe8 bytes, 29 pointers, 2 copies agree)

| Field | Off. | DWARF type | Kernel caller (25G241 binary) |
|---|---|---|---|
| `MachineIdle` | 0x10 | `uint64_t (*)(uint64_t)` (pmCPU.h: `maxIdleDuration`) | `machine_idle`, §4 |
| `pmCPUControl` | 0x40 | `int (*)(uint32_t, void *)` | `pmCPUControl` tail-jumps, or returns -1 |
| `setMaxBusDelay` | 0x58 | `void (*)(uint64_t)` | `ml_set_maxbusdelay` (..ef4f0), inlined into IOService `requireMaxCpuDelay` (static ..9b7520; `call *%rax` at ..9b7799, under IOService's latency lock: a recursive lock, `lck_mtx_lock` underneath at ..9b7553) and into `machine_idle`'s replay |
| `getMaxBusDelay` | 0x60 | `uint64_t (*)()` | `ml_get_maxbusdelay` (..ef9b0): needs `pmInitDone && pmDispatch && field`; result truncated to 32 bits |
| `setMaxIntDelay` | 0x68 | `void (*)(uint64_t)` | as `setMaxBusDelay` |
| `getMaxIntDelay` | 0x70 | `uint64_t (*)()` | `ml_get_maxintdelay` (..ef9f0): **no `pmInitDone` check**; tail-jumps when `pmDispatch && field` |

- **No version field** (high). The version is only `pmKextRegister`'s first argument: `PM_DISPATCH_VERSION` 102,
  pmCPU.h:40.
- **Setters have no `pmInitDone` check** (high). The `ml_set_*` path calls the setter as soon as `_pmDispatch` and the
  field are non-NULL, after storing DELAY_UNSET into the early variable. It runs in thread context, IF=1, under
  IOService's latency lock (a recursive lock, `lck_mtx` underneath).
- **Values** (high): the ns value is a `uint32_t` from IOService, zero-extended to 64 bits. IOService passes 0xFFFFFFFF
  for "no restriction".

## 4. `machine_idle` → `MachineIdle` (0xffffff80003ef1f0, DWARF [..ef1f0, ..ef4e7))

| Step | Offset | Behaviour | Conf. |
|---|---|---|---|
| Entry IF | caller | The only caller, `processor_idle` (call at ..2ab97d), disables interrupts first (inlined splsched: `pushfq`/`test $0x200`/`cli` at ..2ab898–8a1) and again after the return (..2ab9af–9b8). `machine_idle` has no `cli`; its early-exit `sti` (+0x4c, before `int $0xdd`) assumes IF=0 | high |
| Fast path | +0x10–+0x65 | A timer due within the threshold goes straight to the exit: no replay, no `MachineIdle` | high |
| Mark idle | +0x6a, +0x7e | `lcpu.state = 4` (per-CPU +0x15e8); sets bit 0 of `cpu_active_cr3` (per-CPU +0xc0), then `mfence`: the TLB-shootdown exemption | high |
| Early-limit replay | +0x130–+0x195 | If `pmInitDone`, for bus then interrupt: when `early != DELAY_UNSET && pmDispatch && field (+0x58/+0x68)`, it stores `early = -1` (+0x15b/+0x18a), then calls the field with `rdi = early` (+0x166/+0x195). **IF=0** | high |
| DELAY_UNSET | — | 0xFFFFFFFFFFFFFFFF: `cmpq $-1` at +0x140/+0x16f. DWARF statics `earlyMaxBusDelay` (..c78058) and `earlyMaxIntDelay` (..c78060) in `__DATA,__data`, initialised to all ones. objdump mislabels them `_cpu_rtime_bins+8/+0x10` | high |
| Guard | +0x197–+0x1b5 | `pmInitDone != 0 && pmDispatch != NULL` (setne/and), then `MachineIdle` (+0x10) != NULL | high |
| Call | +0x1be, +0x1c8 | `movabs $0x7FFFFFFFFFFFFFFF,%rdi`; `call *%rax`. Return ignored: `%rax` reloaded from `%gs:0` at +0x1cf | high |
| Default | +0x1cc–+0x1ce | exactly `sti; hlt; cli` | high |
| After return | +0x1d8–+0x2f1 | clears `cpu_active_cr3` bit 0, `mfence`, checks per-CPU +0xc8 and calls the pmap TLB-flush helper (+0x207), `lcpu.state = 5` (+0x20c), timestamps, `sti` (+0x2f1), `ret` | high |

**Contract:** `MachineIdle` is entered with IF=0 and must return with IF=0. Returning with IF=1 would allow interrupts after
the CPU is marked active again but before pending TLB invalidations are flushed. High for the code; medium for that
consequence.

## 5. `x86_lcpu` and the per-CPU fields

| Fact | Value | Evidence | Conf. |
|---|---|---|---|
| `x86_lcpu` | 0x98 B. `cpu_num` +0x44 `uint32_t`; `state` +0x58 `volatile lcpu_state_t`; `rtcPop` +0x60 `uint64_t`; `rtcDeadline` +0x68 `uint64_t`; `pmState` +0x90; `package` +0x30 | DWARF struct 0x006075e0; 7 copies agree | high |
| `cpu_data_t` | `lcpu` +0x1590; `cpu_number` +0x20 `int`; `cpu_active_cr3` +0xc0; size 0x1640 | DWARF | high |
| `setPop` (..eb900, 108 B) | `leaq 1(%rdi)`/`cmpq $1`/`ja` (+0x7–+0xf): a deadline of 0 or EndOfAllTime calls `rtc_set(0,0)` and records the deadline as -1. Otherwise now = `_rtc_nanotime_read(&pal_rtc_nanotime_info)` and pop = `rtc_set(deadline, now)`. Then `movq %gs:0,%rcx` (+0x4d), `rtcDeadline` → +0x15f8 (+0x56), `rtcPop` → +0x15f0 (+0x5d). Returns pop − now | objdump | high |
| "No timer" = `rtcPop == 0` | Both `rtc_set` variants return 0 for deadline 0: `rtc_lapic_set_timer` (..ebab0, r15 = 0) and `rtc_lapic_set_tsc_deadline_timer` (..ebbd0, r12 = 0) | DWARF, objdump | high |
| `pmGetLogicalCPU` (..ef640, 34 B) | `movslq %edi`; `cpu_data_ptr[n]`; `leaq 0x1590(%rcx)` (+0x12); `test`; `cmoveq` (+0x1c) gives NULL for an empty slot. **No bounds check on n** | objdump | high |
| `pmGetMyLogicalCPU` (..ef670) | `movl $0x1590,%eax; addq %gs:0,%rax` | objdump | high |
| Units | `setPop`'s now, `machine_idle`'s timestamps and `mach_absolute_time` all call `_rtc_nanotime_read(&pal_rtc_nanotime_info)`. `clock_timebase_info` (..eb8a0) stores numer = denom = 1, so absolute time is ns and `rtcPop` has the same base | objdump | high |
| `rtcPop` vs `rtcDeadline` | `rtcPop` is the programmed pop (now + clamped count) and can be earlier than `rtcDeadline` | xnu rtclock.c; the binary path only skimmed | medium |

## 6. `__DATA,__common` and `pmCPUControl`

All high; from the Mach-O parse, objdump and DWARF.
- **Section:** vmaddr 0xffffff8000c9e000, size 0x1bcda0, file range 0xa9e000–0xc5ada0, align 2^12, flags 0 (S_REGULAR,
  file-backed in the KDK image).
- **`_pmDispatch`** 0xffffff8000e01ba8: section +0x163ba8, file 0xc01ba8, 8-aligned (not 16), DWARF `pmDispatch_t *`.
- **`_pmInitDone`** 0xffffff8000e01bb0: section +0x163bb0, `uint32_t`.
- Both are 0 in the file. Neighbours: `_xcpm_cpu_model` (..1ba0), `_uncore_lock` (..1c00).
- **`pmCPUControl`** (..ef8d0, 35 B): its only RIP-relative instruction is `movq disp(%rip),%rax` at +0x4, disp at +7
  (mask {7, 11}): 0x..ef8db + 0xa122cd = `_pmDispatch`. It then reads +0x40 and tail-jumps, or returns 0xffffffff.
- **`pmInitComplete`** (..f0080, 57 B): first RIP mask → `_pmDispatch`; calls `table+0x00` if
  `pmDispatch && earlyTopology`; last mask is `movl $1,_pmInitDone` (+0x2e, disp at +0x30, imm32 after it).

## 7. Leaf callees (`MachineIdle`'s contract)

- **`_cpu_number`** (..f97e0, body 14 B; high): `push %rbp; movl %gs:0x20,%eax` (`cpu_data_t.cpu_number`)`; pop; ret`.
  No calls, locks or loops. Safe at IF=0.
- **`_mach_absolute_time`** (..eb970, 17 B; high): `leaq pal_rtc_nanotime_info(%rip),%rdi`, then tail
  `jmp __rtc_nanotime_read`.
- **`__rtc_nanotime_read`** (0xffffff8000203110, 49 B; high for the code):
  - loads `generation` (+0x18) and loops on itself while it is 0;
  - `lfence; rdtsc`; ((tsc − base) << shift) × scale >> 32 + ns_base;
  - reloads `generation` and retries if it changed.
  - No calls, no locks, no stack.
- **The loop is lock-free but not count-bounded** (medium). It waits out a writer holding `generation = 0` and retries
  once per concurrent update. Writers (`pal_rtc_nanotime_store`: boot and wake init, clock adjust) are short and run with
  interrupts off, so in practice it is bounded by one writer section. The writer set is from xnu knowledge, not traced.

## 8. OpenCore-patched kernel: AMD_Vanilla overlap

### 8a. Absolute addresses and load-time rewrites in the five pinned extents (coordinator addition)

**Verdict: none.** High for the KDK; the KC itself was not available.
- **No `movabs`/imm64** in any of the five. Immediates: `pmKextRegister` 0x66, 0, 1, 0x417, 0x41c; `pmCPUControl`
  0xffffffff; `setPop` 1, -1; `pmInitComplete` 0, 1; `pmGetLogicalCPU` none. A sign-extended imm32 or disp32 can't
  encode a 0xffffff80… VA.
- **`LC_DYSYMTAB` local relocations:** 65,250 (65,236 of 8 bytes, 14 of 4), based on the first writable segment, all in
  data sections (`__DATA_CONST`, `__DATA`, `__KLDDATA`, `__HIB`, `__VECTORS`). **None is in `__TEXT,__text`.**
- **KC rewrite list (`LC_SEGMENT_SPLIT_INFO`):** every site inside the extents is kind 3 (RIP delta) and sits on an
  existing RipDisp32 mask:
  - `pmKextRegister` 12: 0x10e, 0x167, 0x171, 0x177, 0x18a, 0x192, 0x1a5, 0x1ae, 0x1b5, 0x1c8, 0x1cf, 0x1d6;
  - `pmCPUControl` 1: 0x7;
  - `setPop` 3: 0x14, 0x31, 0x40;
  - `pmGetLogicalCPU` 1: 0xa;
  - `pmInitComplete` 4: 0x3, 0xf, 0x28, 0x30.
- **The other masks are KC-invariant**, masked anyway: `pmKextRegister`'s other 26 RipDisp32 are `leaq`s within
  `__text`, and its 2 ExternalRel32 are `__text` calls to `_panic`; `setPop`'s ExternalRel32 calls `__rtc_nanotime_read`.
- `%gs:0` and `%gs:0x20` are segment offsets and are not relocated.
- **So the masked digests are invariant under KASLR slide and KC relayout.** The hashed `__LINE__` immediates (0x417,
  0x41c) tie the digest to this xnu source, as intended.

### 8b. Which patches count (coordinator addition)

- **Source.** `<control-plane>/tools/efi-stage` (stage path 1076–1089, promote path 616–624, `insert_kernel_patches`
  127–166) reads the recipe `<candidate>/../../kernel-patches.json` = `<control-plane>/Ryzentosh-EFI/kernel-patches.json`:
  - AMD_Vanilla `patches.plist` at `eaf52ef292abf4ebec899df6d48626569ba50cc6`, read from `<control-plane>/repositories/AMD_Vanilla`;
    sha256 4bc82010…e1ab matches the recipe;
  - edits: Replace byte 1 of entries 0–3 (core count 12);
  - these 25 entries go before Ryzentosh-EFI `EFI/OC/config.plist`'s own `Kernel/Patch` (main 946e79d, 1 entry): 26 in
    all. Upstream entries are U0–U24 below; the EFI's own entry is O0.
- **Other copies: no difference.** The same 26 entries are in `<control-plane>/backups-local/efi/*` (7 sets, newest 20261204-224200),
  `<control-plane>/backups-local/usb-known-good/20261128-001910`,
  `<control-plane>/backups-local/esp-cleanup-20261127/OC.bad-*` and `<control-plane>/temp/efi-dryrun/20261204-224148-68569`. The committed EFI config alone holds only its own entry, by design.
- **OpenCore 1.0.8** (Ryzentosh-EFI README). The semantics were read from the local OpenCorePkg 1.0.8 checkout
  (`<control-plane>/temp/gpu-kclink/OpenCorePkg`, 6fe4d15c).

### 8c. Overlap with the 5 pinned extents, `machine_idle`, `_cpu_number`, `_mach_absolute_time`, `__rtc_nanotime_read`

**Method.** Exact OpenCore semantics over the **whole** KDK kernel file:
- `InternalFindPattern` matches when `(Data & Mask) == Find`;
- `Base` is an exact `AsciiStrCmp` on the symtab, and the search runs from it to the image end;
- `Count`/`Skip` apply; `Limit` 0 means no limit.

Hits are named with `llvm-symbolizer`. A KC-robustness pass then treats every split-info byte as unknown.

**Which apply** (Enabled, Identifier `kernel`, x86_64, 25.6.0 in [Min, Max]):
- 14 apply: U3–U8, U10, U12, U14–U16, U19, U20, U23.
- Version out of range: U0–U2, U9, U11, U13, U21. Disabled: U18, U22, U24. Kext targets: U17, O0.

| Patch | Where it lands on 25G241 (first Count hits) | In an extent? |
|---|---|---|
| U3 (Base `_cpuid_set_info`) | `cpuid_set_cache_info` ..d54a5 | no |
| U4 | `commpage_init_cpu_capabilities` ..f0dbc | no |
| U5 | `cpuid_set_cache_info` ..d5453 | no |
| U6, U7, U8 | `cpuid_set_info` ..d3935, ..d397d, ..d39f5 | no |
| U10 | `cpuid_set_info` ..d3d34; the window includes a RIP disp32's top byte (0x00 for any forward reach < 16 MiB) | no |
| U12 (Base `_cpuid_set_info`) | `cpuid_set_info` ..d46fe | no |
| U14 | **not applied:** `Base` is `"_cpuid_set_info "` (trailing space), so the exact match fails (it would hit ..d4708) | no |
| U15 (all) | `pstate_trace` ..df2d4; `i386_init` ..c77fb, ..c7cc9 | no |
| U16 | `lapic_init` ..f519a | no |
| U19 (3) | `thread_quantum_expire`, `thread_unblock`, `thread_invoke` | no |
| U20 (2) | `kperf_lazy_wait_sample` ..a9d60, `vmx_hv_support` ..ffa7a (see below) | no |
| U23 (all) | `mtrr_update_action` ..fc9fc, `pat_init` ..fd05a | no |

**Verdict: no applicable patch can land in any of the nine extents on 25G241.**
- The exact search finds no overlap.
- Every applied hit except U10's is free of KC-variable bytes, so in the KC each patch lands there or earlier. For the
  Base patches, the first hit after `Base` comes before every extent.
- With split-info bytes as wildcards, a match inside an extent would need a disp32 that no text-to-data reference can
  have: about 0x48x for U20 at `machine_idle`+0x250 (a target within about 1 KB), and |disp| ≥ 80 MiB for U10, which would
  matter only if U10's `cpuid_set_info` hit stopped matching.
- High for the method; medium for the KC argument (no BootKernelExtensions.kc was available).

**Incidental, outside B1** (for the EFI and HV owners; medium; confirm in the bench OpenCore log):
- **U20 lands in the wrong functions.** It is a masked `subq 0x48x(%reg),%r14; jb` pattern meant for `thread_invoke`
  and `thread_dispatch`, but none of its 33 hits on 25G241 is in those. OpenCore rewrites the last 6 bytes of the first
  two hits: it NOPs a `jb` in `kperf_lazy_wait_sample` and overwrites bytes mid-instruction in `vmx_hv_support` (the
  Intel VMX probe; per A0 it is not reached on AMD).
- **U14 probably doesn't apply** (trailing space), so F-0003's "forces `CPUFAMILY_INTEL_PENRYN`" may not hold on 25G241.
  `machdep.xcpm.mode` = 0 is measured independently, so B1's gate is unaffected.

### 8d. Kernel quirks and emulation (OpenCore 1.0.8 source)

The newest backup (20261204-224200) is the live config. Its `Kernel/Quirks` and `Kernel/Emulate` equal the repo config.

| Enabled | Targets | Hits an extent? |
|---|---|---|
| `DummyPowerManagement` (Emulate) | the `AppleIntelCPUPowerManagement` kext, which is absent on 25G241 (ADR §3.1): a no-op | no |
| `DisableIoMapper` | the IOPCIFamily kext, not the kernel | no |
| `DisableLinkeditJettison` | `OSKext::removeKextBootstrap` (..9509d0–..950ea0) | no |
| `PanicNoKextDump` | whole-kernel `Count` 1: its first hit is in `__TEXT,__cstring` (..be9bec), not code | no |
| `PowerTimeoutKernelPanic` | the inline variant (Catalina+) searches `IOService::ackTimerTick` (..9c6840) + 4 KiB: **0 hits on 25G241**, so not applied | no |
| `ProvideCurrentCpuInfo` | rewrites `_tsc_init` in place, from ..f02e0 (the next symbol is at ..f09a0). That is after every pinned extent ends (..f00b9) and 38 KiB before `_cpu_number`. Also `ZeroMsrThreadCoreCount` (Base `_cpuid_set_info`, Count 2, lands at ..d48f0 and ..d490c) and a direct write at `_x86_validate_topology` (..d83d0) | no |

`SetApfsTrimTimeout` is -1 (off). **No quirk touches the nine extents.** Confidence: high; the patterns were run with the
exact semantics of §8c.

## Contradictions with ADR-0002 and `KernelPins25G241.h`

**None** in offsets, sizes, slots, extents, masks, digests or the digest basis. `gen_pins` regenerates the header byte
for byte, and every address checked from §3.1, §3.2, §5.3 and §12 matches the binary: 0x..efe54, ..effaf, ..ef8d0/35 B,
`movq 0xa122cd(%rip)`, ..ef1f0, ..ef26e, ..ef34b–ef385, ..eb900, ..ef652, ..ef65c, ..f0080–..f00b8, ..e01ba8, and the
493/35/108/34/57 B extents.

Precision points (not contradictions):
1. §5.3 writes extents with inclusive ends (..f003c, ..f00b8); §12 and the pins use exclusive ends (..f003d, ..f00b9).
   Same bytes.
2. §5.5 calls both callees "short lock-free leaf functions". `mach_absolute_time` is a tail jump into
   `__rtc_nanotime_read`: call-free and lock-free, but its seqlock loop has no iteration bound (§7).
3. Clarifying §3.2 and §3.4 (the ADR claims nothing contrary): the setters (through IOService, IF=1, under its latency
   lock) and `getMaxIntDelay` are callable **as soon as `pmKextRegister` stores the table**, before `initComplete`. Only
   `MachineIdle`, the replay and `ml_get_maxbusdelay` wait for `pmInitDone`.
4. §3.1 "panics on NULL callbacks" is right, but with the version-mismatch message (same panic site).
5. ADR §3.1 records `kern.uuid` by prefix only; the full value is in the pins header and above.

## Consequences for part 3

- **The setters are live from step 12's `pmKextRegister(102, &dispatch, …)`, not from `initComplete`.**
  - Their limits line must be initialised before that call (step 10 already does this).
  - They must tolerate concurrent calls: a CPU at IF=0 replaying early limits, and an IOService thread at IF=1.
  - They inherit xnu's last-writer race: a replayed early value can overwrite a newer IOService value.
  - They receive ns as a zero-extended `uint32_t`; 0xFFFFFFFF means no restriction; DELAY_UNSET is never passed.
- **C0 should compare the full `kern.uuid`** with `kPinnedKernelUuid`.
- C0 could also keep the OpenCore patch log once (U14, U20). That is not a B1 gate.

## Expected, measured by C0

- `kern.uuid` = 1291D44A-C0CD-3AC7-A9E4-CA2749B33959 (only the prefix is on record from the bench).
- `pmDispatch` reads NULL at runtime. The file value is 0; the runtime value isn't measured.
- `machdep.xcpm.mode` = 0.
- FADT PM1a_EVT_BLK = 0x800.
- The five extents hash to the pinned digests in the running KC (expected per §8a, §8c and §8d).
- `_pmDispatch`, decoded through `pmCPUControl`, lies inside the running kernel's `__DATA,__common` (the KC address is
  unknown here).
- `rtc_timer` is the LAPIC one-shot variant (bench CPUID: TSC-deadline = 0). It doesn't change `rtcPop`'s meaning.

## Not established

- The KC layout: there is no BootKernelExtensions.kc on this host, so §8a and §8c rely on split-seg-info.
- The "25G241" string from the binary.
- The `pal_rtc_nanotime_info.generation` writer set (xnu knowledge only).
- `rtcPop`'s clamp detail (xnu rtclock.c).
- Not re-checked: the pmCPU.c line numbers the ADR cites (for example `:999`) and `xcpm_init_complete`'s behaviour.
- All runtime values.

## Addendum (2026-12-12, after the note)

- **The bench's running `kern.uuid` is the full `1291D44A-C0CD-3AC7-A9E4-CA2749B33959`** (read by the Lead on
  2026-12-12), equal to the KDK kernel's LC_UUID and to `kPinnedKernelUuid`. This supersedes "only the prefix is on
  record" in §1 and under "Expected, measured by C0". C0 still compares it, now in full (ADR-0002 §12 item 9).
- This note was copied into the repository from the reverse-engineer's scratch copy with host paths replaced by
  `<control-plane>/...`; nothing else was changed.
