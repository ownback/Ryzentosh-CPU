# A0: x86 Hypervisor.framework kernel ABI on 25G241 (AppleHV, HVF, VZ)

Status: **wrap-up at the Lead handoff (2026-12-07).** Q1–Q5 answered; Q6–Q8 mostly answered; open items are marked
**PARTIAL** or **OPEN** with what to check next. Read-only RE; no Apple bytes in this repo. Offsets are file/VM
offsets in the named build. Pseudocode is paraphrased.

## Targets and evidence

| Id | Target | Build / UUID | Method |
|---|---|---|---|
| E1 | `AppleHV.kext/Contents/MacOS/AppleHV` (KDK 25G241 copy of `/System/Library/Extensions/AppleHV.kext`, symbols present) | 3D8ED9BA-2C51-3C31-921B-674CA3C940C1 | `nm`, `objdump -d` + `c++filt`, vtable/table reads of `__const`/`__data` |
| E2 | KDK `kernel` (development symbols) | 1291D44A-C0CD-3AC7-A9E4-CA2749B33959 | `nm`, `objdump -d` |
| E3 | xnu source `osfmk/kern/hv_support_kext.{c,h}`, `osfmk/i386/machdep_call.c` (local copy `temp/cpu-re/xnu/`) | matches 25G241 symbols | read |
| E4 | `Hypervisor.framework` (dyld shared cache, bench) | E6A1094A-19F0-34FE-A55D-F5217B3A89D1, minOS/SDK 26.7 | `dyld_info -disassemble -imports -exports` on the bench |
| E5 | `Virtualization.framework/.../XPCServices/com.apple.Virtualization.VirtualMachine.xpc` x86_64 slice | 194120BA-64DC-37F8-8F0F-5649E174796B | `objdump -d`, imports, `codesign -d --entitlements` (first 60 lines only) |
| E6 | KDK `System.kext` symbol sets (Private, Unsupported, Mach) | 25G241 | `nm` on the set kexts |
| E7 | RyzenHV (MIT) `repositories/ryzen-hypervisor.framework/kext/Source/HvFrontend.cpp` | local checkout | read |

Already established (not redone): XNU exports `hv_set_traps`/`hv_release_traps`/`hv_set_callbacks`/`hv_release_callbacks`/
`hv_get_task_target`/`hv_set_task_target`/...; `hv_support_available` is not exported and is 0 on AMD; AppleHV is
loaded on the AMD bench and owns both trap tables.

## Kernel plumbing (E2, E3)

- `machdep_call_table64[0] = hv_task_trap`, `[1] = hv_thread_trap` (`_machdep_call_table64` 0xffffff8000eeabe0). User
  side: `syscall(0x3000000 | n)`, n=0 task, n=1 thread, `edi` = trap index, `rsi` = argument (u64).
- `hv_task_trap` (0xffffff8000400040) / `hv_thread_trap` (0xffffff80004000f0): `HV_TRAP_DISPATCH`: index >= registered
  count -> `KERN_INVALID_ARGUMENT`; else `traps[index](hv_get_task_target() / hv_get_thread_target(), arg)`.
- `hv_callbacks_t` order (E3): dispatch, preempt, suspend, thread_destroy, task_destroy, volatile_state, resume,
  memory_pressure. The kernel calls them without NULL checks for any thread/task that has a target.
- `hv_disable` is a plain global int (0xffffff8000e296d4, exported in Private).

## Q1. Trap tables (E1)

`AppleHV::enable_traps` (0x29dc): `get_vt_type()` (0x2800) returns 0x2a; `hv_vm_t::get_traps(0x2a)` ->
`hv_vmx_vm_t::get_traps` (0x240a) returns `task_traps` (0x14340), count **14**; `hv_vcpu_t::get_traps` ->
`hv_vmx_vcpu_t::get_traps` (0x6c3e) returns `thread_traps` (0x15190), count **14**. Then `hv_set_traps(HV_TASK_TRAP)`,
`hv_set_traps(HV_THREAD_TRAP)`; if the thread registration fails the task table is released.

Error codes seen: 0xfae94001 HV_ERROR, 02 HV_BUSY, 03 HV_BAD_ARGUMENT, 05 HV_NO_RESOURCES, 06 HV_NO_DEVICE,
07 HV_DENIED, 0f HV_UNSUPPORTED, **0x08** returned on copyin/copyout faults in the vma traps and vm_create (public
name not confirmed, OPEN).

### Task traps (target = hv_vmx_vm_t*, or NULL before vm_create)

| # | Function (offset) | Argument | Behaviour / errors |
|---|---|---|---|
| 0 | `TASK_TRAP_vm_create` (0x81c) | uptr -> `{u64 flags; u64 uptr_info}` (16 B) | Policy (Q3), creates the VM, `copyout` 0x118-byte info block (Q5) to `uptr_info` |
| 1 | `vm_destroy` (0x9de) | - | no VM -> NO_DEVICE; live vCPUs -> HV_ERROR |
| 2 | `vm_addrspace_create` (0xa80) | uptr -> u32 asid out | 64 spaces max (free mask vm+0x20, init ~1, lowest free bit), full -> NO_RESOURCES |
| 3 | `vm_addrspace_destroy` (0xbda) | u32 asid 1..63 | else BAD_ARG; not allocated -> HV_ERROR; still referenced -> HV_BUSY |
| 4 | `vm_map` (0xd1c) | uptr -> `hv_vm_map_item_t` 0x28 B `{u64 asid(<64); u64 uva; u64 gpa; u64 size; u64 flags}` | `hv_vmx_space_t::map(uva,gpa,size,flags)`; copyin fault -> HV_ERROR; bad asid -> BAD_ARG; kdebug 0x1ac00a9/0x1ac00aa |
| 5 | `vm_unmap` (0xe48) | same item (gpa, size) | |
| 6 | `vm_protect` (0xf6a) | same item (gpa, size, flags) | |
| 7 | `vm_sync_tsc` (0x1090) | u64 tsc by value | `mp_rendezvous_no_intrs(tsc_sync_callback)` on all CPUs |
| 8 | `vm_add_io_notifier` (0x1110) | uptr -> 0x24 B `{u64 addr(<0x10000, PIO only); u64 size(1/2/4 unless flag 4); u64 value(fits size unless flag 2); u32 mach port name; u32 flags(only 2 ANY_VALUE, 4 ANY_SIZE, 8 EXIT_FULL); u32 0}` | bad field -> BAD_ARG; `hv_io_notifier_grp_add` |
| 9 | `vm_rem_io_notifier` (0x11ae) | same | `hv_io_notifier_grp_remove` |
| 10 | `hv_vmx_vma_t::TASK_TRAP_vm_request` (0x11d10) | uptr -> `hv_vma_userarg_t` 0x18 B `{u32 op; pad; u64 a; u64 b}` | non-APIC VM -> NO_DEVICE; copyin fault -> 0xfae94008; ops 0x68–0x6a skip the VM lock; table below |
| 11 | `hv_vmx_vma_t::TASK_TRAP_vm_intr_msi` (0x11db8) | u64 by value: low32 addr, high32 data | `lapic_intr_msi` |
| 12 | `vcpu_create` (0x124c) | uptr -> `{u64 uptr_id_out; u64 options}` (16 B) | see below |
| 13 | `vcpu_interrupt` (0x138e) | u64 vCPU bitmask by value | per set bit: `vcpua_interrupt` (APIC VM) or atomic OR into vm+0x28 then `vcpu_kick` (IPI) |

`vcpu_create` (0x124c): no VM -> NO_DEVICE; copyin fault -> HV_ERROR; options > 3 -> BAD_ARG (bit0 ACCEL_RDPMC,
bit1 TSC_RELATIVE); calling thread already owns a vCPU -> HV_ERROR; first free of 64 slots (vm+0x250), none ->
NO_DEVICE; copyout id; `rw = vm+0x260 base + id*0xE18`, `ro = vm+0x268 base + id*0x6D8`; class
`hv_vmx_vcpua_t` if the VM's APIC flag (vm+0x2b8) else `hv_vmx_vcpu_t`; sets the thread target; active bit vm+0x2d8,
count vm+0x258. The vCPU is bound to the creating thread (all thread traps run on it).

`vm_request` ops (jump table 0xe6e4): 0x69 MSI(a=addr,b=data); 0x6a `lapic_set_intr(vcpu=u32@+8, level=u8@+0xc,
vector=u32@+0x10)`; 0x6b/0x6c/0x6d IOAPIC deassert/assert/pulse; 0x6e unsupported (HV_ERROR); 0x6f IOAPIC MMIO read
(copyout 4 B to b); 0x70 IOAPIC MMIO write; 0x71/0x72 IOAPIC get/put state (0x118 B); 0x73 `vioapic_send_intr(a)`;
0x74/0x75 ATPIC deassert/assert; 0x76 ATPIC port read (0x20/21, 0xa0/a1, 0x4d0/4d1; copyout 1 B); 0x77 ATPIC port
write (u8@+0xc); 0x78/0x79 ATPIC get/put state (0x14 B, a&1 selects primary/secondary); 0x7a set APIC bus frequency
(range-checked, vm+0x740, HV_BUSY with active vCPUs).

### Thread traps (target = hv_vmx_vcpu_t*, the calling thread's vCPU)

| # | Function (offset) | Argument | Behaviour |
|---|---|---|---|
| 0 | `THREAD_TRAP_vcpu_run` (0x3c88) | - | HV_ERROR on a vcpua (APIC VMs must use run_until); `prepare_run` then `run(-1,0)` (vtable +0x118) |
| 1 | `vcpu_run_until` (0x3d3a) | u64 absolute mach deadline | deadline != -1 needs preemption-timer cap (pin bit 6) else HV_UNSUPPORTED; toggles pin bit 6, caches pin at rw+0x10 |
| 2 | `vcpu_invalidate_tlb` (0x3e38) | - | `mp_cpus_call(all, tlb_flush_ipi)` |
| 3 | `vcpu_enable_managed_msr` (0x3e66) | u32 MSR **index** (the framework's `msr_addr_to_id(msr) >> 16`, ≤ 0x99), not the MSR number (corrected by the A1 [RE note](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675330175) Q4; ADR-0004 §4.3) | adds to the VM-exit MSR store list |
| 4 | `vcpu_disable_managed_msr` (0x3e82) | u32 MSR index, as trap 3 | |
| 5 | `vcpu_destroy` (0x3e9a) | - | vtable +0x128 |
| 6 | `vcpu_set_addrspace` (0x3eb4) | u32 asid | `addrspace_release_acquire`, vmwrite EPTP (0x201a) |
| 7 | `THREAD_TRAP_vmx_vcpu_read_vmcs` (0xfae6) | **slot index** 1..92 (not a field encoding) | `vmread(vmcs_rlut[slot])` -> rw+8+8*slot, set rw.valid bit, add slot to the prefetch list (vcpu+0x208, count +0x37c) |
| 8 | `vmx_vcpu_set_shadow_access` (0xfc0a) | u64: low32 slot 1..148, bit32 read, bit33 write | needs VMCS shadowing; allocates shadow VMCS; rw+0 \|= 2 |
| 9 | `vmx_vcpu_set_apic_address` (0xfdcc) | uptr -> `{u64 gpa (page aligned); u32 asid}` | `addrspace_set_apic_access`; asid 0 also updates vcpu+0xa8 |
| 10 | `vmx_vcpu_set_msr_access` (0x3f22) | u64: `(flags << 32) \| index`, the low 32 bits the MSR index as trap 3 (≤ 0x99); READ and WRITE are separate flag bits | MSR bitmap pass-through |
| 11 | `vmx_vcpu_read_drs` (0x3f40) | - | DR0–3 -> rw+0xdc8..0xde0, DR6 -> rw+0xdf8; ro+0xe8 \|= 1 |
| 12 | `vmx_vcpu_get_cap_write_vmcs` (0xfe60) | slot 1..92 | allowed0 -> ro+0xf1+8*slot, allowed1 -> ro+0x3d9+8*slot; sets the bit in **rw+0x2f0** (see anomaly) |
| 13 | `hv_vmx_vcpua_t::THREAD_TRAP_vmx_vcpu_request` (0x115a6) | uptr -> packed 0x29-B `{u8 op; ...}` | ops below |

`vcpu_request` ops (jump table 0xbdcc): 1 LAPIC MMIO read (off u32@+1, out uptr@+9); 2 LAPIC MMIO write (off@+1,
val@+5, out bool uptr@+9); 3/4 APIC put/get state (0xf8 B); 5 LSC load/store cache (sub-op u8@+0x25, 1–4: insert
reg / insert imm32 / invalidate; lists vcpua+0x3d0/+0x3e0); 6 `apic_set_ctrl(u64)`; 7 trigger LVT (only arg==1).

Anomaly: trap 12 marks rw+0x2f0 (the VMCS-cache valid map), but the framework's cap cache check reads ro+0x6c1
(`cap_valid`), which the kernel never writes, so every `hv_vmx_vcpu_get_cap_write_vmcs` traps. Harmless; a
replacement should reproduce the same observable result (both arrays filled).

## Q2. hv_callbacks_t as AppleHV fills it (E1)

`AppleHV::enable_callbacks` (0x2a88):

| Slot | Function |
|---|---|
| dispatch | `hv_vmx_vcpu_t::hv_callback_dispatch` |
| preempt | `hv_vmx_vcpu_t::hv_callback_preempt` |
| suspend | `AppleHV::suspend_handler` (0x28eb) |
| thread_destroy | `hv_vmx_vcpu_t::hv_callback_thread_destroy` |
| task_destroy | `hv_vmx_vm_t::hv_callback_task_destroy` |
| volatile_state | `hv_vmx_vcpu_t::hv_callback_volatile_state` |
| resume | `AppleHV::resume_handler` (0x2999) |
| memory_pressure | NULL |

- suspend: `clock_last += rdtsc - tsc_base; generation++`; mirror to the commpage/globals; `vm->suspend(tsc)`
  (vtable +0x118) on every active VM. resume: `tsc_base = rdtsc; generation++`.
- **PARTIAL:** bodies of dispatch / preempt / thread_destroy / volatile_state not disassembled in detail. Expected
  roles (from xnu call sites, E3): dispatch = on context switch in, reload the vCPU's VMCS/host state; preempt = on
  switch out, save and VMCLEAR/VMPTRST; thread_destroy = destroy the thread's vCPU; volatile_state(HV_DEBUG_STATE) =
  DR handling when the thread has `machine.ids`. Next: disassemble the four in E1 and record what state each saves.
- `AppleHV::start` (0xf9b0) order: IOLockAlloc -> enable_callbacks -> enable_traps -> map_hv_commpage ->
  init_mitigations -> register_sysctls -> `_hv = this`.

## Q3. Client policy (E1, `TASK_TRAP_vm_create` 0x81c)

```
if !proc_self()                                   -> HV_ERROR
E1 = has_ent("com.apple.security.hypervisor")
E2 = has_ent("com.apple.vm.hypervisor") || has_ent("com.apple.vm.device-access") || has_ent("com.apple.vm.networking")
allowed = proc_sdk <= 0x000a0fff ? (E1 || !sandbox_proc_has_sandbox || E2) : E1
if !allowed || hv_disable                         -> HV_DENIED (0xfae94007)
if !64-bit process                                -> HV_ERROR
copyin args fault                                 -> 0xfae94008
vm_alloc / create fail                            -> HV_ERROR (cold path vm_free)
```

- `current_task_has_entitlement` (0x1c4a): `IOUserClient::copyClientEntitlement`; any value other than
  `kOSBooleanFalse` counts as true.
- `hv_vmx_vm_t::init` (0xf162): `host_vmxon(0)`, INVVPID probe; mitigations = global `hv_vmx_mitigations` unless
  flags bit0, then `(flags>>1) & supported & 0x2f`. Turning off an enforced mitigation (except bit 0x10) requires
  `com.apple.developer.vm.disable-mitigations` + `cs_valid` + hardened runtime, or the identity check (0x243c:
  cs_valid + hardened runtime + team ID equal + signing ID prefix) for `com.vmware.`/EG7KH642X6 or
  `com.parallels.`/4C6364ACXT; else create fails. APIC flag = `(flags>>10)&1` (HV_VM_ACCEL_APIC) at vm+0x2b8;
  `hv_io_notifier_grp_alloc`; one 4 KiB kernel page per VM (vm+0x2c0/0x2c8, phys vm+0x2d0 via
  `getPhysicalSegment(..., kIOMemoryMapperNone)`), likely the APIC-access page.
- `static_init` (0x1bb8) requires CPUID.1:ECX.VMX (`cpuid_features` bit 37) and reads MSRs 0x480–0x490. **On AMD
  every vm_create fails here with HV_ERROR.**

## Q4. map_hv_commpage and kern.hv.* (E1)

- `map_hv_commpage` (0x2b30): `IOBufferMemoryDescriptor::withOptions(kIOMemoryKernelUserShared 0x10000, 0x1000,
  0x1000)`, prepare, zero. Layout: +0x00 u64 tsc_base (rdtsc at start/resume), +0x08 u64 tsc_clock_last,
  +0x10 u32 generation (>= 1). Mirrored in globals `_hv_clock` (0x16710/0x16718/0x16720).
- Mapped read-only (`createMappingInTask(task, 0, kIOMapAnywhere|kIOMapReadOnly = 0x1001)`) into each VM task by
  `init_vcpu_interface`; user VA returned at info+0x110.
- User `hv_tsc_clock` (E4): seqlock on generation (spin while 0 or changed): `clock_last + (rdtsc - tsc_base)`.
- `register_sysctls` (0x2c82), all `CTLFLAG_RD|LOCKED|OID2` (0x80c0000x):

| OID | Type | Notes |
|---|---|---|
| kern.hv | node | |
| kern.hv.vmx_mitigations | int | RW only when `csr_check(CSR_ALLOW_TASK_FOR_PID)` == 0 |
| kern.hv.vmx_supported_mitigations | int | RD |
| kern.hv.clock | node | |
| kern.hv.clock.tsc_base / tsc_clock_last | quad | |
| kern.hv.clock.generation | int | |

`kern.hv_support` / `kern.hv_vmm_present` are xnu's, not AppleHV's (E3).

## Q5. Per-VM / per-vCPU shared state (E1, E4)

- `init_vcpu_interface` (0xefc8) -> `alloc_vcpu_interface` (0x21a0) twice, both `kIOMemoryKernelUserShared`:
  RW `page_round(cfg[0x00] + 64*cfg[0x10])`, mapped RW (opt 1), kernel VA vm+0x260, map vm+0x278;
  RO `page_round(cfg[0x18] + 64*cfg[0x20])`, mapped 0x1001, vm+0x268 / vm+0x288. Then copyout 0x118 B:
  `vcpu_if_config` (0x100) + rw uva (+0x100) + ro uva (+0x108) + commpage uva (+0x110).
- `vcpu_if_config` (0x16550, filled by static_init cold path 0xf477):

| Off | Content |
|---|---|
| +0x00 | 0x38600 (RW slots, 64 x 0xE18) |
| +0x08 | 0x1b600 (RO slots, 64 x 0x6D8) |
| +0x10 | fpsize: CPUID.0xD.0:ECX rounded to 0x40 (0x200 FXSAVE-only) |
| +0x18 | page_round(0x1b600 + 64*fpsize) (offset of the RO per-vCPU pages) |
| +0x20 | 0x1000 |
| +0x28..+0x48 | restricted caps: pin, proc, proc2, exit, entry |
| +0x50 | VMX_BASIC |
| +0x58/+0x60/+0x68/+0x70 | TRUE_PIN / TRUE_PROC / TRUE_ENTRY / TRUE_EXIT |
| +0x78 | VMX_MISC |
| +0x80/+0x88, +0x90/+0x98 | CR0 fixed0/1, CR4 fixed0/1 |
| +0xa0 | VMCS_ENUM |
| +0xa8 | EPT_VPID_CAP (0x48c) |
| +0xb0 | preemption-timer frequency |
| +0xb8..+0x100 | msr_info (0x48 B) |

- RW region: 64 x 0xE18 slots, then 64 x fpsize XSAVE areas. RO region: 64 x 0x6D8 slots, 64 x fpsize blocks,
  pad, 64 x 4 KiB pages (VM-exit MSR-store lists, 16-B `{msr, value}` entries). The framework's `_vcpu[64]` table
  (0x40 B each): rw, ro, ro page, ro fp, rw fp, fpsize.
- RW slot (0xE18):

| Off | Content |
|---|---|
| +0x000 | pending flags: bit0 VMCS dirty, bit1 shadow, bit2 MSR, bit3 misc; 0x10 controls validation, 0x20 XCR0, 0x40 DR, 0x100 TSC-relative. Consumed by `prepare_run` (0x4fc6) |
| +0x008 | u64 vmcs_cache[slot 0..92] |
| +0x2f0 / +0x300 | valid[2] / dirty[2] bitmaps |
| +0x7b8 | 3 qwords zeroed at init |
| +0x7d0 | MSR values [144] by msr_rlut index |
| +0xc50 | MSR valid bitmap (3 words) |
| +0xc68 / +0xc70 / +0xc78 | TSC at last exit / TSC offset / TSC-relative value |
| +0xc80 | regs[51] indexed by `hv_x86_reg_t` (RIP 0, RFLAGS 1, RAX 2..R15 17, segs 18–35, CR0–4 36–40, DR0–7 41–48, TPR 49, XCR0 50); the entry stub `_hv_vmx_vcpu_resume_or_launch_guest` (0xd90c) loads/saves GPRs here, CR2 at +0x130 |

- RO slot (0x6D8): +0x00 exec time (mach abs), +0x08 idle time, +0x10 TSC scale, +0x18 vCPU options, +0x20 u32
  ran, +0x30 entry-failure info, +0x34 exit reason (0x4402), +0x58 u8[] MSR index -> store-list position (0xff none),
  +0xe8 bit0 DRs synced, +0xf0 u8 "hide MOV-DR exiting" (framework masks proc bit 23 on read), +0xf1 cap_allowed0[93],
  +0x3d9 cap_allowed1[93], +0x6c1 cap_valid[2].
- `prepare_vmcs` (0x49ff) writes `dirty & vmcs_writeable_ids` ({0xffffffffffff8000, 0x1ffff} = slots 15..80);
  slots 1..14 (`cond_writeable` 0x7ffe) are controls, validated against the caps. `prefetch_vmcs_fields` (0x5fa7)
  re-reads the prefetch list after each exit and sets valid; the list resets every 100000 runs.
- `vmcs_rlut` (0x13260): 149 u16 slot -> field; identical to RyzenHV `kSlotField` except slot 0 (Apple 0x6d00,
  RyzenHV 0). `msr_rlut` (0x13390): STAR/LSTAR/CSTAR/SFMASK/KGSBASE/TSC_AUX, SPEC_CTRL, Intel PMU (0xc1–0xc8,
  0x4c1–0x4c8, 0x186–0x18d, 0x309–0x30c, 0x38d–0x392, 0x329), LBR (0x1c8/9, 0x1dd/e, 0x680–0x69f, 0x6c0–0x6df,
  0xdc0–0xddf), 0xda0, TSC, SYSENTER_CS/ESP/EIP, FS/GS base, DEBUGCTL, 0x10a, 0x49, 0x10b.
- Kernel-private per vCPU: virtual-APIC page (vcpu+0x98/+0xa0), TPR copied rw+0xe08 -> vAPIC+0x80 on entry;
  vcpu+0xa8 = APIC_BASE (0xfee00900 BSP, 0xfee00800 others).
- `init_vmcs` (0x107e0): pin = caps[0]; proc = caps[1] | 0x180000 (CR8 load/store exiting) | bit23 (MOV-DR) unless
  volatile; proc2 = caps[2]; exit = caps[3]; entry = caps[4]; plus MSR/IO bitmaps, EPTP, exception bitmap, CR0 mask.
  `vmx_cap_constraints` (static init 0x2513): pin 0x0000006900000040, proc 0xF9F99E8C68F99684, proc2
  0x02515def02515d4d, exit 0x0070120400501000, entry 0x0000a20400002200 (**PARTIAL**: exact allowed0/allowed1 vs
  forced semantics of each word not confirmed).

## Q6. Hypervisor.framework (E4)

- No `sysctl`/`sysctlbyname` import, no `kern.hv_support` check; it just traps. Imports include SecTask*, CFEqual,
  `mach_vm_map`, `mach_make_memory_entry_64`, `dyld_program_sdk_at_least`, `malloc_type_malloc`.
- `hv_vm_create` -> `_hv_vmx_vm_create`: malloc 0x1000 `_vcpu` table; task trap 0 `{flags, &_vcpu_interface_info}`;
  keeps rw/ro/commpage VAs. `hv_capability(0|1)` = 64. `hv_vcpu_flush` = HV_UNSUPPORTED.
- API -> trap: vm_destroy T1; space_create/destroy T2/T3; vm_map(_space) T4, unmap T5, protect T6; sync_tsc T7;
  add/remove_pio_notifier T8/T9; all `hv_vm_lapic_*`/`ioapic_*`/`atpic_*`/`set_apic_bus_freq` T10;
  `hv_vm_lapic_msi` T11 (or T10); vcpu_create T12 (user failure -> th5); `hv_vcpu_interrupt` T13 (mask);
  run th0; run_until th1; invalidate_tlb th2; enable/disable_managed_msr th3/th4; vcpu_destroy th5; set_space th6;
  read_vmcs / read_register / read_msr cache miss th7; set_shadow_access th8; set_apic_address(_space) th9; msr
  access th10; read DR0–6 when not synced th11; get_cap_write_vmcs th12; all `hv_vcpu_apic_*` and
  inject_extint th13.
- write_vmcs: slot via `_vmcs_lut[field>>1]` (field <= 0x6c17); slot < 15 sets flags 0x18, 15..80 sets flag 1,
  else BAD_ARG; lazy write into the cache + dirty/valid. read_register: GPR mask 0x6fe600003fefc from rw+0xc80,
  others via `_register_lut` through the VMCS cache. read_capability: cfg words 0..0x20; a fixup masks some caps for
  signing ID `com.docker` with SDK < 11. set_tsc_relative: rw+0xc78, flags 0x108.
- Limitation: `dyld_info` shows all stub calls as one unresolved symbol; targets inferred from argument patterns.

## Q7. Virtualization.framework x86 and QEMU (E5; QEMU not verified here)

- VZ XPC imports: `hv_tsc_clock`, vcpu_create/destroy, `hv_vcpu_enable_native_msr`, `hv_vcpu_interrupt`,
  invalidate_tlb, read/write_msr, read/write_register, run_until, set_tsc_relative, vm_create/destroy,
  vm_map/protect/unmap, `hv_vmx_read_capability`, `hv_vmx_vcpu_read/write_vmcs`; `sysctlbyname` for
  `kern.hv_vmm_present`, `machdep.tsc.frequency`, `hw.*`.
- Calls: `hv_vm_create(0)` (no in-kernel APIC, default mitigations); `hv_vcpu_create(&id, 2 = TSC_RELATIVE)`;
  `hv_vcpu_run_until(vcpu, -1)`; map/protect flags & 7. Own user-space Apic/IoApic/ApicBus. No spaces, no PIO
  notifiers, no fpstate calls, never writes pin (0x4000) or exit (0x400c) controls (kernel defaults).
- Proc controls: read, clear 0x00380080, set 0x200080 (HLT exiting + TPR shadow); TPR threshold (0x401c) = 0;
  toggles proc 0x40199000 and proc2 0x10840; entry bit 9 follows EFER.LMA. Caps read: 2, 5, 6–9, 10, 11–14, 16.
  Native MSRs: TSC, SYSENTER x3, STAR/LSTAR/CSTAR/SFMASK, FS/GS/KGS base. VMCS: guest segment state, CR0/3/4 +
  masks/shadows, RIP, RFLAGS, EFER, interruptibility, entry injection, exit info 0x2400/0x4402/0x4404/0x4408/0x440c/
  0x440e/0x6400. Registers: GPRs, CR2, DR0–3/6/7, TPR (read), XCR0.
- **OPEN:** entitlement. The partial dump shows `com.apple.private.hypervisor`, not `com.apple.security.hypervisor`;
  the kernel check (Q3) only names the latter for SDK > 10.15. Next: full `codesign -d --entitlements -` of the XPC
  service and grep AppleHV/kernel strings for `private.hypervisor`.
- **OPEN (QEMU, public source, not fetched):** `target/i386/hvf` is expected to check `kern.hv_support` via sysctl,
  use `hv_vm_create(HV_VM_DEFAULT)`, `hv_vcpu_create(HV_VCPU_DEFAULT)`, `hv_vcpu_run_until(HV_DEADLINE_FOREVER)`
  (or `hv_vcpu_run`), the `hv_vmx_*` VMCS APIs and `hv_vcpu_read/write_fpstate`. Verify before relying on it.
  **Answered (2026-12-08; the control plane's #17 audit, C12, re-checked):** QEMU master doesn't read
  `kern.hv_support`. It uses `hv_vm_create(HV_VM_DEFAULT)`, `hv_vcpu_create(…, HV_VCPU_DEFAULT)`,
  `hv_vcpu_run_until(HV_DEADLINE_FOREVER)`, `hv_vmx_read_capability` and the fpstate calls (qemu@1774f22
  `target/i386/hvf/hvf.c`, `accel/hvf/hvf-accel-ops.c`, `x86hvf.c`; ADR-0004 §2 item 1).

## Q8. hv_ept_pmap_create and NPT (E1, E2, E6)

- Kernel `hv_ept_pmap_create` (0xffffff80003c69f0): `pmap_create_options(task ledger (task+0x328), 0, 3 =
  64BIT|EPT)`, returns the pmap and its root PA (pmap+0x60).
- `hv_vmx_space_t::init_space` (0xcd73): EPT_VPID_CAP bit21 -> A/D (space+0x28), bit0 -> space+0x29, MBE flag
  +0x2a; `hv_ept_pmap_create`; `vm_map_create(pmap, 0, 1<<48, pageable)`; `vm_map_disable_hole_optimization`;
  EPTP = root | 0x1e | (A/D << 6). `map` (0xcbc9): uva+size <= 2^47, gpa+size <= 2^48, flag bit3 needs MBE;
  `mach_vm_remap` task map -> guest map, then `_protect`. `ept_fault` (0xca44): `vm_fault` on the guest map.
- Exports (E6): Private has `hv_*`, `hv_ept_pmap_create`, `hv_io_notifier_grp_*`, `hv_disable`, `cs_*`,
  `proc_sdk`, `mp_cpus_call`/`kick`, `thread_set_no_smt`, `mach_vm_remap`, `vm_fault`, `vm_map_create`,
  `vm_map_disable_hole_optimization`; Unsupported has `get_task_map`, `get_task_pmap`, `mp_rendezvous(_no_intrs)`,
  `pmap_find_phys`, `tsc_get_info`; Mach has `host_vmxon/off`. `pmap_create_options`/`pmap_enter` are not exported.
- The EPT pmap writes EPT-format PTEs (R/W/X bits 0–2, memtype 3–5), not x86-64 PTEs, so AMD NPT cannot walk it.
  An SVM backend needs its own NPT tables and a page-lifetime scheme (wire on map, or a fault/notification path).
  **OPEN** design question for the architect.

## RyzenHV vs AppleHV (E7, `HvFrontend.cpp`)

Same: RW/RO slot sizes and offsets (lines 115–122: 0xE18/0x6D8, 0x7d0, 0xc50, 0x2f0, 0x300, 0xc80, 0xe8, 0xf1,
0x3d9, 0x6c1), 0x118-B info block (line 123), error codes 0xfae94001–06 (108–112), registration through
`hv_set_traps`/`hv_set_callbacks` (1397–1418), slot table.

Differs or lacks:
1. Tables registered with 16 entries (`kTraps`, 1397/1401) vs Apple's 14; indices 14/15 do not exist in Apple's ABI.
2. Stubs (HV_UNSUPPORTED): task 2/3 (spaces), 8/9 (PIO notifiers), 10/11 (in-kernel APIC/IOAPIC/ATPIC/MSI);
   thread 6 (set_space), 8 (shadow access), 13 (vcpua requests). `hv_vm_create` with HV_VM_ACCEL_APIC cannot work.
3. run_until ignores the deadline (`tVcpuRun` 923); Apple honours it with the preemption timer or returns
   HV_UNSUPPORTED.
4. Callbacks (around 1256–1259): all no-op except task_destroy; no thread_destroy cleanup, no dispatch/preempt
   state save, no suspend/resume clock update.
5. No commpage clock semantics confirmed (info+0x110 page allocated as md[2]; **PARTIAL**, contents not checked).
   `kern.hv.*` sysctls absent.
6. No client policy: no entitlement check, no HV_DENIED, no `hv_disable` check, no mitigation flags.
7. Caps are a constant table (`kCaps[17]`, 126; copied in vmCreate 337) instead of real capability words; vCPU
   options (ACCEL_RDPMC/TSC_RELATIVE) handling not checked (**PARTIAL**, `tVcpuCreate` 411).
8. `xsaveBytes` (230) uses CPUID.0xD.0:ECX clamped to 0x240..0x4000 with fallback 0x340, no 0x40 rounding; Apple
   rounds to 0x40.
9. Workarounds outside Apple's path (not to be taken, F-0002): releases Apple's traps/callbacks, writes
   `hv_support_available` via an address decoded from `hv_get_support` (`gSupportPtr`), in-memory patching of client
   processes (HyperKit, Parallels flags at lines ~175–176), V_TPR emulation of the TPR shadow with `set_apic_address`
   answering success.
10. thread trap names 3/4 swapped in `kThreadNames` (table order itself correct).
11. Read-slot/cap-write paths (`tReadSlot` 535, `tCapWrite` 579) not compared bit for bit (**PARTIAL**).

Why VZ/UTM likely fail on 26.7.1 (hypothesis, not tested): VZ needs run_until with exact control defaults, the TPR
shadow and correct cap words; UTM/QEMU needs `kern.hv_support` (only RyzenHV's hack sets it). Confirm with bench logs.
**Answered for the sysctl (2026-12-08):** QEMU doesn't read it. UTM's new-VM wizard does, through
`VZVirtualMachine.isSupported` (ADR-0004 §2 item 1).

## Open questions (next checks)

1. VZ entitlement path (`com.apple.private.hypervisor` vs Q3 check): full entitlements + string search.
   **Closed** by A0c Q2: a codesign dump of the VZ XPC on the bench shows `com.apple.security.hypervisor`, the
   entitlement AppleHV's `vm_create` checks for SDK > 10.15. `com.apple.private.hypervisor` is unused on x86.
2. Bodies of dispatch / preempt / thread_destroy / volatile_state callbacks (E1). **Closed** by A0b B2.
3. `vmx_cap_constraints` semantics; how restricted caps (cfg+0x28..0x48) derive from them. **Closed** by A0b B9.
4. Public name of 0xfae94008. **Closed** by A0c Q4: `HV_FAULT` in the MacOSX26.5.sdk Hypervisor headers. amdhv
   @627b9f1 uses the same name (`kext/Source/core/Frontend.cpp:119`).
5. NPT page lifetime given the EPT pmap is unusable and `pmap_create_options` is unexported. **Answered by design**
   in ADR-0004 §4.7: our own NPT pages, guest pages pinned lazily at first touch through `IOMemoryDescriptor`, a
   global budget, and the downgrade protocol before any pin is dropped. Prior art: AMDVirt @84c6a49
   (`kext/Source/Vm.cpp:84-124`) pins 2 MiB chunks at first touch under a global limit of half of RAM, with clock
   eviction. Reclaim under pressure is A3.
6. How an AMD backend should set `hv_support_available` (not exported; xnu sets it from CPUID.VMX) without a
   workaround: needs an architect decision. **Decided** in ADR-0004 §3.2 and §3.2.1 (reviewed: platform enablement,
   under conditions).
7. QEMU hvf facts from public source; RyzenHV items marked PARTIAL above. **Partly closed:** QEMU master calls
   `hv_vm_create(HV_VM_DEFAULT)` (`target/i386/hvf/hvf.c`, direct fetch, 2026-12-07; ADR-0004 §2, §4.3). The
   RyzenHV PARTIAL items stay open.

## A0b (2026-12-07): callbacks, call sites, EPT on AMD, symbols, mitigations

Read-only RE on the Dell with `llvm-objdump -d`/`llvm-nm -m` (LLVM 23) on E1 (AppleHV 3D8ED9BA-...) and E2 (KDK kernel
1291D44A-..., equal to the bench `kern.uuid`). Kernel function names come from `kernel.dSYM` (E2d), because many
callers are static. AppleHV offsets are file offsets; kernel addresses are unslid VMAs. External call targets in
AppleHV were resolved from its extern relocations. No Apple bytes copied; pseudocode is paraphrased.

### B1. AppleHVClient (E1): it does not exist, so the property is vestigial

- AppleHV defines no `AppleHVClient` class: no symbol, no metaclass, and no `AppleHVClient` string in the binary. The
  string occurs only in the Info.plist personality. The kernel has no such string either.
- Vtable `AppleHV` (0x143c0) overrides only `free` (+0x90, 0x2cf0), `start` (+0x5c0, 0xf9b0) and `stop` (+0x5c8,
  0x2d2c). `newUserClient` (+0x770 and +0x778) are extern relocations to `IOService::newUserClient`, i.e. inherited.
  The default `IOService::newUserClient` reads `IOUserClientClass` and allocates the class by name, which fails, so
  `IOServiceOpen` on AppleHV cannot succeed (the return code is the generic xnu path; not traced, **OPEN**, low value).
- No externalMethod selectors and no open-time checks exist. All policy sits in task trap 0 (Q3).
- Clients: HVF (E4) imports no IOKit at all. VZ (E5) uses `IOServiceOpen`, but its matching strings are USB, PCI,
  HID and AES classes, never AppleHV. **Conclusion:** the HV API never needs a user client, so a replacement may keep
  or drop the `IOUserClientClass` key. Keeping it gives the same observable result.

### B2. Callback bodies (E1)

| Callback (offset) | Does | Locks |
|---|---|---|
| `hv_callback_dispatch(target)` (0x6c86) | `VMPTRLD` vcpu+0x90 (VMCS PA). If `dr_mode` (vcpu+0x390) == 1: `save_host_load_guest_dr_state` (0x3ffc) | none |
| `hv_callback_preempt` (0x6cb2) -> `preempt()` (0x409a) | `VMCLEAR` vcpu+0x90, plus the shadow VMCS vcpu+0xb8 if set. Clears the launched flag vcpu+0x385 (next entry uses VMLAUNCH). If `dr_mode` == 1: `save_guest_load_host_dr_state` (0x40e2) | none |
| `hv_callback_thread_destroy` (0x6cbc) -> `thread_destroy()` (0x419e) | `VMCLEAR` VMCS and shadow; `vm->remove_vcpu(id)` (0x200e); `release()` (vtable +0x28) | `remove_vcpu` takes the VM IOLock (vm+0x2e0): clears slot vm+0x250[id], sets vm+0x40[id] = -1, decrements vm+0x258, clears the active bit vm+0x2d8 |
| `hv_callback_volatile_state(target, state)` (0x6cc6) | Only `HV_DEBUG_STATE` (0): host DRs volatile (vcpu+0x38d = 1); `dr_mode = (vcpu+0x38e & 1) ? 2 : 0` | none; writes vCPU fields from whichever thread calls `thread_set_state` |
| `hv_vmx_vm_t::hv_callback_task_destroy(target)` (0x1bf0) | If registered (vm+0x1c bit0): under the AppleHV lock `deregister_vm(get_id())`, `vm_free()`; then `release()` | AppleHV global IOLock (`_hv->lock`) |
| suspend: `AppleHV::suspend_handler` (0x28ea) | Clock update (Q2), then each active VM `hv_vmx_vm_t::suspend(tsc)` (0x1fb2): atomically zeroes vm+0x2a0 (meaning **OPEN**). For each active vCPU, `hv_vmx_vcpu_t::suspend` (0x6068): unless TSC_RELATIVE (vcpu+0x18 bit1) or already suspended (vcpu+0x38c), it saves guest TSC = tsc + offset(vcpu+0x190) to vcpu+0x188, then marks the vCPU suspended | no lock taken (correct: runs with interrupts off, see B3) |

- DR model: `dr_mode` 0 means guest DRs are not live (MOV-DR exits). 1 means a lazy swap at dispatch/preempt:
  host DR0-3/6/7 go to vcpu+0x140..0x178 and guest DR0-3 come from rw+0xdc8..0xde0. Writes are skipped when the
  value is unchanged; DR7 is restored only if != 0x400. On preempt the guest DRs are copied back to rw+0xdc8.., DR6
  to rw+0xdf8 and vcpu+0x180, and ro+0xe8 bit0 is set. Mode 2 is used when the host thread owns DR state
  (`validate_dr_state` 0x420c: mode = guest-DR-enabled ? 1 + host-volatile : 0).
- **None of the callbacks touch FPU/XSAVE, MSRs or VMCS host-state fields.** Those are handled per entry inside
  `run` (A0 Q5). Callbacks handle only VMCS currency (load/clear) and debug registers. SVM translation: dispatch and
  preempt only need a DR swap (no per-CPU VMCS currency on AMD). The VMSAVE/VMLOAD host state and the per-CPU
  host-save area are per entry. thread_destroy and task_destroy need lifetime handling only.

### B3. Kernel call sites of `hv_callbacks` (E2, slot = `_hv_callbacks` 0xffffff8000dfce50 + 8*i)

| Slot | Call site (dSYM name + offset) | Caller chain | Context | NULL check of slot |
|---|---|---|---|---|
| dispatch (+0x00) | `machine_switch_context+0xc3`, `machine_stack_handoff+0xa7` | `thread_invoke+0x4b8` / `stack_handoff+0x5` | Current CPU, during the context switch, after `fpu_switch_context` and `act_machine_switch_pcb`, before `Switch_context`. Interrupts and preemption disabled (splsched in `thread_invoke`, xnu sched_prim.c; not re-proved in the binary) | **no**: only `new_thread->hv_thread_target` (thread+0x6f0) != NULL is tested |
| preempt (+0x08) | `machine_switch_context+0x22`, `machine_stack_handoff+0x19` | same | Same CPU, first action of the switch, before the FPU switch. Runs on **every** switch-out (block, yield, preemption) | no (target test only) |
| suspend (+0x10) | `acpi_sleep_kernel+0x119`; also `hv_suspend` (0xffffff80003ffff0, tail jump, no callers) | platform sleep | Boot CPU. Before it: every other CPU forced off via `pmDispatch->exitHaltToOff` (+0x98) in a loop, `lapic_shutdown`, `kptimer_stop_curcpu`, `pmDispatch->pmTimerStateSave` (+0x80). Interrupts off per the xnu acpi.c contract (no `cli` inside this function, **OPEN** in the binary) | **no**: only `hv_callbacks_enabled` (static 0xffffff8000ebae40) == 1 |
| thread_destroy (+0x18) | `machine_thread_destroy+0x1d`, then target cleared | `thread_deallocate_complete+0x1ca`, `thread_create_internal+0x3c2` (error path) | Any thread and CPU, preemptible (last reference drop) | no (target test only) |
| task_destroy (+0x20) | `machine_task_terminate+0x23`, then task+0x5e8 cleared | `task_deallocate_internal+0x11a`, `task_complete_halt+0x5b` (exec) | Any thread, preemptible | no (task target test only) |
| volatile_state (+0x28) | `set_debug_state64+0x5b`, arg `HV_DEBUG_STATE` | `machine_thread_set_state+0x1b8` (x86_DEBUG_STATE64, first allocation of `machine.ids`) | Thread doing `thread_set_state`; the target thread may be another one and may be running. Preemptible (after `zalloc`, before the pcb spinlock) | no (target test only) |
| resume (+0x30) | `acpi_sleep_kernel+0x29f`; also `hv_resume` (no callers) | wake | Boot CPU after `init_fpu`/`xcpm_init`, before `IOCPURunPlatformActiveActions`; other CPUs still off | **yes**: `enabled && resume != NULL` |
| memory_pressure (+0x38) | **no call site anywhere.** Only written by `hv_set_callbacks` (+0x28) and zeroed by `hv_release_callbacks` (+0x15; the 25G241 build also zeroes +0x38, unlike the public source) | - | - | n/a: NULL is safe |

Consequences for a backend: dispatch, preempt, thread_destroy, task_destroy and volatile_state must be non-NULL once
any thread or task target is set. suspend must be non-NULL whenever callbacks are registered. resume and
memory_pressure may be NULL. `hv_set_callbacks` stores the struct only if not already enabled (mutex `hv_support_lck_mtx`).

### B4. EPT pmap on AMD (E2): an SVM backend must never create one

- `hv_ept_pmap_create` itself runs no VMX instruction (`pmap_create_options(..., 3)`). On AMD `pmap_init+0x490`
  sees `vmx_hv_support() == 0`, skips MSR 0x48c and uses the default EPT PTE template 0x1e (no A/D).
- The kernel's only INVEPT is static `invept` (0xffffff80003c66c0, INVEPT type 1, descriptor `{eptp, 0}`). Its only
  user is `pmap_flush_tlbs` (0xffffff80003c5e30). On entry it tests `pmap+0x40` (pm_cr3). If 0 (an EPT pmap) it
  jumps to +0x5f2 and calls `mp_cpus_call1(all CPUs, ASYNC, invept, pmap+0x60 eptp)` (+0x614), whatever the flush
  options.
- `pmap_flush_tlbs` callers: `pmap_enter_options` (3), `pmap_page_protect_options` (4), `pmap_protect_options`,
  `pmap_remove_range_options`, `phys_attribute_clear`, `pmap_unnest`, `pmap_update_cache_attributes_locked`,
  `pmap_map_bd`, and `pmap_destroy` (on the last reference, unconditional, `pmap_destroy+0x69`).
- **Conclusion:** on AMD any remove, protect or replace of a mapping, or even destroying an empty EPT pmap (its
  `vm_map` teardown), IPIs every CPU to INVEPT, which raises #UD -> panic. A backend that creates an EPT pmap is
  unsafe. NPT tables must be backend-owned (A0 Q8 open item 5 stands).

### B5. VMX state the kernel touches by itself (E2)

- `vmx_cpu_init` (0xffffff80003ff460; from `cpu_start+0x69`, `cpu_machine_init+0x5f`): MSR 0x3a and CR4.VMXE only
  if CPUID.1:ECX.VMX (bit 37). Otherwise it just sets the per-CPU `specs` flags (+0x1548, +0x154c = 0). Inert on AMD.
- `vmx_suspend` (0xffffff80003ff910; from `processor_offline+0xad`, `machine_processor_shutdown+0x13`,
  `acpi_hibernate+0x1d2`): returns if `vmx_use_count == 0` or per-CPU `vmx_on` (+0x1550) != 1. Inert without
  `host_vmxon`.
- `vmx_resume` (0xffffff80003ff970; from `do_init_slave+0xac`, `acpi_sleep_kernel+0x206`): MSR 0x3a and CR4 only
  under CPUID.VMX; VMXON only if `vmx_use_count != 0`. Inert on AMD.
- `host_vmxon` (0xffffff80003ff550) on AMD returns 1 (VMX_UNSUPPORTED) before any VMXON: it scans per-CPU
  `vmx_present` (+0x154c, 0 on AMD). An SVM backend must not call it.
- Every VMX/SVM opcode in the kernel: `__vmxon`/`__vmxoff` (above only); `invept` (B4); `vmread` in
  `dtrace_getvmreg` (only from `dtrace_dif_variable` for a DTrace `vmregs[]` read, fault-tolerant per xnu
  dtrace_isa.c, not checked in the binary); `vmcall` in `hvg_hcall_*`, `hw_lck_ticket_unlock_kick_pv`,
  `sysctl_get_bootsessionuuid`, `dtrace_livedump`, gated by `hvg_is_hcall_available` (CPUID hypervisor bit) or by
  paravirt-lock enablement. None run unprompted on bare-metal AMD. No SVM opcodes at all.
- `hv_support_available` is written once, in `kernel_bootstrap_thread+0x4b5` (inlined `hv_support_init`) from
  `vmx_hv_support()` (CPUID.VMX && 0x480 bit55 && 0x48e/0x48b checks). It stays 0 on AMD.

### B6. Symbols and KPIs

| Symbol | Kernel nlist (E2) |
|---|---|
| `_hv_support_available` 0xffffff8000e296d0, `_hv_disable` 0xffffff8000e296d4, `_pmDispatch` 0xffffff8000e01ba8, `_pmInitDone` 0xffffff8000e01bb0, `_hv_callbacks` 0xffffff8000dfce50 | all `(__DATA,__common) external` |
| `_hv_get_support`, `_hv_set_traps`, `_hv_set_callbacks`, `_hv_release_traps`, `_hv_release_callbacks`, `_mp_cpus_call`, `_mp_cpus_kick`, `_vm_fault`, `_pmap_find_phys`, `_cpu_number`, `_thread_call_allocate_with_options`/`_enter_delayed`/`_cancel_wait`/`_free`, `_thread_set_no_smt`, `_sysctl_register_oid` | `(__TEXT,__text) external`; `_sysctl__kern_children` `(__DATA_CONST,__const) external` |

- "external" in the kernel nlist is not KPI export; the symbol sets decide that. **The KDK System.kext symbol sets
  are not on the Dell** (`temp/cpu-re` holds only kernel, dSYM, AppleHV, IOPlatformPluginFamily). The set-level
  facts in A0 Q8 (E6, read on the Mac) stand: Private has `hv_*`, `mp_cpus_call/kick`, `vm_fault`,
  `thread_set_no_smt`, `hv_disable`; Unsupported has `pmap_find_phys`. **OPEN:** the set for `_cpu_number` and
  `_thread_call_*` (expected Unsupported and Mach), and whether `_hv_support_available`, `_pmDispatch` and
  `_pmInitDone` are in any set (A0 says `hv_support_available` is not). Check with `nm` on the Mac's
  `/System/Library/Extensions/System.kext/PlugIns/{Private,Unsupported,Mach,BSDKernel}.kext`, or with the public
  xnu `config/{Private,Unsupported,Mach,BSDKernel}.exports` (not fetched).
- Proof by linkage: AppleHV (libraries bsd, iokit, libkern, mach, private, unsupported 14.0, sandbox 300.0)
  imports `cpu_number`, `thread_call_allocate_with_options`, `thread_call_cancel_wait`,
  `thread_call_enter_delayed`, `thread_call_free`, `mp_cpus_call`, `mp_cpus_kick`, `mp_rendezvous_no_intrs`,
  `vm_fault`, `hv_release_traps`, `hv_release_callbacks`, `hv_get_volatile_state`, `hv_ast_pending`,
  `thread_set_no_smt`, `tsc_get_info`, `cpuid_features`, `cpuid_info`. Each therefore resolves in that union. Not
  imported: `hv_get_support`, `pmap_find_phys`, `mp_cpus_call1`.
- `kern.hv` sysctl: AppleHV defines its own node `_sysctl__kern_hv` (0x16220) with parent `sysctl__kern_children`
  (extern reloc at 0x16220), children lists `_sysctl__kern_hv_children` and `_hv_clock_children`. It registers each
  OID with `sysctl_register_oid` (0x2ca2..), removes them with `sysctl_unregister_oid`, and uses the handlers
  `sysctl_handle_int`/`_quad`. Imports: `_sysctl__kern_children`, `_sysctl_register_oid`, `_sysctl_unregister_oid`,
  `_sysctl_handle_int`, `_sysctl_handle_quad` (bsd KPI per xnu BSDKernel.exports, set not verified here). The kernel
  has no `kern.hv` node of its own, so the kext name is free once AppleHV is absent. It does have
  `kern.hv_support`, `kern.hv_disable` (`_sysctl__kern_hv_disable` 0xffffff8000f083c8), `kern.hv_vmm_present` and
  `kern.hvg.*`.

### B7. Mitigations (E1)

`AppleHV::init_mitigations` (0x2bd2) reads CPUID.7.0:EDX:

| Bit | Supported if | Effect (where) |
|---|---|---|
| 0x01 | EDX[28] L1D_FLUSH, and not ARCH_CAPABILITIES (0x10a) bit3 SKIP_L1DFL_VMENTRY | VM-entry MSR-load entry `IA32_FLUSH_CMD (0x10b) = 1`: **L1D flush on every VM entry** (L1TF) (`init_msrs_for_mitigations` 0x6b44) |
| 0x02 | EDX[26] IBRS/IBPB | VM-exit MSR-load `IA32_PRED_CMD (0x49) = 1`: **IBPB on every VM exit** (0x6c11) |
| 0x04 | EDX[27] STIBP | Guest-entry `SPEC_CTRL (0x48) = host \| STIBP(bit1)`; the exit load restores host & ~bit (0x6b81) |
| 0x08 | EDX[26] IBRS/IBPB | Same with `IBRS (bit0)` while in the guest. **Off by default:** the boot-arg default 0x3f masks bit 3 out (`& ~8`) |
| 0x10 | ARCH_CAPABILITIES bit1 IBRS_ALL (enhanced IBRS) | **informational only:** never consumed per VM. Cleared by the 0x2f client mask and ignored by the disable-entitlement check |
| 0x20 | always | `thread_set_no_smt(true)` on the vCPU thread in `init_with_options` (0x10d34): **no SMT sibling co-scheduling** |

- Global `hv_vmx_mitigations` = boot-arg `hv_migs` (default 0x3f -> supported & ~0x8) & supported. A negative
  boot-arg value skips the supported mask. `hv_vmx_supported_mitigations` = detected | 0x20. No MDS/VERW or RSB bit
  exists. Per-VM copy at vm+0x2a8 (A0 Q3).
- AMD mapping (design note, not Apple behaviour): CPUID.7 EDX[26..29] are Intel-only, so AppleHV logic on AMD would
  give supported = 0x20. AMD exposes IBPB/STIBP/IBRS in CPUID 0x80000008 EBX. A backend must decide its own
  supported mask (architect).

### B8. `hv_disable` and `thread_set_no_smt` (E1)

- `hv_disable`: one GOT slot (0x14028), one reader: `TASK_TRAP_vm_create` 0x8cb. After the entitlement policy it
  returns HV_DENIED 0xfae94007 if nonzero (A0 Q3). The kernel exposes it as `kern.hv_disable`.
- `thread_set_no_smt`: one call, `hv_vmx_vcpu_t::init_with_options` 0x10d34, argument 1, when vm+0x2a8 & 0x20,
  on the creating (vCPU) thread right after `init_vmcs`.

### B9. `vmx_cap_constraints` semantics (resolves A0 open item 3)

`restrict_capabilities` (0x1b48)(out, true_msr, legacy_msr, c). With hi = c>>32 and lo = (u32)c, per bit:
- in hi and lo: hardware value kept (client-configurable);
- in hi only: allowed0 |= bit (**forced 1**);
- in neither: pinned to the legacy MSR default-1 value (pin/proc/exit/entry). For proc2 (inline at 0xf56d) the bit
  is forced 0. In every word lo is a subset of hi.
- It fails (vm_create HV_ERROR) if the result has allowed0 & ~allowed1. On the CPU models in
  `ERRATA_preemption_timer` (0x13da, CPUID.1 signature>>4 in {0x106a, 0x106e, 0x2065, 0x206e}: Nehalem/Westmere) pin bit 6
  and exit bit 22 (preemption timer) are masked first.

| Word (MSR) | forced 1 | configurable |
|---|---|---|
| pin (0x481/0x48d) | 0 ext-int exit, 3 NMI exit, 5 virtual NMI (+ legacy default1 bits 1,2,4) | 6 preemption timer |
| proc (0x482/0x48e) | 3 TSC offset, 11 RDPMC exit, 24 uncond. I/O exit, 28 MSR bitmaps, 31 secondary | 2,7,9,10,12,15,16,19-23,27,29,30 |
| proc2 (0x48b) | 1 EPT, 5 VPID, 7 unrestricted guest | 0,2,3,6,8,10,11,12,14,16,20,22,25 |
| exit (0x483/0x48f) | 2 save debug, 9 host 64-bit, 21 load EFER | 12 load PERF_GLOBAL_CTRL, 20 save EFER, 22 save preemption timer |
| entry (0x484/0x490) | 2 load debug, 15 load EFER | 9 IA-32e guest, 13 load PERF_GLOBAL_CTRL |

**Correction to Q5:** `vcpu_if_config` +0x28..+0x48 is pin, proc, proc2, **entry (+0x40), exit (+0x48)**, matching
the HV_VMX_CAP index order (static_init 0xf65d..0xf69c). The internal `vmx_capabilities`/constraints arrays use the
order pin, proc, proc2, exit, entry.

### A0b open items

1. Interrupt state at the suspend call site: no `cli` in `acpi_sleep_kernel`; check its caller in the binary.
2. KPI set membership of `cpu_number`, `thread_call_*`, `sysctl_*`, and confirm that `hv_support_available`,
   `pmDispatch` and `pmInitDone` are not exported (needs the Mac symbol sets or the public xnu `config/*.exports`).
3. Meaning of vm+0x2a0 (zeroed at suspend) and vcpu+0x188 consumer on resume (expected: TSC offset re-base on next run).
4. Exact `IOService::newUserClient` failure code when `IOUserClientClass` names a missing class (does not matter
   for parity).
