# ADR-0004: Hypervisor.framework on AMD SVM: RyzentoshCPUHV on Apple's `hv_support_kext` path (A1/A2)

- Status: **proposed**. §3 needs a parity ruling by the reviewer (a different model: claude-fable-5-2) before any
  code. Accepted after that review and the A1 candidate boot.
- Date: 2026-12-07
- Deciders: Ryzentosh-CPU Lead (claude-opus-5-5/max), Root Orchestrator. Parity ruling on §3: the reviewer.
- Issue: ownback/Ryzentosh#14, track A. Plan: [PHASE2-PLAN.md](../PHASE2-PLAN.md) (A1/A2).
- Evidence: [F-0002](../FINDINGS.md), [A0/A0b](../re/A0-applehv-hvf-abi.md) (kernel + AppleHV),
  [A0c](../re/A0c-vz-hvf-bench.md) (frameworks on the bench),
  [kern.hv_support consumers](../../Research/notes/2026-12-07-kern-hv-support-consumers.md) (web, cited).
- Order: A1 code starts after B1 (ADR-0002) has passed its candidate boot. One EFI change at a time.

## 1. Context

On a real Intel Mac the hypervisor stack is:

| Layer | What it is | Interface |
|---|---|---|
| Clients | Virtualization.framework (its XPC service `com.apple.Virtualization.VirtualMachine`), QEMU `-accel hvf` (UTM), Docker Desktop (through VZ), VirtualBox 7 (NEM), Parallels, VMware | Hypervisor.framework public API |
| Hypervisor.framework | User-space library, unmodified, no kernel check of its own (A0 Q6) | `syscall(0x3000000 \| n)`: machdep calls 0 (task trap) and 1 (thread trap), `edi` = index, `rsi` = argument |
| xnu `hv_support_kext` | Exported registration point: `hv_set_traps`, `hv_set_callbacks`, targets, `hv_ast_pending`, `hv_io_notifier_grp_*`, `hv_trace_guest_*` (kpi.private). `kern.hv_support` = `hv_support_available`, set once at boot by `hv_support_init()` from `vmx_hv_support()` (CPUID.1:ECX.VMX + EPT + unrestricted guest) | in-kernel |
| AppleHV.kext | Apple's backend: Intel VMX + EPT, in-kernel LAPIC/IOAPIC/ATPIC. Personality: `IOResources`, `IOResourceMatch` "IOKit", `IOMatchCategory` "AppleHV", no `IOProbeScore` (0). `start()` registers 14 task and 14 thread traps and the callbacks unconditionally (no VMX check), maps a clock commpage, creates `kern.hv.*` | `hv_set_traps`/`hv_set_callbacks` |

On this machine (Ryzen 9 7900X3D, 25G241) AppleHV loads and owns both trap tables, but its `static_init` requires
CPUID.VMX, so **every `hv_vm_create` fails with HV_ERROR**, and xnu reports **`kern.hv_support: 0`** (bench,
2026-12-07). The compatibility matrix row "Hypervisor.framework" is 🔴: no VZ guest, no QEMU/UTM with HVF, no Docker
Desktop.

RyzenHV (MIT, `repositories/ryzen-hypervisor.framework` @99627c6) shows the way in: its native mode registers its own
tables through the same exported calls, and its core emulates a VMCS on top of a VMCB, which is required because the
x86 Hypervisor.framework ABI is VMX-shaped. Its shipped extras are workarounds (F-0002): run-time eviction of AppleHV,
`kern.hv_support` written from a LaunchDaemon after login through an address decoded from `hv_get_support()`'s machine
code, in-memory patching of client processes, per-process special cases, no entitlement check. It was verified by its
author on a Ryzen 7 5800H with macOS 15.8.1 only; on 26.x its issues report VZ crashes and UTM boot loops.

This ADR decides how RyzentoshCPU provides the backend the parity way.

## 2. Parity target: what a real Mac does

A real Intel Mac whose CPU has VT-x with EPT and unrestricted guest (every Intel Mac that runs Tahoe):

1. **`kern.hv_support` reads 1 from boot**, before any user process runs. Apple documents this sysctl as *the* way
   to find out whether the API is available: "At runtime, determine whether the Hypervisor APIs are available on a
   particular machine with the sysctl command, passing `kern.hv_support` as an argument"
   (developer.apple.com/documentation/hypervisor, cited in the research note). Apple's own Virtualization.framework
   depends on it: `+[VZVirtualMachine isSupported]` is true only if `sysctlbyname("kern.hv_support")` returns non-zero,
   and `-[VZVirtualMachineConfiguration validateWithError:]` repeats the check and fails every configuration with
   `VZErrorInvalidVirtualMachineConfiguration` otherwise, in the app's process, before the VZ XPC service starts (A0c
   Q1). So with 0 no VZ guest can start at all. libvirt's HVF probe and Docker's diagnostics read it too; RyzenHV's
   author found QEMU builds and Parallels refusing without it (NATIVE.md). Hypervisor.framework itself never reads it,
   and current QEMU master calls `hv_vm_create` directly (`target/i386/hvf/hvf.c`).
2. **Unmodified Hypervisor.framework works** for clients that pass AppleHV's policy (§4.12): VM/vCPU lifecycle,
   memory map/unmap/protect, address spaces, register/VMCS/MSR access, run and run-until, interrupts from other
   threads, TSC sync, PIO notifiers, and with `HV_VM_ACCEL_APIC` the in-kernel APIC.
3. **The exact kernel ABI** recorded in A0: 14 task + 14 thread traps with Apple's argument structs and error codes,
   the 0x118-byte create info, the shared RW/RO vCPU regions with Apple's offsets, the clock commpage, `kern.hv.*`.
4. **Unentitled or disabled use is refused** (HV_DENIED), and a VM's resources go away when its task exits.
5. **Virtualization.framework Linux guests run**, QEMU/UTM `-accel hvf` runs a Linux guest, Docker Desktop's VZ
   backend runs.
6. VMs survive system sleep/wake.

Out of reach for hardware reasons (F-0002, hardware locked): apps that refuse a non-Intel CPUID before they ever call
the API (HyperKit, Parallels, VMware). Making them work would mean patching them, which is a workaround. They stay
unsupported and the matrix says so.

## 3. The two questions for the reviewer

The Orchestrator asked for the parity-vs-workaround argument to be written out for these two mechanisms, for the
reviewer to rule on. The Lead's position is stated at the end of each; the reviewer decides.

### 3.1 Holding AppleHV's match category on IOResources

**Facts.**
- AppleHV's personality: `IOProviderClass` IOResources, `IOResourceMatch` "IOKit", `IOMatchCategory` "AppleHV",
  no `IOProbeScore` (0), `IOUserClientClass` AppleHVClient (KDK 25G241 Info.plist). That class doesn't exist in the
  binary and nothing opens the service (A0b B1, A0c Q3): the machdep traps are the whole user/kernel interface.
- AppleHV is loaded from the **System KC** (load tag 128 on the bench, A0c Q5), so its personality is a non-boot one.
- IOKit attaches at most one driver per match category on a provider. In xnu's `IOService::probeCandidates`
  (public `iokit/Kernel/IOService.cpp`, xnu main): a personality whose category already has a client is skipped
  (`copyClientWithCategory` → `categoryConsumed` → `break`). The only exception is a *replacement* of a boot-matched
  driver by a non-boot personality, and `canTerminateForReplacement()` allows that only when the existing driver opts
  in with `IOPrimaryDriverTerminateOptions` (plus the IOMedia-hiding boot mode). We don't set that property, so a
  later AppleHV personality (System KC) is skipped.
- Personalities matched in the same pass are started best score first, until one starts ("start the best (until
  success) of each category"). If our `probe()` declines, the next candidate (AppleHV) is started.
- `hv_set_traps` refuses a second registration (`trap_count != 0` → KERN_FAILURE); there's one trap table per kind
  system-wide. So exactly one backend can exist, and whoever starts first in the category holds it.

**Mechanism.** `RyzentoshCPUHV` (§4.1) matches IOResources with the same `IOResourceMatch` and `IOMatchCategory`
and `IOProbeScore` 1000. OpenCore injects it into the Boot KC, so it is in the catalogue for the first matching pass.
Its `probe()` accepts only an AMD CPU with usable SVM (§4.2). AppleHV then never starts and never loads. Nothing is
evicted, released or patched at run time.

**Alternatives.**
| | Mechanism | Verdict |
|---|---|---|
| a | Hold the category (above) | IOKit's own arbitration; the same mechanism as the v0.1 MCE block (ADR-0001 §5, accepted) |
| b | Let AppleHV start, then `hv_release_traps`/`hv_release_callbacks` its live registration and register ours (RyzenHV) | Mutates another driver's state behind its back; AppleHV keeps its sysctls, globals and commpage; a window where AppleHV's callbacks can run against our targets; depends on AppleHV internals. **Workaround.** |
| c | OpenCore `Kernel/Block` of AppleHV | A config-level exclusion of an Apple kext; OpenCore can only block in the Boot KC, and AppleHV has no `OSBundleRequired` (System KC); no CPU-capability check. Worse than (a) |
| d | Leave AppleHV and provide nothing | Fails the parity target |

**Argument.**
- Apple uses `IOMatchCategory` plus `IOProbeScore` to pick the platform-appropriate implementation of one service
  where several personalities could serve it (for example the CPU platform plugins on CPU0: X86PlatformPlugin wins by
  score, F-0003). A real Intel Mac has AppleHV in this category because AppleHV is the backend for its CPU. On this
  platform the backend for the CPU is ours, and IOKit's documented rule selects it.
- AppleHV on AMD is a driver that registers a trap table it can never serve. Holding the category changes nothing a
  real Mac would observe except that the backend now works.
- Fallback is honest: when SVM is unusable (BIOS off, CPU features missing) `probe()` declines, AppleHV starts as it
  does today, and the machine behaves like a Mac whose CPU lacks VT-x (`kern.hv_support` 0, `hv_vm_create` fails).
- None of the parity rule's listed workarounds applies: no script, daemon, timing, boot-arg or run-time patch.

**Residual risks.** A future AppleHV with a higher `IOProbeScore` or the replacement opt-in would win; macOS is
pinned to 25G241 and the test plan checks the attached driver on every candidate (§9 T1). If both are ever started in
one pass, AppleHV's `probe()` may run (it has none of its own) but it is not started.

**Lead's position: a parity path**, the same class of decision the reviewer accepted for the MCE block.

### 3.2 Publishing `kern.hv_support` (writing `hv_support_available`)

**Facts.**
- `kern.hv_support` is `SYSCTL_INT(_kern, OID_AUTO, hv_support, CTLFLAG_KERN | CTLFLAG_RD | CTLFLAG_LOCKED,
  &hv_support_available, 0, "")` (`bsd/kern/kern_sysctl.c`). The variable is a plain `int` in
  `osfmk/kern/hv_support_kext.c`, set once by `hv_support_init()` = `vmx_hv_support()` on x86. On AMD the CPUID.VMX
  test fails first, so it is 0. The exported reader `hv_get_support()` returns it. Neither xnu nor AppleHV reads it to
  decide anything else; the trap path doesn't check it (A0).
- It is **not exported** to kexts; it is an external symbol in the kernel's symbol table, in `(__DATA,__common)`,
  i.e. ordinary writable data (A0b B6; the running kernel's UUID equals the KDK's).
- Who reads it: Apple's documentation tells every client to (§2 item 1), and **Virtualization.framework refuses every
  configuration while it is 0** (A0c Q1), so Docker Desktop's and UTM's VZ backends can't start either. Docker's
  troubleshooting and libvirt's probe read it; RyzenHV's author reports QEMU builds and Parallels refusing without it.
- There is no KPI, boot-arg or sysctl write path for it (`CTLFLAG_RD`).

**Mechanism.** At `start()`, after the BSP's SVM probe passed (§4.2) and both trap tables and the callbacks are
registered, the kext resolves `_hv_support_available` **by name from the kernel's own symbol table** (Lilu
`KernelPatcher::solveSymbol`, data only: no routing, no code patching), stores 1, and verifies through the exported
reader that `hv_get_support() == 1`. It runs once, in the kernel, during IOKit matching, so the value is 1 before
launchd starts. `stop()` stores 0 before it releases the traps. If the symbol can't be resolved, or the read-back
disagrees, the kext stores nothing (or restores 0), logs one fault and publishes `HVSupportPublished = false`; the
backend still serves clients that don't check.

This mirrors what xnu does on a real Mac: one boot-time store of a capability bit into this variable, computed from
what the CPU can do. The only differences are who stores it (the platform's backend instead of `hv_support_init`) and
the test (SVM instead of VMX), because Apple's test is vendor-specific code that never knew AMD.

**Alternatives.**
| | Mechanism | Verdict |
|---|---|---|
| A | Store through the resolved symbol at driver start, verified by `hv_get_support()` (above) | One data store; truthful (only after the backend exists and the CPU can run it); before user space |
| B | OpenCore kernel patch of `vmx_hv_support()`/`hv_support_init()` | Patches Apple code; reports 1 even when our kext didn't load or SVM is off (a lie); more invasive than A |
| C | Unregister xnu's `kern.hv_support` OID and register ours | Needs the unexported OID symbol anyway; rewrites the kernel's sysctl tree; races with readers |
| D | Leave it 0 | A documented public interface says "unavailable" while the API works; clients that follow Apple's guidance refuse, and Virtualization.framework can't run any guest (parity target 5 becomes impossible). Fails parity |
| E | Decode `hv_get_support()`'s instructions for the address and store from user space after login (RyzenHV) | Code-shape dependent, post-login, LaunchDaemon. **Explicitly out** |

**Argument.**
- The parity rule is about what a real Mac does and about not shipping fix-ups. A real Mac's kernel says
  `kern.hv_support: 1` from boot on hardware that can run the backend. Option A produces exactly that observable
  state, from kernel code, at boot, gated on the real capability, with no user-space component, polling or timing.
- It is a private-state write, and the ADR says so plainly: `hv_support_available` is not a KPI. That is the honest
  cost. It is the narrowest such access possible (one aligned `int` store, by name, verified through Apple's own
  reader), narrower than the AMD_Vanilla kernel patches already in config.plist for the same root cause (xnu's
  vendor-specific CPU code doesn't know AMD).
- B and C reach the same observable state with more intrusion and less truth; D breaks the documented interface; E is
  the workaround this ADR exists to avoid.

**Conditions the implementation must meet (checked in review):** (1) store once, in `start()`, only after SVM probe +
trap and callback registration succeeded; (2) resolved by symbol name, never by decoding code; (3) read back through
`hv_get_support()`, restore 0 on mismatch; (4) cleared in `stop()` before the traps are released; (5) no user-space,
sysctl or boot-arg path can change it; (6) the symbol stays in writable data (`__DATA,__common` on 25G241, A0b B6);
if a later build moved it to read-only-after-boot memory, the design falls back to D and says so.

**Lead's position: a parity path with a disclosed private-symbol dependency.** If the reviewer rules it a workaround,
A1 ships with D (the matrix row says "API works, `kern.hv_support` 0") and the question goes to the Orchestrator.

### 3.3 What is not taken from RyzenHV

The shim mode, `HvPatch.cpp` (client memory patching), the per-process special cases by `p_comm`, the
`kern.hv_support` decoder and its LaunchDaemon, run-time eviction of AppleHV, the boot-arg switches (`rhv_*`), its
IOUserClient and tools, the 16-entry trap tables, and keeping `EFER.SVME` set on every core while no VM runs (which is
also what breaks VirtualBox 6's own driver, RyzenHV issue 2).

## 4. Design

### 4.1 Bundle, personality, libraries

- PlugIn `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUHV.kext`, bundle `com.ryzentosh.cpu.hv`, its own OpenCore
  `Kernel/Add` entry after Lilu (MinKernel/MaxKernel 25.x, like the MCE block). It doesn't depend on VirtualSMC or the
  sensor service: the backend holds even if the sensor kext fails.
- Personality `RyzentoshCPUHV`: `IOProviderClass` IOResources, `IOResourceMatch` "IOKit", `IOMatchCategory`
  "AppleHV", `IOProbeScore` 1000, `IOClass` RyzentoshCPUHV. No user client: AppleHV's `IOUserClientClass` names a
  class that doesn't exist and nothing opens the service (A0b B1, A0c Q3).
- Libraries: kpi.bsd (sysctl), kpi.iokit, kpi.libkern, kpi.mach, kpi.private (`hv_*`, `hv_io_notifier_grp_*`,
  `mp_cpus_call`/`mp_cpus_kick`, `proc_sdk`, `cs_valid`, `csproc_hardened_runtime`), kpi.unsupported
  (`mp_rendezvous_no_intrs`), com.apple.security.sandbox (`sandbox_proc_has_sandbox`, the same library AppleHV links),
  as.vit9696.Lilu (symbol resolution only, §3.2). `make kclink` must prove OpenCore links all of them into a Boot KC
  copy (kpi.private and the sandbox library are new for this repo).
- Logging: `os_log` subsystem `com.ryzentosh.cpu`, category `hv`. Kdebug through xnu's `hv_trace_guest_enter/exit/
  error`, as AppleHV, so `ktrace`/Instruments show guest entries and exits.

### 4.2 Lifecycle

`probe()` returns NULL (AppleHV takes the slot, §3.1) unless, on the CPU it runs on: vendor AMD, family 19h (the only
family tested; others are declined like v0.1 does), CPUID Fn8000_0001 ECX.SVM, VM_CR (C001_0114) SVMDIS = 0, and
CPUID Fn8000_000A EDX has NP, NRIPS, DecodeAssists and FlushByAsid, with at least 64 ASIDs. Deciding from one CPU
matches xnu, whose `hv_support_init()` also decides from the BSP; at the first VM every CPU is checked again (§4.6).
The application processors may not be online yet when IOResources matching runs (RyzenHV issue 1), so `probe()` and
`start()` touch no other CPU.

`start()` mirrors `AppleHV::start` (A0 Q2): allocate locks → `hv_set_callbacks` → `hv_set_traps(HV_TASK_TRAP)` →
`hv_set_traps(HV_THREAD_TRAP)` (on failure release what was registered, in reverse, and return false) → allocate the
clock commpage → register `kern.hv.*` → publish `kern.hv_support` (§3.2) → set diagnostic properties →
`registerService()`. Nothing touches EFER or allocates per-CPU SVM state here.

`stop()` refuses while any VM exists; otherwise it reverses `start()` exactly. Unload is refused by kmod_info (as the
sensor kext), because the trap tables point into the image.

### 4.3 Trap ABI

The tables have exactly 14 entries each, in Apple's order and with Apple's argument structs, checks and error codes as
recorded in A0 Q1 (task traps 0–13, thread traps 0–13, `vm_request` and `vcpu_request` sub-operations). Error codes:
HV_ERROR 0xfae94001, HV_BUSY 02, HV_BAD_ARGUMENT 03, HV_NO_RESOURCES 05, HV_NO_DEVICE 06, HV_DENIED 07, HV_FAULT 08
(copyin/copyout faults; SDK name, A0c Q4), HV_UNSUPPORTED 0f. The framework passes `hv_vm_create`'s code through
unchanged and turns any `hv_vcpu_create` failure into HV_ERROR (A0c Q6), so the kernel codes are what clients see. Every user pointer goes through `copyin`/`copyout` with the struct
size A0 recorded; every index and size is range-checked before use; nothing from user space is trusted.

A1 implements every trap except the in-kernel APIC family. Until A2: `vm_create` with `HV_VM_ACCEL_APIC` (flag bit 10)
returns HV_UNSUPPORTED, and task traps 10/11 and thread trap 13 return HV_NO_DEVICE, which is AppleHV's answer for a
VM without the in-kernel APIC. Virtualization.framework and QEMU create VMs without it (A0 Q7; QEMU
`hv_vm_create(HV_VM_DEFAULT)`), so A1 covers every exit target in §2.

PIO notifiers (task traps 8/9) use xnu's own `hv_io_notifier_grp_alloc/add/remove/fire/free` (kpi.private), the same
implementation AppleHV calls. Address spaces (task traps 2/3, thread trap 6) are NPT roots (§4.7).

### 4.4 Callbacks

xnu calls every slot except `resume` without a NULL check once a target exists (`suspend` even without one), so all
are set except `memory_pressure`, which xnu never calls (A0b B3). Contexts are from A0b B3, AppleHV's bodies from
A0b B2:

| Slot | xnu calls it | AppleHV does | RyzentoshCPUHV does |
|---|---|---|---|
| dispatch | `machine_switch_context`/`machine_stack_handoff`, switching the thread in; current CPU, interrupts and preemption off | VMPTRLD its VMCS; load guest DR0–3 if the guest owns the DRs | nothing to load: an SVM run iteration leaves no guest state on the CPU (§4.10). Empty body |
| preempt | the same, on **every** switch-out (block, yield, preemption) | VMCLEAR (+ shadow VMCS), clear "launched"; restore host DRs | empty body, for the same reason |
| suspend | `acpi_sleep_kernel`, boot CPU, after every other CPU is off and the local APIC is down; no lock may be taken | clock update; each vCPU saves guest TSC = tsc + offset unless TSC-relative | the same clock update and per-vCPU guest-TSC save (so guest time continues across host sleep), lock-free |
| thread_destroy | `machine_thread_destroy`, any thread, preemptible | VMCLEAR, remove the vCPU from its VM under the VM lock, release | detach and release the vCPU under the VM lock |
| task_destroy | `machine_task_terminate`, any thread, preemptible; also from `task_complete_halt` on **exec** | deregister and free the VM under the global lock | mark the VM dead, destroy spaces, unpin memory, drop the SVM reference; vCPU objects still referenced by thread targets stay allocated and fail every thread trap with HV_ERROR until their thread dies |
| volatile_state | `set_debug_state64` (`HV_DEBUG_STATE`) from the thread doing `thread_set_state`; the target thread may be another one and may be running; preemptible | set the DR-mode flags, no lock | set an atomic flag on the vCPU: from the next run on, MOV-DR exits are forced and DR0–3 are swapped around VMRUN |
| resume | `acpi_sleep_kernel`, boot CPU, **before the other CPUs restart** | `tsc_base = rdtsc; generation++` | the same; re-base saved guest TSCs; bump the SVM generation so each CPU re-asserts `EFER.SVME`/`VM_HSAVE_PA` before its next VMRUN (§4.6) |
| memory_pressure | never | NULL | NULL |

### 4.5 Objects, ownership and locking

| Object | Owner / lifetime | Lock |
|---|---|---|
| `RyzentoshCPUHV` (IOService) | IOKit; lives until shutdown | `fLock` (IOLock): VM count, SVM enable refcount, per-CPU arrays |
| `HvVm` (OSObject) | the task's target (`hv_set_task_target`); retained by each vCPU; freed when the task dies and the last vCPU is gone | `spacesLock` (IOLock): spaces, mappings, PIO notifier group; never held across VMRUN |
| `HvSpace` | owned by its VM (64 per VM, id 0 = default) | the VM's `spacesLock` |
| `HvVcpu` (OSObject) | the creating thread's target (`hv_set_thread_target`); all thread traps run on that thread (A0 Q1) | none for its own state (single thread); cross-thread fields are atomics: pending-interrupt mask (task trap 13), `inGuestCpu`, `seenTlbGen` |
| Shared RW/RO regions, commpage | `IOBufferMemoryDescriptor` (`kIOMemoryKernelUserShared`), mapped into the task as A0 Q4/Q5 record (RW for rw, read-only for ro and the commpage) | the VM's |

The task-level lifetime races RyzenHV lists are closed by design: map vs destroy from two threads by reference counts
plus the VM's lock (destroy marks the VM dead first; a map that finds it dead fails); a stale vCPU target after
`exec()` by xnu itself, which calls `task_destroy` from `task_complete_halt` on exec (A0b B3), plus the rule above that
a vCPU outlives its VM as an inert object until its thread dies.

### 4.6 SVM on the CPUs

- **Lazily, refcounted.** The first `vm_create` allocates, for every possible CPU (`ml_get_max_cpus()`), a 4 KiB host
  save area and a 4 KiB host VMCB (for VMSAVE/VMLOAD of host state), then runs `mp_rendezvous_no_intrs` to check each
  CPU (CPUID, VM_CR.SVMDIS) and set `EFER.SVME` and `VM_HSAVE_PA` (C001_0117). If any CPU fails, it undoes the CPUs
  it changed, frees, and `vm_create` returns HV_ERROR with one fault log (an asymmetric machine is not expected; this
  is a check, not a fallback). The last `vm_destroy` clears `VM_HSAVE_PA` and `EFER.SVME` on every CPU and frees. With
  no VM, no CPU has SVME set: other hypervisor drivers see the CPU as Apple's kernel left it.
- **Sleep/wake.** CPU state is lost in S3; xnu re-initialises EFER without SVME on wake. The `resume` callback bumps a
  generation counter. Before every VMRUN, with interrupts disabled, the run path compares this CPU's recorded
  generation with the global one and, on mismatch, re-asserts `EFER.SVME` and `VM_HSAVE_PA` for this CPU. A CPU found
  with SVME clear and the generation current is a bug: assert it, log a fault once, and re-assert (VMRUN with SVME
  clear is #UD, a kernel panic).
- No rendezvous runs from the suspend/resume callbacks, whose context is restricted (A0b).

### 4.7 Guest memory

- **Why not Apple's EPT pmap.** AppleHV builds the guest physical space as a `vm_map` over an EPT pmap
  (`hv_ept_pmap_create`), fills it with `mach_vm_remap` and faults with `vm_fault`. EPT entries are not NPT entries
  (A0 Q8), and the kernel's only INVEPT sits in `pmap_flush_tlbs`, which runs it on all CPUs for any EPT pmap and is
  reached from enter/protect/remove and even from `pmap_destroy` of an empty one (A0b B4). INVEPT is #UD on AMD.
  **An SVM backend must never create an EPT pmap.** So the backend keeps its own nested page tables.
- **NPT.** Standard 4-level x86-64 tables (NPT walks them as user accesses, so U=1 at every level), one root per
  address space, table pages from wired kernel memory, entries written with single aligned stores so a concurrent
  hardware walk sees either the old or the new entry. Permissions from `hv_memory_flags_t`: READ → P, WRITE → RW,
  EXEC → !NX. NPT can't express execute-only, so a mapping without READ but with EXEC is mapped readable, and the
  synthesized EPT_VPID_CAP doesn't claim execute-only (bit 0) or mode-based execute (so flag bit 3 is refused as on a
  CPU without MBE).
- **Pinning.** `vm_map` wraps the user range in `IOMemoryDescriptor::withAddressRange(uva, size, dir, task)` and
  `prepare()`s it (read-only when the task can only read it, then the mapping loses WRITE); the descriptor is held
  until the last NPT entry into it goes away, then `complete()`d. The pages stay referenced even if the task unmaps the
  range first, so the guest can never reach a page the host has reused. (This matches AppleHV's semantics, where the
  guest map holds its own references after `mach_vm_remap`.) The price is wired guest memory (§8).
- **Address spaces** (`vm_addrspace_create/destroy`, `vcpu_set_addrspace`): up to 64 roots per VM with AppleHV's id
  rules (A0 Q1). `vcpu_set_addrspace` switches the vCPU's nCR3.
- **TLB and ASIDs.** Each vCPU gets an ASID per physical CPU from that CPU's pool with a generation (AMD APM vol. 2
  §15.16; the scheme bhyve and KVM use). Moving to another CPU, or a pool wrap, gives a new ASID (a wrap flushes that
  CPU's whole TLB once); VMCB clean bits are cleared when a vCPU runs on a different CPU than last time.
- **Downgrade protocol** (unmap, protect to fewer rights, space destroy): under `spacesLock` clear the entries →
  increment the VM's `tlbGen` → `mp_cpus_kick` every CPU where one of the VM's vCPUs is in guest mode → wait (an
  `assert_wait`/`thread_block` event the vCPU thread signals after its exit, not a spin) until each has left the guest →
  only then `complete()` the descriptors. Before each VMRUN a vCPU compares `seenTlbGen` with `tlbGen` and, if they
  differ, sets `TLB_CONTROL` = flush this guest's entries. So no guest can use a translation to a page after it was
  unpinned.

### 4.8 VMX on SVM

The x86 framework speaks VMX: VMCS fields by encoding/slot, VMX capability words, VMX exit reasons and
qualifications. The backend emulates a VMCS on a VMCB (RyzenHV's approach, §6).

- **Capabilities.** The 0x100-byte `vcpu_if_config` (A0 Q5) is synthesized, never copied from a VMX MSR (there are
  none): VMX_BASIC, pin/proc/proc2/exit/entry allowed-0/allowed-1 and their TRUE forms, MISC, CR0/CR4 fixed bits,
  VMCS_ENUM, EPT_VPID_CAP, preemption-timer frequency, msr_info (offsets with A0b B9's correction: +0x40 entry,
  +0x48 exit). **Rule: the advertised words are AppleHV's restricted capabilities (A0b B9: forced-1 and configurable
  bits per word) intersected with what the SVM translation implements and a host test covers.** A bit AppleHV forces
  to 1 is forced here too (pin: external-interrupt and NMI exiting, virtual NMIs; proc: TSC offsetting, RDPMC exiting,
  unconditional I/O exiting, MSR bitmaps, secondary controls; proc2: EPT, VPID, unrestricted guest; exit: save debug,
  host 64-bit, load EFER; entry: load debug, load EFER). A configurable bit we don't implement becomes allowed-0, so a
  client degrades exactly as on an Intel CPU without that feature, and never sees more than a real Mac would show it.
  Controls the targets use (A0 Q7, QEMU `hvf.c`) must be in the set: HLT and MWAIT exiting, TSC offsetting, TPR shadow (SVM `V_TPR` + `V_INTR_MASKING`), secondary controls with
  "virtualize APIC accesses" (the APIC-access page is left unmapped in the NPT and an NPF on it is reported as exit
  reason 44 with the VMX qualification), RDTSCP, CR3/CR8 load/store exiting, RDTSC, PAUSE, WBINVD exiting,
  descriptor-table exiting, interrupt-window and NMI-window exiting (SVM VINTR; vNMI, which Zen 4 has), unconditional
  I/O exiting. SVM has no intercept for RDRAND, RDSEED or XSAVES: RDRAND/RDSEED exiting are allowed-0, and "enable
  XSAVES" can't be enforced off (a guest that runs XSAVES against its CPUID gets it instead of #UD; documented).
  Virtualization.framework toggles RDRAND/RDSEED exiting (A0 Q7), so T5 must show it masks them by the capability
  word (open item O9).
- **Not advertised in A1**: the VMX preemption timer (SVM has none; `vcpu_run_until` with a deadline other than
  `HV_DEADLINE_FOREVER` then returns HV_UNSUPPORTED, AppleHV's answer on a CPU without one; VZ and QEMU pass FOREVER),
  VMCS shadowing (thread trap 8 → HV_UNSUPPORTED as AppleHV without the capability), TSC scaling, PML, EPT A/D
  (until a test needs them), MBE.
- **State.** Guest segment registers convert between VMX access-rights format and SVM's 12-bit attributes;
  interruptibility maps to `INT_SHADOW`; the activity state is kept in software; event injection maps the VMX entry
  interruption field to `EVENTINJ`; IDT-vectoring info comes from `EXITINTINFO`.
- **Exits.** SVM exit codes translate to VMX basic exit reasons with VMX-format qualification, instruction length
  (`nRIP - RIP`, NRIPS), guest linear/physical address and instruction info: CPUID, HLT, MWAIT, I/O (from IOIO
  EXITINFO1), RDMSR/WRMSR, CR access (DecodeAssists gives the GPR), XSETBV, task switch, interrupt/NMI window, external
  interrupt, EPT violation (from NPF EXITINFO1 bits) vs EPT misconfiguration, APIC access, triple fault (SVM shutdown),
  VM-entry failure (VMEXIT_INVALID → exit reason 33 with bit 31).
- Which exits the kernel absorbs follows AppleHV's `hv_vmx_vcpu_t::handle_exit` (0x594e; Lead's read, to be pinned
  by RE at implementation): MOV-DR, I/O that hits a PIO notifier, EPT violations it resolves itself, RDPMC with
  `ACCEL_RDPMC`, a preemption-timer exit before the deadline, and external interrupts only when its boolean argument is
  set (`handle_irq` 0x100d2; otherwise external-interrupt exits go to user space). The SDK's `hv_vcpu_run` comment
  ("Use hv_vcpu_run_until(..., HV_DEADLINE_FOREVER) for an alternative that does not block on transparently handled
  VMEXITs", A0c Q4) fits the boolean being "called from run_until". Everything else, and any loop iteration with
  `hv_ast_pending()`, returns to user space. Open item O4 confirms the boolean in the binary.

### 4.9 Kernel-enforced isolation

Whatever the client writes, the VMCB that reaches VMRUN always has:
- intercepts on VMRUN, VMLOAD, VMSAVE, STGI, CLGI, SKINIT, INVLPGA, VMMCALL (reported as VMCALL), physical INTR, NMI,
  INIT, SHUTDOWN (a guest triple fault must never reset the host CPU; reported as VMX exit 2), #MC (re-raised in the
  host), and MSR accesses to EFER, VM_CR, VM_HSAVE_PA, SVM key, TSC ratio and every MSR not on the pass-through
  allow-list;
- an I/O permission map with **every port intercepted** (VMX "unconditional I/O exiting" semantics, so a guest can
  never touch host ports such as 0xCF8/0xCFC or 0xCF9);
- the kernel's own nCR3, ASID, MSR/IO permission maps and `V_INTR_MASKING` = 1;
- a guest XCR0 that is a subset of the host's, and an XSAVE image whose header, XSTATE_BV/XCOMP_BV and MXCSR reserved
  bits pass the checks XRSTOR would fault on (a #GP there is a kernel panic);
- `EFER.SVME` = 1 in the guest save area (architectural requirement), hidden from the guest's view of EFER.
No kernel pointer or physical address is ever copied out. The RO region and commpage are mapped read-only into the
task.

### 4.10 Run loop, FPU, MSRs, TSC

- One run iteration, with interrupts disabled from before the FPU swap until after it: ensure SVM on this CPU (§4.6)
  → ASID/TLB decisions (§4.7) → XSAVE host state, XSETBV guest XCR0, XRSTOR guest state → swap TSC_AUX → VMSAVE host,
  VMLOAD guest, `sti; vmrun; cli` (physical interrupts exit the guest through `V_INTR_MASKING`) → VMSAVE guest, VMLOAD
  host → refill the return-stack buffer → restore host FPU state and TSC_AUX → interrupts on. After the iteration the
  CPU holds no guest state, which is why `dispatch`/`preempt` have nothing to save.
- Debug registers: guest DR6/DR7 live in the VMCB. When the client lets the guest own the DRs (MOV-DR exiting off)
  and the thread has no host debug state, guest DR0–3 are loaded before VMRUN and saved after, inside the
  interrupts-off window; when the thread has host debug state (`volatile_state`, `hv_get_volatile_state`), MOV-DR
  exits are forced and the guest's DRs stay virtual. AppleHV swaps lazily at dispatch/preempt (A0b B2); a per-run swap
  gives the same guest-visible result without per-CPU state.
- MSRs: STAR/LSTAR/CSTAR/SFMASK/KernelGSBase/SYSENTER_* travel with VMSAVE/VMLOAD; FS/GS base, PAT, DEBUGCTL in the
  VMCB; SPEC_CTRL through `V_SPEC_CTRL` (Zen 4 has it); TSC writes adjust the TSC offset. `enable_managed_msr`/
  `set_msr_access` accept only MSRs AppleHV accepts (`msr_rlut`, A0 Q5) that exist on this CPU; Intel-only MSRs (Intel
  PMU, LBR, 0x10b, 0x49 where absent) return HV_UNSUPPORTED instead of a guest #GP later.
- TSC: VMX TSC offset ↔ VMCB `TSC_OFFSET`; `vm_sync_tsc` (task trap 7) and the TSC-relative vCPU option as AppleHV.

### 4.11 Commpage, sysctls

- The clock commpage (+0x00 tsc_base, +0x08 tsc_clock_last, +0x10 generation ≥ 1) with AppleHV's update rules
  (suspend/resume) and mapping (read-only into each VM task, VA at create-info +0x110): `hv_tsc_clock` in the framework
  reads it with a seqlock (A0 Q4).
- `kern.hv`, `kern.hv.clock.{tsc_base,tsc_clock_last,generation}` as AppleHV, registered the way AppleHV does it: its
  own node under `sysctl__kern_children` with `sysctl_register_oid`, `sysctl_handle_int`/`_quad` (A0b B6).
  `kern.hv.vmx_mitigations` (RW only when `csr_check(CSR_ALLOW_TASK_FOR_PID)` passes) and
  `kern.hv.vmx_supported_mitigations` keep their OIDs, access rules and Apple's bit layout (§4.13).

### 4.12 Client policy

`vm_create` applies AppleHV's policy exactly (A0 Q3): `proc_self()`; entitlement `com.apple.security.hypervisor`
(any value other than false, via `IOUserClient::copyClientEntitlement`), the legacy set (`com.apple.vm.hypervisor`,
`.device-access`, `.networking`) and the unsandboxed allowance only for SDK ≤ 10.15 (`proc_sdk`); `hv_disable` (the
exported global behind the RW sysctl `kern.hv_disable`) → HV_DENIED; 32-bit process → HV_ERROR; turning off an enforced
mitigation needs `com.apple.developer.vm.disable-mitigations` with a valid hardened-runtime signature, or AppleHV's
VMware/Parallels identity check. The decision itself is a pure function (`HvPolicy`) of these inputs and is
host-tested case by case. Virtualization.framework's XPC service carries `com.apple.security.hypervisor` (its full
x86_64 entitlement list is in A0c Q2), so it passes exactly as on a real Mac; `com.apple.private.hypervisor`, which it
also carries, is checked by nothing on x86.

### 4.13 Mitigations

AppleHV's per-VM mitigation word (A0b B7; boot-arg `hv_migs`, default 0x3f with 0x08 cleared) is exposed to clients
only as the opaque `HV_VM_MITIGATION_A..E_ENABLE` flags (A0c Q4: bits 1–4 and 6, i.e. internal 0x01, 0x02, 0x04, 0x08,
0x20). The backend keeps Apple's bit layout and gives each bit the AMD mechanism with the same purpose; the supported
mask is computed from CPUID at start, as AppleHV computes it from Intel's bits:

| Bit | AppleHV (Intel) | RyzentoshCPUHV (AMD) | Default |
|---|---|---|---|
| 0x01 (A) | L1D flush on every VM entry | clear CPU buffers (VERW) before every VMRUN, only if the CPU reports VERW_CLEAR (Fn8000_0021 EAX[5], AMD's TSA bulletin AMD-SB-7029 for families 19h; verify against the bulletin at implementation); otherwise unsupported | on if supported |
| 0x02 (B) | IBPB on every VM exit | IBPB (`PRED_CMD`) after every #VMEXIT; with IBPB_BRTYPE microcode this is also the guest→host SRSO mitigation | on |
| 0x04 (C) | STIBP while in the guest | STIBP ORed into the guest's effective `SPEC_CTRL` (`V_SPEC_CTRL`), hidden from guest reads | on |
| 0x08 (D) | IBRS while in the guest | IBRS the same way | off |
| 0x10 | enhanced IBRS present (informational) | AutoIBRS present (Fn8000_0021 EAX[8]) | info |
| 0x20 (E) | no SMT sibling for the vCPU thread (`thread_set_no_smt`) | the same kernel call | on |

Always on, not a bit: return-stack-buffer refill after every exit. Turning a default mitigation off follows AppleHV's
entitlement rules (§4.12). SRSO between host user space and the host kernel is a host-wide question xnu doesn't
address on AMD; the ADR records it as a residual risk (§8) rather than inventing a partial fix.

## 5. A2: the in-kernel APIC (after A1 passes)

`HV_VM_ACCEL_APIC` VMs: task trap 10 (`vm_request`: MSI, LAPIC IRQ, IOAPIC assert/deassert/pulse/MMIO/state, ATPIC
ports/state, APIC bus frequency), task trap 11 (MSI), thread trap 13 (`vcpu_request`: LAPIC MMIO, APIC state,
load/store cache, APIC control, LVT trigger), with Apple's state formats (APIC 0xf8 B, IOAPIC 0x118 B, ATPIC 0x14 B,
A0 Q1) and AppleHV's rule that APIC VMs use `run_until`. Source: bhyve `vlapic.c`/`vioapic.c`/`vatpic.c`
(BSD-2-Clause, copyable with notices after a license-auditor pass); AppleHV's class names (`hv_vlapic_t` etc.) suggest
the same lineage, but nothing of Apple's is translated. The virtual-APIC/TPR plumbing from A1 is reused. A2 has its
own candidate boot and tests (VirtualBox NEM with spaces and APIC if a client uses it; a framework-level test of
every `hv_vm_lapic_*`/`ioapic_*`/`atpic_*` call).

## 6. Reuse and provenance

RyzenHV (MIT, © 2026 Illia Haidai, @99627c6). After a license-auditor pass on the exact files, with SPDX headers and
PROVENANCE rows:

| Taken as the starting point | Then |
|---|---|
| `VmcsFields.def`, `HvSlots.hpp` (slot ↔ field table; identical to Apple's `vmcs_rlut` except slot 0, A0) | fix slot 0 to Apple's value |
| `VmxMap.hpp`, `VmcsState.hpp`, `VMCB.hpp` (VMCS-on-VMCB translation, VMCB layout) + `tests/vmx_map_test.cpp`, `vmcs_state_test.cpp` | extend to the capability rule of §4.8; one host test per advertised control and exit |
| `Npt.hpp` + `tests/npt_test.cpp` | add the downgrade protocol, ASIDs, spaces |
| `FpuState.hpp` + `tests/fpu_state_test.cpp` | add the MXCSR/XCOMP_BV checks of §4.9 if missing |
| `SvmRun.S` | add RSB refill and SPEC_CTRL handling |

Rewritten for Apple's ABI and this ADR: the front end (traps, callbacks, policy, lifecycle; RyzenHV's
`HvFrontend.cpp` has 16-entry tables, stubs and no policy), SVM enable (lazy, no boot-args), memory lifetime. Not
taken: §3.3. bhyve's APIC files for A2 (§5). Nothing from Linux KVM (GPL-2.0): facts only, confirmed against the AMD
APM. Nothing from AppleHV beyond interface facts.

## 7. Alternatives considered

- **RyzenHV native mode as shipped:** rejected, §3.3 and F-0002.
- **A shim or a replacement Hypervisor.framework:** a framework replacement; out of bounds.
- **Our own core from scratch:** possible, but RyzenHV's MIT translation layer and its tests save months and already
  match Apple's slot table; we keep the parts that are logic and rewrite the parts that are policy.
- **bhyve's SVM backend as the core:** mature, BSD-licensed, but built around FreeBSD's VM and vmm ioctl ABI, not the
  VMX-shaped framework ABI. Used for A2's APIC and as a reference for ASID/TLB handling.
- **DriverKit:** impossible; VMRUN and MSRs need ring 0.

## 8. Consequences and known gaps

- **Wired guest memory.** A1 pins a VM's mapped memory; a real Mac can page guest memory out. VMs run, but memory
  overcommit and compression of guest pages don't happen. Tracked as **A3**: pin on first touch (NPF) and reclaim
  under pressure with the downgrade protocol (§4.7). xnu never calls the `memory_pressure` slot (A0b B3), so A3 needs
  another kernel signal for pressure; finding one that isn't polling is A3's first research item. The matrix row
  carries the gap.
- **No in-kernel APIC until A2** (§5); no preemption-timer deadlines until a client needs them.
- **New attack surface.** A kernel-mode hypervisor is reachable by any entitled process. §4.9 lists the invariants the
  reviewer checks; fuzzing the trap ABI from user space is part of the test plan.
- **Private symbol** `hv_support_available` (§3.2), resolved through Lilu: if a future build removes it, the backend
  still works and `kern.hv_support` stays 0, visibly.
- **SRSO** host-wide exposure on Zen 4 is not something a backend can fix alone; documented, not hidden.
- **kpi.private and the sandbox library** from a non-Apple kext: OpenCore injection links them; an Auxiliary KC
  install via `kmutil` may refuse. Delivery stays OpenCore injection.
- Another hypervisor that sets `EFER.SVME` itself (VirtualBox 6's kernel driver) can't run a VM at the same time as an
  HVF VM; with no HVF VM running it is unaffected (lazy enable). A real Mac's VMX has a kernel refcount for this
  (`host_vmxon`); SVM has none to share.

## 9. Test plan

**Host (any machine, `make test`, clang + gcc, ASan/UBSan):** capability synthesis against the §4.8 rule; every VMX
field ↔ VMCB mapping; every exit translation (SVM exit code + EXITINFO → VMX reason + qualification); segment
attribute conversion; NPT build/unmap/protect incl. fragmented descriptors; ASID allocator (migration, wrap); the
downgrade protocol state machine; XSAVE image validation (bad header, XSTATE_BV ⊄ XCR0, MXCSR reserved bits); the
policy function (each entitlement/SDK/sandbox/hv_disable/mitigation case); trap argument validation tables.

**Bench build:** `make kext symbols analyze kclink package` (kclink now with Lilu → RyzentoshCPUHV and kpi.private).

**Candidate boot (Orchestrator, EFI lock), after B1:**
| # | Test | Pass |
|---|---|---|
| T1 | `ioreg`: RyzentoshCPUHV attached on IOResources in category AppleHV; AppleHV not loaded (`kmutil showloaded`); `kern.hv_support` = 1 right after login; `kern.hv.*` present | all |
| T2 | Framework API suite (`tools/hvcheck`, our own, built on RyzenHV's MIT `tools/hvf-smoke` where useful): VM/vCPU lifecycle, map/unmap/protect, spaces, registers, VMCS, MSRs, FP state, run/run_until, interrupt from another thread, PIO notifier | every case returns AppleHV's codes |
| T3 | Policy: unentitled binary → HV_DENIED; `sysctl kern.hv_disable=1` (as root, Orchestrator) → HV_DENIED | both |
| T4 | QEMU `-accel hvf` boots a Linux guest to a shell | boots |
| T5 | A Virtualization.framework Linux guest (Apple's sample, ad-hoc signed with `com.apple.security.virtualization`) boots | boots |
| T6 | Docker Desktop (VZ backend) `docker run hello-world` (install needs the owner's OK) | runs |
| T7 | `kill -9` a VM process with 4 vCPUs and 4 GiB mapped: wired memory returns to its baseline (`vm_stat`); 100 create/destroy cycles: no growth | both |
| T8 | Guest isolation: a guest triple fault, a guest `out 0xcf9`, a guest `hlt` loop, a guest storm of `cpuid` | host unaffected, exits reported |
| T9 | Sleep/wake ×3 with a running VM (blocked while the firmware framebuffer prevents system sleep, TESTPLAN P7; runs when sleep works) | VM continues |
| T10 | Regression: sensors (P3–P5), MCE block (P2), idle power with no VM equals B1's number (SVM off) | unchanged |

## 10. Rollback

Disable the PlugIn's `Kernel/Add` entry: AppleHV takes the category again and the machine is as today. Without SVM
(BIOS off) `probe()` declines on its own.

## 11. Open items

Closed while writing this ADR: AppleHVClient doesn't exist (A0b B1, A0c Q3); callback contexts (A0b B3); `exec()`
calls `task_destroy` (A0b B3); `hv_support_available` is writable data (A0b B6); VZ's `isSupported`/validation and
entitlements (A0c Q1/Q2); mitigation bits (A0b B7); `vmx_cap_constraints` (A0b B9); HV_FAULT (A0c Q4).

| Id | Question | Closed by |
|---|---|---|
| O4 | The boolean argument of AppleHV's `handle_exit` (run_until mode vs APIC VM) and the full list of exits `run()` absorbs | RE of `hv_vmx_vcpu_t::run` 0x66ae at implementation |
| O8 | Is SVM enabled in this BIOS (VM_CR.SVMDIS)? | bridge 0008 Part A step 3 |
| O9 | Does Virtualization.framework mask RDRAND/RDSEED exiting by the capability word (SVM can't intercept them)? | RE of the VZ XPC's control setup, then T5 |
| O10 | Interrupt state at the `suspend` call (no `cli` in `acpi_sleep_kernel`); what AppleHV's vm+0x2a0 / vcpu+0x188 do after resume | A0b open items 1 and 3 |
| O11 | KPI-set membership of every import (`cpu_number`, `thread_call_*`, `sysctl_*`, `mp_*`) | the bench's System.kext symbol sets, then `make kclink` |

Models: design by claude-opus-5-5/max (Lead); RE by claude-opus-5-5/high (reverse-engineer ×2); web facts by
claude-haiku-5-5/medium (web-researcher).
