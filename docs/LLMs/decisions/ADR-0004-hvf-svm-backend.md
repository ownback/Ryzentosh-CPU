# ADR-0004: Hypervisor.framework on AMD SVM: RyzentoshCPUHV on Apple's `hv_support_kext` path (A1/A2)

- Status: **Proposed; revision 6 draft (2026-12-13, not yet reviewed). Revision 5 (2026-12-08) was re-checked:
  approve with nits, applied.**
  - Review 1 (claude-fable-5-2/high) requested changes and ruled on §3.
  - Revision 2 took prior art (AMDVirt, amdhv) into account: §3.2's address now comes from Apple's exported
    `hv_get_support()` in our own `start()`, with no Lilu.
  - Review 2, the re-check, carried the §3.2 ruling over to that design and requested two small blocking fixes (the
    root-mount guard, INVD) plus should-fix items. Revision 3 addressed them.
  - The reviewer approved revision 3 with nits. Revision 4 applies its three text fixes as written, which needs no
    further round. It also records the #15 survey: A1's code base is now amdhv, after a licence audit (§3.3).
  - Revision 5, at the Orchestrator's request:
    - §3.2.2 names the deviation from PHASE2-PLAN and makes fail-closed explicit, tested by T16.
    - The publish also reads `kern.hv_support` back through its OID.
    - O15 is answered: §4.7 and §8 now apply xnu's own wire limit, and D is accepted.
    - Mitigation A gates on the microcode revision (§4.13).
  - The reviewer's re-check of revision 5 accepted §3.2.2 by name: platform enablement, not a workaround. Its nits are
    applied.
  - After the re-check, facts from the control plane's #17 audit (§12). QEMU doesn't read `kern.hv_support`, and UTM
    reads it only through VZ (§2). No named client needs A2. It is still owed, lands in phase 2 and comes last in
    track A (the Orchestrator's ruling on O18; §5).
    A delta re-check asked for wording fixes, and they are applied (§12).
  - Rulings, conditions and the finding-to-section maps are in §12.
  - **Revision 6 (draft, the A1 PR for ownback/Ryzentosh#92, milestone M0).**
    - It takes in the A1 RE note and its O-item addendum. §11 has the O-item table with links to both.
    - Three facts are corrected where they stand: the `hv_support` store, the MSR index of thread traps 3/4/10, and
      exit 48 under plain `run`.
    - It records the A1 decisions in §3.3, §4.1, §4.3, §4.6, §4.7, §5, §8 and §9.
    - Details are in §12, "Revision 6".
    - M1a folds in the [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682) (O11, O20, O21, O22 answered), the [license-auditor pass](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045414) (§3.3, §6) and the
      Architect's decisions D1–D5 of the [PR handoff](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676061178).
    - M1b applies the Architect's [rulings](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676485738) on M1a: the publish runs from a thread call (ruling 5,
      §3.2), a thread-table failure fails closed (ruling 6, §4.2), the unload gate is a runtime one (ruling 4,
      §4.2), and D5 is open until M2 (ruling 7, §4.7). §12 "M1b" lists what the M1 boot can and can't show.
  - Next: the ADR is accepted after the A1 candidate boot.
- Date: 2026-12-07 (revision 5: 2026-12-08; revision 6 draft: 2026-12-13)
- Deciders: Ryzentosh-CPU Lead (claude-opus-5-5/max), Root Orchestrator. Parity rulings on §3: the reviewer (§12).
- Issue: ownback/Ryzentosh#14, track A. A1: ownback/Ryzentosh#92; A2: ownback/Ryzentosh#93. Plan: [PHASE2-PLAN.md](../PHASE2-PLAN.md) (A1/A2).
- Evidence for revision 6: the A1 [RE note](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675330175) and [O-item addendum](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434) (static, 25G241: kernel 1291D44A,
  AppleHV 3D8ED9BA, Hypervisor.framework E6A1094A, VZ XPC 194120BA), and the A1 PR's [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682) (same
  builds; `memory_pressure`, `sysctlbyname`, `hv_vm_map` errors, `handle_irq`, `_hv_support_available`).
- Evidence: [F-0002](../FINDINGS.md), [A0/A0b](../re/A0-applehv-hvf-abi.md) (kernel + AppleHV),
  [A0c](../re/A0c-vz-hvf-bench.md) (frameworks on the bench),
  [kern.hv_support consumers](../../Research/notes/2026-12-07-kern-hv-support-consumers.md) (web, cited).
  For §3.2 and §3.2.1: the 25G241 kernel (disassembly and dSYM), the KDK's KPI symbol sets
  (`System.kext/PlugIns/{Private,Unsupported}.kext`), its IOPCIFamily binary, `/usr/libexec/remoted` and the VZ XPC
  service (disassembly and imports; binaries in the control plane's gitignored `temp/cpu-re/`), the public IOPCIFamily
  and xnu sources, the bench boot log of 2026-12-07, and Lilu's `kern_start.cpp`/`kern_api.hpp` for the rejected
  option A-L. For §4.2 and §4.13: the bench's native CPUID (read-only `tools/pcheck/cpuidump`, 2026-12-07 20:30Z).
  Prior art (§1, §3.2, §3.3, §7): AMDVirt @84c6a49, amdhv @627b9f1 and RyzenHV @99627c6 (`repositories/`, read
  only, nothing copied yet; survey in [the prior-art note](../../Research/notes/2026-12-07-prior-art-amdvirt-amdhv.md)).
- Order: A1 code starts after B1 (ADR-0002) has passed its candidate boot. One EFI change at a time. Met: CPU#10
  merged on 2026-12-12 after B1's candidate boot and the owner's sleep/wake test.

## 1. Context

On a real Intel Mac the hypervisor stack is:

| Layer | What it is | Interface |
|---|---|---|
| Clients | Virtualization.framework (its XPC service `com.apple.Virtualization.VirtualMachine`), QEMU `-accel hvf` (UTM), Docker Desktop (through VZ), VirtualBox 7 (NEM), Parallels, VMware | Hypervisor.framework public API |
| Hypervisor.framework | User-space library, unmodified, no kernel check of its own (A0 Q6) | `syscall(0x3000000 \| n)`: machdep calls 0 (task trap) and 1 (thread trap), `edi` = index, `rsi` = argument |
| xnu `hv_support_kext` | Exported registration point: `hv_set_traps`, `hv_set_callbacks`, targets, `hv_ast_pending`, `hv_io_notifier_grp_*` (kpi.private). `kern.hv_support` = `hv_support_available`, set once at boot in `kernel_bootstrap_thread()` (inlined `hv_support_init()`) from `vmx_hv_support()` (CPUID.1:ECX.VMX + EPT + unrestricted guest) | in-kernel |
| AppleHV.kext | Apple's backend: Intel VMX + EPT, in-kernel LAPIC/IOAPIC/ATPIC. Personality: `IOResources`, `IOResourceMatch` "IOKit", `IOMatchCategory` "AppleHV", no `IOProbeScore` (0). `start()` registers 14 task and 14 thread traps and the callbacks unconditionally (no VMX check), maps a clock commpage, creates `kern.hv.*` | `hv_set_traps`/`hv_set_callbacks` |

On this machine (Ryzen 9 7900X3D, 25G241) AppleHV loads and owns both trap tables, but its `static_init` requires
CPUID.VMX, so **every `hv_vm_create` fails with HV_ERROR**, and xnu reports **`kern.hv_support: 0`** (bench,
2026-12-07). The compatibility matrix row "Hypervisor.framework" is 🔴: no VZ guest, no QEMU/UTM with HVF, no Docker
Desktop.

RyzenHV (MIT, `repositories/ryzen-hypervisor.framework` @99627c6) shows the way in: its native mode registers its own
tables through the same exported calls, and its core emulates a VMCS on top of a VMCB, which is required because the
x86 Hypervisor.framework ABI is VMX-shaped. Its shipped extras are workarounds (F-0002): run-time eviction of AppleHV,
`kern.hv_support` written from user space by a LaunchDaemon that launchd starts at boot, through an address decoded from
`hv_get_support()`'s machine code, in-memory patching of client processes, per-process special cases, no entitlement
check. It was verified by its
author on a Ryzen 7 5800H with macOS 15.8.1 only; on 26.x its issues report VZ crashes and UTM boot loops.

Two later MIT forks of RyzenHV take its native mode further; §7 has the details and citations. **AMDVirt**
(liamhnam/AMDVirt @84c6a49): its author reports VZ, Docker Desktop, Lima, UTM and QEMU on a Zen 2 laptop with macOS
15.1, with guest TSC warp and firmware hangs after a guest reboot still open. **amdhv** (nofendian17/amdhv @627b9f1):
Zen 2 on 15.8.3 and 26.7.3, with recorded exit counters. Both register through `hv_set_traps`/`hv_set_callbacks` after
releasing AppleHV's tables at run time, and both set `kern.hv_support` from `start()` through an address decoded
from `hv_get_support()`. They carry RyzenHV's copyright line, which is why they share a holder; neither mentions the
other. Nothing of theirs has been built or run here, and every result is self-reported.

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
   Q1). So with 0 no VZ guest can start at all. macOS reads it at boot too: `remoted` decides once per process whether
   to set up its virtual-machine device from it (§3.2.1). libvirt's HVF probe reads it, and Docker's user docs name it
   as the check; RyzenHV's author found QEMU builds and Parallels refusing without it (NATIVE.md).
   Hypervisor.framework itself never reads it. Current QEMU doesn't either, and UTM reads it only through VZ (the
   control plane's #17 audit, C12, as corrected by the delta re-check, §12):
   - No file in QEMU master mentions `hv_support`. `target/i386/hvf/hvf.c` reads only `machdep.tsc.frequency` and
     `hw.busfrequency` (lines 188-207) and calls `hv_vm_create(HV_VM_DEFAULT)` directly (line 244; qemu/qemu@1774f22).
   - UTM's own capability check, `jb_has_hypervisor()`, returns true on macOS (utmapp/UTM@3d4b8d8
     `Services/UTMJailbreak.m:205, 253-255`). But its new-VM wizard enables "Virtualize" only if
     `VZVirtualMachine.isSupported` (`Platform/Shared/VMWizardStartView.swift:26-27`), which reads `kern.hv_support`
     (A0c Q1). Otherwise it shows "Virtualization is not supported on your system." (line 92), even for QEMU VMs.
   - That gate is most likely the refusal in RyzenHV issue 4 (OverlordDev/ryzen-hypervisor.framework#4,
     "Virtualisation is not supported"; inferred from the string). It went away once both RyzenHV switches were on:
     native mode (`rhv_hv=1`) and the separate sysctl write (`rhv_hv_sysctl=1`, RyzenHV@99627c6 `docs/NATIVE.md`).
2. **Unmodified Hypervisor.framework works** for clients that pass AppleHV's policy (§4.12): VM/vCPU lifecycle,
   memory map/unmap/protect, address spaces, register/VMCS/MSR access, run and run-until with deadlines, interrupts
   from other threads, TSC sync, PIO notifiers, VMCS shadowing (thread trap 8), and with `HV_VM_ACCEL_APIC` the
   in-kernel APIC.
3. **The exact kernel ABI** recorded in A0: 14 task + 14 thread traps with Apple's argument structs and error codes,
   the 0x118-byte create info, the shared RW/RO vCPU regions with Apple's offsets, the clock commpage, `kern.hv.*`.
4. **Unentitled or disabled use is refused** (HV_DENIED), and a VM's resources go away when its task exits.
5. **Virtualization.framework Linux guests run**, QEMU/UTM `-accel hvf` runs a Linux guest, Docker Desktop's VZ
   backend runs, **at a speed a Mac user would accept** (T15). "Boots" isn't enough. One user report of Docker on a
   5900X under RyzenHV calls the performance "abysmal" (r/Ryzentosh, via the #15 survey, ownback/Ryzentosh#16).
6. VMs survive system sleep/wake.

Out of reach for hardware reasons (F-0002, hardware locked): apps that refuse a non-Intel CPUID before they ever call
the API (HyperKit, Parallels, VMware). Making them work would mean patching them, which is a workaround. They stay
unsupported and the matrix says so.

User reports confirm that cost on this macOS build (r/Ryzentosh threads 1xiafzq, 1xjh342 and 1xioa07, read by the #15
survey; notes in ownback/Ryzentosh#16):
- On 25G241 (a 5900XT as MacPro7,1), Parallels 26.5.0 runs Windows 11 only with RyzenHV's kext-plus-shim mode. That
  needs the boot-args `rhv_enable_svm=1 rhv_allow_users=1 amfi_get_out_of_my_way=0x1` and patches the author makes
  per app. "The Parallels patches only match build 57613."
- Turning AMFI off breaks DRM playback (Netflix is named). Turning it back on loses the hypervisor.

This backend patches no client, so AMFI stays on. The native path is the only one that keeps both DRM and the
hypervisor (F-0002).

## 3. The two questions for the reviewer

The Orchestrator asked for the parity-vs-workaround argument to be written out for these two mechanisms, for the
reviewer to rule on. Review 1's rulings are recorded in §12. The Lead's positions at the end of each subsection are
restated to match them.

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
Its `probe()` accepts only an AMD CPU with usable SVM and every CPUID feature the design relies on (§4.2). AppleHV
then never starts and never loads. Nothing is evicted, released or patched at run time, and `start()` takes nothing
from another driver.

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
pinned to 25G241 and the test plan checks, on every candidate, that RyzentoshCPUHV is attached in the category and
AppleHV is not attached (§9 T1). If both are ever matched in one pass, AppleHV's `probe()` may run (it has none of its
own) but it is not started.

**Lead's position: a parity path**, the same class of decision the reviewer accepted for the MCE block.
**Ruling (review 1): parity path**, with conditions (§12): T1 on every candidate, no `start()`-time stealing, and the
strict `probe()` of §4.2.

### 3.2 Publishing `kern.hv_support` (writing `hv_support_available`)

**Facts.**
- `kern.hv_support` is `SYSCTL_INT(_kern, OID_AUTO, hv_support, CTLFLAG_KERN | CTLFLAG_RD | CTLFLAG_LOCKED,
  &hv_support_available, 0, "")` (`bsd/kern/kern_sysctl.c`). The variable is a plain `int` in
  `osfmk/kern/hv_support_kext.c`, set once by `hv_support_init()` = `vmx_hv_support()` on x86. On AMD the CPUID.VMX
  test fails first, so it is 0. The exported reader `hv_get_support()` returns it. Neither xnu nor AppleHV reads it to
  decide anything else; the trap path doesn't check it (A0).
- It is **not exported** to kexts; it is an external symbol in the kernel's symbol table, in `(__DATA,__common)`,
  i.e. ordinary writable data (A0b B6; the running kernel's UUID equals the KDK's).
- Who reads it. In the kernel, nobody: no kext in the 25G241 KDK (886 binaries) imports `_hv_get_support` or
  `_hv_support_available`, and only AppleHV imports `_hv_set_traps`. In user space: Apple's documentation tells every
  client to (§2 item 1); **Virtualization.framework refuses every configuration while it is 0** (A0c Q1), so Docker
  Desktop's and UTM's VZ backends can't start either; and **`remoted`**, a KeepAlive LaunchDaemon, reads it once per
  process at boot (§3.2.1). libvirt's probe reads it and Docker's user docs name the check; RyzenHV's author reports
  QEMU builds and Parallels refusing without it. Current QEMU doesn't read it; UTM's new-VM wizard reads it through
  VZ (§2 item 1).
- There is no KPI, boot-arg or sysctl write path for it (`CTLFLAG_RD`).
- Who writes it in 25G241. Only two places:
  - `kernel_bootstrap_thread()` at +0x4ba, where `hv_support_init()` is inlined (`osfmk/kern/startup.c` line 785 per
    the dSYM; the store is at 0xffffff80002b6a5a, before IOKit starts). Revision 6 corrects the function's name, which
    earlier revisions gave as `kernel_bootstrap()` (RE note, contradiction 1; A0b already had it right).
  - The exported `hv_support_init()` (0xffffff80003ffd10), which nothing in the kernel calls.

  No kext in the KDK references `_hv_support_init` or `_hv_support_available` (a string sweep of every binary under
  `System/Library/Extensions`). AppleHV's `hv_*` imports are the trap, callback, target, notifier and
  `hv_ept_pmap_create` functions plus `hv_disable`, a separate `int` at 0xffffff8000e296d4. So once our store is
  made, nothing on 25G241 sets it back.
- How to find it without the symbol table.
  - `hv_get_support()` is exported: the KDK's kpi.private symbol set (`Private`) lists `_hv_get_support`.
  - In 25G241 its whole body is the 12 bytes `55 48 89 e5 8b 05 <disp32> 5d c3` (`push rbp; mov rbp,rsp; mov
    eax,[rip+disp32]; pop rbp; ret`, at 0xffffff80003ffd30). The displacement resolves to `_hv_support_available`
    (0xffffff8000e296d0).
  - The bounds check needs no Lilu either: `_mh_execute_header` and `getsegbynamefromheader` are in the `Private`
    set, and `getsectdatafromheader` is in the `Unsupported` set.
  - The OID can be read from a kext: `sysctlbyname` is exported in **com.apple.kpi.libkern**, as an alias of
    `kernel_sysctlbyname` (both at 0xffffff80007e74f0 in the 25G241 kernel). This is read from the kernel's own
    `__LINKINFO,__symbolsets` (file offset 0xEB5000, all 9 KPI sets, version 25.6.0; H); `_kernel_sysctlbyname` is
    exported under its own name in no set. It agrees with xnu's `config/Libkern.exports` (xnu-12377.121.6). O11 is
    closed ([PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682), item 2).
  - `_hv_support_available` is in none of the 9 sets (PR-stage RE, item 5), so linking it by name would depend on
    OpenCore resolving a kernel external outside every KPI set. That is O24's probe; until a passing `make kclink`
    probe and an ADR amendment say otherwise, the decode below stands (criterion 2).
- For the rejected option A-L only. Lilu hands a kext its `KernelPatcher` only through `onPatcherLoad` callbacks.
  `requestAccess` returns TooLate once Lilu has finalised its requests (`kern_api.cpp:55-57`, set at 236-240). On
  macOS 11 and later Lilu finalises inside its hook of `PE_initialize_console(kPEEnableScreen)` and runs the
  callbacks afterwards from a thread call (`kern_start.cpp:92-113`).

**Mechanism.** One store, from a thread call that `start()` enters once every registration has succeeded. No waits,
no Lilu.
- **When.** Only after every registration has succeeded: callbacks, commpage, sysctls, and the trap tables last
  (§4.2). `start()` then enters a thread call (`thread_call_enter`, no delay) and goes on to `registerService()`.
  The publish below runs on that thread call (the Architect's ruling 5 on M1a, [rulings](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676485738)). The
  root-mount guard (steps 1 and 5) still proves on every boot that publishes that the store preceded user space.
- **Decode.** The publish reads the first bytes of `hv_get_support` (the address the PlugIn was linked against). It
  accepts exactly two shapes, each a complete function:
  - the frame form `55 48 89 e5 8b 05 <disp32> 5d c3` (25G241);
  - the frameless form `8b 05 <disp32> c3`.

  Anything else means D. The address is the end of the `mov` plus the sign-extended displacement. By construction
  that is the variable this function returns. Nothing is patched or routed; the code is only read.
- **Store.** It validates the address (condition 3), then:
  1. calls `vfs_rootvnode()`. If it returns a vnode, the root is already mounted: it drops the reference
     (`vnode_put`), takes D and logs a fault;
  2. checks that `hv_get_support()` returns 0, and that `sysctlbyname("kern.hv_support")` also reads 0 (an error,
     a wrong length or any other value refuses);
  3. stores 1 with a sequentially consistent atomic store, an `xchg` and so a full barrier;
  4. checks that `hv_get_support()` returns 1, and that `sysctlbyname("kern.hv_support")` now reads 1 too. The
     second read goes through the OID's own pointer, so it shows that the decoded address is the variable the sysctl
     reports, on this boot. On any mismatch, an error or a wrong length it stores 0 back and logs a fault.
     `sysctlbyname` takes only sleepable locks, and in a kernel thread `current_proc()` is `kernproc`. The thread
     call runs it with interrupts on and no lock held (the re-check of revision 5);
  5. calls `vfs_rootvnode()` again. NULL means the store became visible before the root was mounted, and so before
     launchd and every user-space reader (§3.2.1): `HVSupportOrdered = true`. A vnode (released at once) means the
     order isn't proven: `HVSupportOrdered = false` and a fault. The value stays 1, and T1 fails on that boot.

  It then logs the publish with `mach_absolute_time()` for T1 and sets the property `HVSupportPublished = true`.
- **Failure.** A failed decode, check or step-1 guard logs one fault and leaves the boot on D. Nothing waits. The
  exact fail-closed behaviour is in §3.2.2 and condition 6.

The value is never cleared: the trap tables are never released once registered (§4.2), so the backend it advertises
lives until shutdown. On D the backend still serves clients that don't check, and `HVSupportPublished = false` with a
reason says why.

This mirrors what xnu does on a real Mac: one store of a capability bit into this variable, computed from what the CPU
can do, before user space reads it. The differences are who stores it (the platform's backend instead of
`hv_support_init`), when (during IOKit matching instead of kernel bootstrap, §3.2.1) and the test (SVM instead of
VMX), because Apple's test is vendor-specific code that never knew AMD.

**Alternatives.**
| | Mechanism | Verdict |
|---|---|---|
| A | Store from a thread call that `start()` enters after the trap tables (ruling 5 at M1b), through the address decoded from Apple's exported `hv_get_support()`, bounds-checked and verified through it (above) | **Chosen.** One data store; truthful (only after the backend exists and the CPU can run it); before user space by §3.2.1; one step, in our own code |
| A-L | The same store through `_hv_support_available` resolved by name with Lilu's `KernelPatcher::solveSymbol`, made by whichever of Lilu's `onPatcherLoad` callback and `start()` finished second (the first revision after review 1) | Doesn't depend on the code's shape, but needs Lilu. `requestAccess` answers TooLate if Lilu finalised first, which couldn't be ruled out. The callback runs from Lilu's thread call at the end of the PCI configuration, a second step with no code order before launchd. Superseded by A, which removes both |
| B | OpenCore kernel patch of `vmx_hv_support()`/`hv_support_init()` | Patches Apple code; reports 1 even when our kext didn't load or SVM is off (a lie). Worse than first written: `vmx_hv_support()` also feeds `pmap_ept_support_ad`, which is followed by a read of a VMX capability MSR (`osfmk/x86_64/pmap.c`, around line 949), so forcing it to 1 would likely fault in `pmap_init` (review 1) |
| C | Unregister xnu's `kern.hv_support` OID and register ours | Needs the unexported OID symbol anyway; rewrites the kernel's sysctl tree; races with readers |
| D | Leave it 0 | A documented public interface says "unavailable" while the API works; clients that follow Apple's guidance refuse, Virtualization.framework can't run any guest (parity target 5 becomes impossible), and remoted skips its virtual-machine device. Fails parity |
| E | Decode `hv_get_support()`'s instructions for the address and store from user space, triggered by a LaunchDaemon at boot (RyzenHV) | After launchd has started, so after the first readers can run, from a user-space helper. **Explicitly out** |
| F | Decode and store from `start()`. AMDVirt then stores again every 5 s for 5 minutes "if something put it back", on the premise that AppleHV may store 0 (`kext/Source/HvFrontend.cpp:1664-1785`). amdhv stores once (`kext/Source/core/Frontend.cpp:2089-2098`, decoder `kext/Source/svm/HvSupportDecode.hpp`). Neither checks the section bounds | The repeated store is a polling workaround, and its premise doesn't hold on 25G241 (the writer facts above). The missing bounds check turns a future read-only placement into a panic. A is F's decode with condition 3 added and the loop removed |

**Argument.**
- The parity rule is about what a real Mac does and about not shipping fix-ups. A real Mac's kernel says
  `kern.hv_support: 1` from boot on hardware that can run the backend. Option A produces that observable state from
  kernel code, before user space reads it (§3.2.1), gated on the real capability, with no user-space component,
  polling, timing or boot-arg.
- It is not what a real Mac's driver does: there the kernel computes the bit and no driver writes it. Review 1 therefore
  classed A as **platform enablement**: the same class as the AMD_Vanilla kernel patches already in config.plist for
  the same root cause (xnu's vendor-specific CPU code doesn't know AMD), but narrower: one aligned `int` store, at the
  address Apple's own exported reader loads from, verified through that reader. It is a private-state write, and the
  ADR says so plainly.
- B and C reach the same observable state with more intrusion and less truth. D breaks the documented interface. E
  and F's loop are the workarounds this ADR exists to avoid. Compared with A-L, A trades independence from the code's
  shape for an ordering with one step instead of two and no TooLate case. The shape is fixed per pinned build and
  checked before approval (condition 7), and a mismatch fails closed to D.

**Conditions the implementation must meet (checked in review):**
1. Store once, from the thread call `start()` enters only after the SVM probe passed and every registration
   succeeded (trap tables last; ruling 5). Nothing waits, and no thread but that call takes part. A build that
   can't create a VM yet (M1's production build) doesn't enter it at all.
2. The address comes only from an exact match of one of the two whole-function shapes of `hv_get_support()` above.
   No partial match, no scanning, no other function.
3. Before the store:
   - the address is 4-byte aligned;
   - it lies inside the running kernel's `__DATA,__common` section, taken from the kernel's own Mach-O header in
     memory (`getsectdatafromheader(&_mh_execute_header, "__DATA", "__common", &size)`);
   - the section's address is shifted by `&_mh_execute_header` minus the `__TEXT` vmaddr in that same header. The
     header sits at `__TEXT`'s start (file offset 0), so the shift is 0 for a slid header and the slide for an
     unslid one (O12);
   - the test is `start ≤ addr` and `addr ≤ end − 4`, computed so neither side can wrap;
   - `hv_get_support()` reads 0, and so does `sysctlbyname("kern.hv_support")`.

   After the store, both read 1, else store 0 and log a fault. A store to read-only memory would be a panic, not a
   read-back mismatch, which is why the bounds check comes first.
4. Never cleared: the trap tables are never released (§4.2).
5. No user-space, sysctl or boot-arg path can change it.
6. Fail closed (§3.2.2). A failed decode, a failed check or a mounted root at step 1 means D for this boot:
   - nothing is written;
   - exactly one fault line, naming the check;
   - `HVSupportPublished = false`, with the reason as a property;
   - the rest of RyzentoshCPU keeps working.

   The read-back (step 4) is the only check after the store, and its failure stores 0 back. T16 tests this.
7. Re-verified for every pinned build before the Orchestrator approves it:
   - the bytes of `hv_get_support`;
   - the variable's section;
   - that the `kern.hv_support` OID's `arg1` is the decoded address, statically. Mechanism step 4 also checks this
     on every boot through `sysctlbyname`, while the read through `hv_get_support()` only shows that the store
     landed, since it reads the address the decode came from;
   - that `make kclink` links `sysctlbyname` from kpi.libkern. The set membership is read from the kernel's
     `__LINKINFO,__symbolsets` (O11 closed, PR-stage RE item 2); the link itself is proven by the build;
   - the writer sweep (kernel and kexts);
   - the reader sweep (kexts and remoted);
   - the publish order of §3.2.1, including that the only NULL store to `rootvnode` precedes `bsd_utaskbootstrap`.
8. The root-mount guard: no store once `vfs_rootvnode()` returns a vnode, and `HVSupportOrdered` recorded from the
   second call (mechanism steps 1 and 5).
9. The store is a single atomic, sequentially consistent store, so it is globally visible before the step-5 read.

**Lead's position after review 1 and the prior art: platform enablement with a disclosed dependency on the shape of
one exported function.**
**Ruling (review 1, carried over to A by review 2): not a workaround; platform enablement**, under the conditions
above (§12). Review 2 added conditions 8 and 9 and the OID check in condition 7. With condition 8, every boot that
publishes proves its own order (§3.2.1), and every other boot is D with a fault.

#### 3.2.1 Ordering before the first reader

Review 1 accepted the store only if it is ordered before the first reader by argument, with no wait in `start()`
(§12). With A, the store runs on our own thread call, which `start()` enters with no delay once the trap tables are
registered (ruling 5 at M1b); no other kext takes part and nothing waits.

**Facts (code order).**
1. The PlugIn's personality matches IOResources with `IOResourceMatch` "IOKit", like AppleHV's (§4.1). xnu publishes
   that resource in `IOService::publishPMRootDomain()` (`IOService.cpp:1652-1658`). In 25G241 that function's only
   caller is `IOPMrootDomain::start` (0xffffff8000a5b120; disassembly). `publishResource` re-registers IOResources,
   and IOKit runs our `probe()` and `start()` in the matching pass that follows.
2. The root volume is on PCIe NVMe (`PCI0/GPP1@1,2/…/IONVMeController`, bench boot log). PCI devices are published
   only after the boot PCI configuration: 25G241 IOPCIFamily's `IOPCIConfigurator::configure(unsigned)` (KDK binary,
   0x2f05e) logs "[ PCI configuration end, bridges %d, devices %d ]" right after its final `setConsoleInfo(NULL, 6)`
   at 0x2f41a. The public `IOPCIConfigurator.cpp` has the same order (`configure()`, lines 3306–3385; the boot call
   at line 706). So the root device can't exist before that line, and launchd is exec'd only after the root mount.
3. The first reader is `remoted`, a LaunchDaemon with KeepAlive true and ProcessType Interactive
   (`com.apple.remoted.plist`). In its 25G241 x86_64 slice, `sysctlbyname("kern.hv_support")` (0x10003c3fb, in the
   function at 0x10003c3de) runs in a block (literal at 0x1000645d0) passed to `dispatch_once` (stub 0x10004e639).
   It caches `value != 0`, ORed with a second check (0x10003a68d), in a flag (0x10006e340). The flag decides whether
   remoted logs "initializing virtualmachine device" and sets that device up. It reads once per process lifetime, so
   a late store would leave it on 0 until it restarts.
4. No kext reads it (sweep above). The other known readers are client processes that call the API; like remoted, they
   run only after launchd has started.

**Measured** (bench boot log, the boot of 2026-12-07 19:47Z):

| Event | Time | After PCI configuration end |
|---|---|---|
| PCI configuration end | 48.368 | — |
| `boot-uuid-media` published, BSD root | 48.418 | +50 ms |
| launchd's first line | 48.852 | +484 ms |
| remoted | 49.363 | +995 ms |

None of our current kexts matches IOResources on "IOKit" (they match IOPCIDevice and IOPlatformExpertDevice), so the
PlugIn's own start time is first measured by T1 on the first candidate boot.

**What code order does not give.** It doesn't say how soon after the "IOKit" publication IOKit's config thread
reaches our `start()`. IOResources jobs go to the head of the queue and always get a config thread
(`IOService.cpp:6140-6151`). But `probeCandidates` starts each category's winner one after another on that thread
(`IOService.cpp:4187-4254`), so a slow `start()` of another IOResources/"IOKit" driver delays ours. So does loading
our libraries; Sandbox is the only one that isn't already loaded at that point (§4.1). Since ruling 5 the store also
waits for a thread-call thread to pick the call up: scheduling latency, with no dependency on another kext.

**Per-boot proof (condition 8): the root-mount guard.**
- xnu's `bsd_init()` sets `rootvnode` when it mounts the root, and only later starts launchd, the first user process.
  In 25G241 it sets `rootvnode` at `bsd_init.c:934` (0xffffff80007790ec, inlined `set_rootvnode`) and starts launchd
  through `bsd_utaskbootstrap` at `bsd_init.c:1093` (0xffffff800077a1c7). The kernel has six stores to `rootvnode`.
  The only NULL store is in `imageboot_mount_ramdisk` (`imageboot.c:958`, 0xffffff8000779a9e). It is reached from
  `bsd_init.c:1033`, before line 1093, and sets the root again at `imageboot.c:987`. The other writers store a
  referenced vnode: `set_rootvnode` (also called from `vfs_switch_root`), `checkdirs` (`vfs_syscalls.c:2814`) and
  `imageboot_mount_image` (`imageboot.c:502`). So `rootvnode` is never NULL once launchd exists (review 2
  confirmation, from the dSYM).
- `vfs_rootvnode()` (kpi.bsd) tests `rootvnode` for NULL before it takes any lock (25G241: 0xffffff80004b0980–098f,
  review 2). It returns with an iocount from `vnode_get` (0xffffff80004b09ac), so every non-NULL result is released
  with `vnode_put`. It also returns NULL when `vnode_get` fails (0xffffff80004b09b1–09b5). By the reviewer's reading
  of `vnode_get`, that needs a dead root vnode, which only happens at shutdown.
- Our store is a full barrier (condition 9). On `bsd_init`'s side, the `rootvnode` store is followed by locked
  instructions (lock releases, creating launchd's thread) long before any user process runs. A user process reading
  a stale 0 would need that store to still sit in its CPU's store buffer across all of them. So "NULL before the
  store, NULL again after it" orders the store before the root mount, and so before launchd and every user-space
  reader (review 2 confirmation).
- No kernel reader exists (the sweep, fact 4).

This proof doesn't depend on remoted being the first reader, and it holds on every boot, not only on tested ones. A
publish that runs late (a late `start()`, or a thread call picked up late) finds the root mounted at step 1 and takes
D, visibly, instead of publishing late. If the root
appears between steps 1 and 5, `HVSupportOrdered = false` records it. This replaces the old root-mount idea, which was
rejected only under A-L's timing: there the store ran from a thread call queued at the end of the PCI configuration, 50
ms before the root mount. A guard on launchd's existence (`proc_find(1)`) stays rejected: before `procinit()` the smr
pid hash is zeroed (`bsd/kern/kern_proc.c`).

**Verification.** T1 records on every candidate boot:
- `HVSupportOrdered = true`;
- the publish's `mach_absolute_time` against "PCI configuration end" (the margin, which tells whether D could ever
  trigger on this machine);
- remoted logging "initializing virtualmachine device". remoted's second check (0x10003a68d) reads as an
  internal-variant check (review 2), false on a customer install, so that line means it read 1.

**O15 (b), answered by the Orchestrator on 2026-12-08:** a boot whose `start()` comes after the root mount runs as D.
T1 keeps a tally across candidate boots and reports each such boot with its timeline. If more than 1 in 10 runs as D,
the Lead takes the data back to the Orchestrator.

#### 3.2.2 Deviation from PHASE2-PLAN

PHASE2-PLAN as accepted in CPU#3 (0a5d175) said the store goes "through the resolved symbol (Lilu), never by decoding
code". Option A decodes code. Revision 2 made that change without calling it a deviation from the accepted plan. This
subsection does, and PHASE2-PLAN's A1 bullet now points here.

**Why decode plus bounds beats symbol resolution here.**
- **No Lilu dependency.**
  - Resolving `_hv_support_available` by name means Lilu's `KernelPatcher::solveSymbol`. The publish would then
    depend on a third-party kernel patcher loading, its API and its timing, all for one address.
  - A symbol-table walk of our own would avoid Lilu but is rejected too. It reads far more private structure (the
    kernel's `LC_SYMTAB`, string table and the KC layout) than the 12 bytes of one exported function, and it would be
    a second copy of Lilu's resolver.
  - The PlugIn links only Apple's KPIs (§4.1). RyzentoshCPU's sensor part already depends on VirtualSMC, and so on
    Lilu; the HV PlugIn deliberately doesn't. So a Lilu or VirtualSMC problem can't take the hypervisor down, and the
    other way round.
- **No TooLate case.**
  - Lilu hands out the patcher only through `onPatcherLoad` callbacks, and `requestAccess` answers TooLate once Lilu
    has finalised (§3.2 facts).
  - The callback runs later, from Lilu's thread call at the end of the PCI configuration. So A-L had two
    asynchronous steps, one of them another kext's, and no code order before launchd.
  - A is one step on our own thread call, entered at once at the end of `start()` (ruling 5). Nothing can refuse it
    as TooLate, and the root-mount guard proves its order on every boot that publishes (§3.2.1).
- **The cost.** A gives up independence from the code's shape. The shape is fixed for the pinned build and checked
  before a build is approved (condition 7). A mismatch fails closed (below).

**What makes it not the forks' workaround.** RyzenHV, AMDVirt and amdhv decode the same function (§3.2 table, rows E
and F; the prior-art note §3). A differs in each point the parity rule cares about:
- **Exact byte-shape match on our pinned build.** Only the two complete bodies of §3.2 are accepted, every byte
  compared except the displacement: no prefix match, no scanning, no other function (condition 2). Each pinned build
  is checked before approval (condition 7). amdhv's decoder matches the same two shapes, but nothing re-checks them
  per build. RyzenHV and AMDVirt accept the frame form only.
- **Section bounds.** Before anything is written, the address must be aligned and inside the running kernel's own
  `__DATA,__common` (condition 3). None of the forks checks this. For them, a future read-only placement is a panic;
  for A it is a refusal.
- **A single write.** One sequentially consistent store, never repeated and never undone:
  - no timer, loop or thread (AMDVirt stores again every 5 s for 5 minutes);
  - no boot-arg (RyzenHV's store is off unless `rhv_hv_sysctl=1`);
  - no user-space part (RyzenHV shipped a LaunchDaemon that triggers the store at boot, once launchd runs it);
  - no toggle and no un-publish: amdhv can set or clear the value from its user client (`core/UserClient.cpp:153`)
    and clears it in `stop()` (`core/Frontend.cpp:2154`). Condition 5 excludes both.
- **Truthful and ordered.** The store happens only after the SVM probe and every registration have succeeded, and it
  is proven to land before any user-space reader (§3.2.1). The forks publish after evicting AppleHV at run time, with
  no ordering argument.

The read-back through both readers (step 4) is not a distinction: all three forks read back through
`hv_get_support()` and the OID too (§12, revision 5).

**Fail closed.** Take a shape or bounds mismatch, for example on a macOS build nobody has re-verified:
- **Nothing is written.** Every check that can refuse runs before the store, and a refusal ends the publish. The
  read-back (step 4) is the only check after the store. If it fails, the publish stores back the 0 that step 2 read.
- `kern.hv_support` stays 0, the value xnu set.
- **Exactly one fault line**, naming the check that failed: shape, bounds, initial value, root mounted, or read-back.
- `HVSupportPublished = false`, with that reason in `HVSupportReason`.
- **Everything else keeps working.**
  - `start()` still returns true, and the trap tables stay registered, so clients that don't check still run (D).
  - The sensors, the MCE block and power management don't depend on the publish at all.
- No panic, and no retry later in the boot.

T16 (§9) tests this on hardware with test-only builds, and the host tests drive every refusal path.

Step 5 is not a refusal. If the root appears between steps 1 and 5, the value stays 1 with `HVSupportOrdered = false`
and a fault, as review 2 accepted, and T1 fails on that boot.

If a future xnu ever made `hv_get_support()` read a different variable than the OID, the decode could still match.
The store would then hit an `int` in `__DATA,__common` that read 0. Step 4's OID read would then fail, so the publish
stores 0 back and the boot is D, with no value left changed.

### 3.3 Code base: amdhv, and what is not taken

**Base (decided after the #15 survey, 2026-12-07).** A1's code starts from **amdhv @627b9f1** (nofendian17/amdhv).
Revision 6 keeps that base. Single files may also be copied from amdhv @923cb26, which is v0.7.0 content: lazy
2 MiB pinning, idle time and new headers. The control plane's `upstreams.yaml` pins that commit. Each such file gets
its own PROVENANCE row naming 923cb26. A license-auditor pass runs before the first copy.
amdhv is a native-only rewrite of RyzenHV ("simplified rewrite of the RyzenHV project", `README.md:8`) and carries
RyzenHV's MIT notice unchanged (`LICENSE:3`, Illia Haidai). RyzenHV @99627c6 stays the lineage. Its code shows why
amdhv is the better start (paths under `kext/Source/`):
- It wires task and thread traps 0–13, AppleHV's 14 per table (`core/Frontend.cpp:1852-1862`). RyzenHV lacks
  address spaces and the APIC family (F-0002), and AMDVirt stubs spaces, PIO notifiers, `vm_request` and MSI (§7).
- It honours `run_until` deadlines (`core/Frontend.cpp:1381-1386`, `policy/RunDeadline.hpp:26-32`).
- It derives its VMX capability words from what it implements (`vmcs/VmcsCaps.hpp:85-222`), the rule of §4.8.
- It always checks the entitlement (`core/Frontend.cpp:417-430`).
- It keeps the GIF order (`svm/SvmRun.S`: CLGI at line 59, STGI at line 127).
- It validates XCR0 (`policy/FpuState.hpp:44-56`) and always intercepts #DB, #AC and #MC (`vmcs/VmcsState.hpp:116-117`).
- It has 23 host tests (`tests/`) and no shim, client patcher or app.

The author's validation host is a Ryzen 5 3600 (Zen 2) on macOS 15.8.3, re-validated on 26.7.3 from 2026-11-28. The
records include a 32-minute VZ guest and host S3 with a live VZ guest (`docs/COMPATIBILITY_CHECKLIST.md:51,
384-392`). Those rows don't name the OS, so "VZ on 26.7.3" is inferred from the dates. Nothing covers Zen 4 or 26.7.1.

**Licence (license-auditor, 2026-12-07): OK to copy, with conditions.** No third-party-licensed code was found. amdhv
shares only three trivial lines with AMDVirt alone (the Ho Hoang Nam notice), and none is copyrightable. Before any
file is copied:
1. Each copied file gets `SPDX-License-Identifier: MIT` and the upstream copyright line, since amdhv has no
   per-file headers. amdhv's LICENSE ships with the kext. Revision 6: the exact header form and the LICENSE path are
   the A1 PR's audit, recorded in §6; that form supersedes the bare `Copyright (c) 2026 Illia Haidai` line.
2. PROVENANCE gets a row per file (source path @627b9f1, what changed), plus a "studied, not copied" row for bhyve
   and KVM, which amdhv's comments cite.
3. The Apple-derived tables (`vmcs/VmcsFields.def`, `memory/HvSlots.hpp`, `svm/HvMsrs.hpp`) are re-derived in our
   tree from the SDK header and A0's tables, not copied.
4. Closed (Orchestrator, 2026-12-08): no upstream issue. amdhv's contributors have no copyright lines of their own:
   the only copyright line in the tree at 627b9f1 is `LICENSE:3`, which the README says is RyzenHV's and must be
   kept. The full history at 627b9f1 has 219 commits. The GitHub contributors are nofendian17, OverlordDev, bluefield-creator
   (three SVM commits in files A1 would copy, among them `core/Vm.cpp`, `core/VmRun.cpp`, `svm/MsrMap.hpp` and
   `vmcs/VmcsState.hpp`), Astral420 and suwardhana, and PROVENANCE lists every git author name. The MIT grant in the
   repository's LICENSE covers all of their contributions. The Orchestrator confirmed that its ruling covers every
   contributor. PROVENANCE's planned amdhv row records this.

**Not taken from amdhv.** Each item has its replacement in this ADR:
- The boot-args (`amdhv_enable_svm`, `amdhv_hv`, `amdhv_hv_sysctl`, `amdhv_apic`, `amdhv_tpr_shadow`,
  `amdhv_fpu_check`, `-amdhv_off`). Replacement: no switches. The PlugIn registers when `probe()` passes (§4.2) and
  enables SVM per CPU at the first VM (§4.6).
- Run-time eviction: `registerTraps` releases AppleHV's tables and callbacks before registering
  (`core/Frontend.cpp:1922-1961`), and `setMode` can unregister. Replacement: §3.1's category hold, and tables that
  are never released (§4.2).
- The `kern.hv_support` store without a bounds check or root-mount guard (`core/Frontend.cpp:2001-2111`).
  Replacement: §3.2.
- The IOKit sleep notifier (`core/AMDHV.cpp:128-159`) and the `IOSleep(20)` suspend wait (`core/VmRun.cpp:156-181`).
  Replacement: the kernel's own `suspend`/`resume` callbacks (§4.4).
  - amdhv tears SVM down from IOKit's WillSleep while user threads still run, so a run can meet a half-suspended
    backend.
  - Its first answer there, `kIOReturnNotReady`, killed a VZ guest with SIGILL (`docs/SLEEP_S3.md:89`); its fix is a
    polling wait.
  - xnu calls `suspend` with every other CPU off (A0b B2), so no run can observe that state and nothing waits.
- The 10 ms run slice. Replacement: §4.8's deadline thread call.
- Thread traps that don't check that the VM is alive. Replacement: the dead-VM rule (§4.4, task_destroy).
- Pinning at map time. Replacement: lazy pinning (§4.7).
- The 16-entry tables (replaced by AppleHV's 14), its IOUserClient and its tools.

**Not taken from RyzenHV.** amdhv already lacks most of it:
- the shim mode, `HvPatch.cpp` (client memory patching) and the per-process special cases by `p_comm`;
- its `kern.hv_support` store (an in-kernel decode of `hv_get_support()`, `kext/Source/HvFrontend.cpp:1459-1530`,
  behind boot-arg `rhv_hv_sysctl=1`) and the LaunchDaemon that triggers it;
- run-time eviction of AppleHV (`HvFrontend.cpp:1388-1420`) and the boot-arg switches (`rhv_*`);
- its IOUserClient and tools, and the 16-entry trap tables;
- keeping `EFER.SVME` set on every core while no VM runs (which is also what breaks VirtualBox 6's own driver,
  RyzenHV issue 2).

## 4. Design

### 4.1 Bundle, personality, libraries

- PlugIn `RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUHV.kext`, bundle `com.ryzentosh.cpu.hv`, its own OpenCore
  `Kernel/Add` entry (MinKernel/MaxKernel 25.x, like the MCE block). It depends on neither Lilu, VirtualSMC nor the
  sensor service: the backend holds even if the sensor kext fails or Lilu is off.
- Personality `RyzentoshCPUHV`: `IOProviderClass` IOResources, `IOResourceMatch` "IOKit", `IOMatchCategory`
  "AppleHV", `IOProbeScore` 1000, `IOClass` RyzentoshCPUHV. No user client: AppleHV's `IOUserClientClass` names a
  class that doesn't exist and nothing opens the service (A0b B1, A0c Q3).
  AppleHV has no `IOProbeScore` and no `probe` override (RE note Q3), so it simply loses the category to this
  personality. There is no eviction (`hv_release_traps`) and no boot-arg (revision 6). `hv_set_traps` and
  `hv_set_callbacks` refuse a second registration anyway.
- Libraries (KPI-set membership checked against the 25G241 KDK's symbol sets where named):
  - kpi.bsd: sysctl; `vfs_rootvnode` and `vnode_put` for §3.2's guard.
  - kpi.iokit, kpi.libkern.
  - kpi.mach: `thread_call_allocate_with_options`, `thread_call_enter_delayed`, `thread_call_free` for deadlines (§4.8).
  - kpi.private: `hv_*` including `hv_get_support`; `hv_io_notifier_grp_*`; `mp_cpus_call`/`mp_cpus_kick`;
    `thread_call_cancel_wait`; `proc_sdk`, `cs_valid`, `csproc_hardened_runtime`; `_mh_execute_header`.
  - kpi.unsupported: `mp_rendezvous_no_intrs`, `getsectdatafromheader`.
  - com.apple.security.sandbox: `sandbox_proc_has_sandbox`, the same library AppleHV links, for its pre-11-SDK rule
    (A0).
  - No Lilu (§3.2).

  `make kclink` must prove OpenCore links all of them into a Boot KC copy.
  - The sandbox library is new for this repo.
  - kpi.private isn't: the PM PlugIn already links it (`src/pm/Info.plist`, B1). Revision 6 corrects this; earlier
    revisions called it new.
  - M1 declares and imports no sandbox symbol: the library arrives with M2's `vm_create` policy (§4.12) and gets
    its `make kclink` proof then (§12 "M1b").
  - The RE reads OpenCore's KC mode as linking it for a non-Apple kext (medium confidence). The proof is still open
    (§11, O24).
- Load order of the sandbox library. Sandbox is in the Boot KC, has no personality and depends on AMFI. The 25G241
  bootstrap thread loads it right after starting IOKit: `PE_init_iokit()` at 0xffffff80002b6b2d, then
  `mac_policy_initmach()`'s `load_security_extensions_function()` at 0x2b6bed, before `mac_late` = 1. Bench tags:
  AMFI 28, Sandbox 46, Lilu 57.

  If our matching wins that race, OSKext loads Sandbox and AMFI as our dependencies first. That is the same pre-
  `mac_late` window, a few ms earlier, serialised by OSKext's lock. T1 records the tags.
- Logging: `os_log` subsystem `com.ryzentosh.cpu`, category `hv`. Kdebug as AppleHV does it: AppleHV imports
  `kernel_debug`/`kdebug_enable`. There are no `hv_trace_guest_*` KPI symbols (the KDK's `Private` set has none), so
  the PlugIn emits AppleHV's event codes, read from its `kernel_debug` call sites at implementation, and
  `ktrace`/Instruments show guest entries and exits the same way.

### 4.2 Lifecycle

`probe()` returns NULL (AppleHV takes the slot, §3.1) unless, on the CPU it runs on, all of these hold. Every gate is
hard and fails closed (ruling 2 on M1a); they are checked in this order and the first that fails names the reason
(`hvProbeReasonString`, `src/model/HvProbe.h`):
- vendor AMD and family 19h (the only family tested; others are declined like v0.1 does): `not-amd`, `family`;
- CPUID Fn8000_0000 EAX ≥ 8000_000A, so the SVM leaves exist: `ext-leaves`;
- CPUID Fn8000_0001 ECX.SVM: `no-svm`;
- VM_CR (C001_0114) was read (`vm-cr-unreadable` otherwise), and SVMDIS = 0 (`svm-disabled`; `svm-disabled-locked`
  when LOCK is also set: LOCK only names the reason);
- every SVM feature the design uses, from Fn8000_000A:
  - EDX NP (bit 0);
  - LbrVirt (1; guest DEBUGCTL lives in the VMCB only with LBR virtualization on, §4.10);
  - NRIPS (3);
  - VmcbClean (5);
  - FlushByAsid (6), DecodeAssists (7), V_SPEC_CTRL (20) and VNMI (25);
  - EBX ≥ 64 ASIDs (`few-asids`).

Neither VERW_CLEAR (Fn8000_0021 EAX[5]) nor the microcode patch level is a gate. They only decide whether mitigation
A is offered (§4.13). Family 19h includes Zen 3, which has no VNMI; this list declines it.

The bench passes every gate (native CPUID on 25G241, read-only `tools/pcheck/cpuidump`, 2026-12-07 20:30Z): leaf 1
EAX 0x00a60f12 (family 19h, model 0x61, Zen 4 Raphael) with the hypervisor bit clear; Fn8000_000A SVM revision 1,
EBX 32768 ASIDs, EDX 0x1ebfbcff with NP, LbrVirt, NRIPS, VmcbClean, FlushByAsid, DecodeAssists, V_SPEC_CTRL and VNMI
set.
Fn8000_0021 EAX 0x00062fcf has AutomaticIBRS but not VERW_CLEAR, which Zen 4 never enumerates. So whether
mitigation A is offered there depends on the patch level (§4.13, §8).
Only VM_CR.SVMDIS, an MSR, still waits for bridge 0008 (O8). Deciding from one CPU matches xnu, whose
`hv_support_init()` also decides from the BSP; at the first VM every CPU is checked again (§4.6). The application
processors may not be online yet when IOResources matching runs (RyzenHV issue 1), so `probe()` and `start()` touch no
other CPU.

The PlugIn's kmod start does nothing; no hardware is touched before `probe()`.

`start()` follows `AppleHV::start` (A0 Q2) except that the trap tables come last: allocate locks and the VM/vCPU
registries (§4.5) → `hv_set_callbacks` → allocate the clock commpage → register `kern.hv.*` → set diagnostic
properties → `hv_set_traps(HV_TASK_TRAP)` → `hv_set_traps(HV_THREAD_TRAP)` → enter the thread call that publishes
`kern.hv_support` (§3.2; ruling 5) → `registerService()`. `start()` ends at "registered, publish scheduled". A
failure before the first `hv_set_traps` undoes `start()`'s own steps in reverse and returns false, and AppleHV then
takes the category as today (ruling 1: the unwind stops at the task table). If the thread table fails after the task
table succeeded, the task table stays registered and every task trap returns HV_ERROR from then on (a released table
could still be executing on another CPU, below). That fails closed (ruling 6): nothing is scheduled or published, so
`kern.hv_support` stays 0; exactly one fault line; `HVSupportReason` is `thread-traps`. `start()` still returns true,
so the service keeps the category and stays loaded. Every failure logs exactly one fault line. Nothing in `start()`
touches EFER or allocates per-CPU SVM state.

**No stop, no unload once registered.** `hv_release_traps` isn't synchronised with traps already executing on other
CPUs (`hv_support_kext.c:158`), so the PlugIn never releases a table it registered. Once `hv_set_traps` has succeeded:
the service refuses termination (its `terminate()` and `requestTerminate()` return false), so `stop()` is reached only
when `start()` failed before the traps; and the kmod stop routine returns KERN_FAILURE, so `kextunload` fails. The
stop routine is a runtime gate (ruling 4): it asks the PlugIn, which refuses from the moment
`hv_set_traps(HV_TASK_TRAP)` is called and allows the unload before (a declined `probe()`, or a `start()` that failed
and was undone). The backend lives until shutdown, as AppleHV does in practice.

### 4.3 Trap ABI

The tables have exactly 14 entries each, in Apple's order and with Apple's argument structs, checks and error codes as
recorded in A0 Q1 (task traps 0–13, thread traps 0–13, `vm_request` and `vcpu_request` sub-operations). Error codes:
HV_ERROR 0xfae94001, HV_BUSY 02, HV_BAD_ARGUMENT 03, HV_NO_RESOURCES 05, HV_NO_DEVICE 06, HV_DENIED 07, HV_FAULT 08
(SDK name, A0c Q4), HV_UNSUPPORTED 0f. HV_FAULT is not the answer to every copyin fault: `vm_create` and
`vm_request` return it, but `vm_map` (task trap 4) and `vcpu_create` return HV_ERROR for theirs (A0 Q1; PR-stage RE
item 3). Each trap keeps AppleHV's own code. The framework passes `hv_vm_create`'s code through
unchanged and turns any `hv_vcpu_create` failure into HV_ERROR (A0c Q6), so the kernel codes are what clients see.
Every user pointer goes through `copyin`/`copyout` with the struct size A0 recorded; every index and size is
range-checked before use; nothing from user space is trusted.

**Thread traps 3, 4 and 10 take the framework's MSR index, not the MSR number** (revision 6 corrects A0 Q1; RE note
Q4).
- The traps: 3 is managed MSR on, 4 is managed MSR off, and 10 is `set_msr_access` with argument
  `(flags << 32) | index`.
- The index is `msr_addr_to_id(msr) >> 16`. It is bounds-checked as ≤ 0x99, as AppleHV does.
- Thread trap 10 keeps READ and WRITE as separate bits. `hv_vcpu_enable_native_msr(…, true)` is thread trap 3,
  followed by thread trap 10 with flags 3 (READ|WRITE). `false` is thread trap 4.

A1 implements every trap except the in-kernel APIC family and VMCS shadowing. Until A2:
- `vm_create` with `HV_VM_ACCEL_APIC` (flag bit 10) returns **HV_ERROR**. Earlier revisions said HV_UNSUPPORTED;
  this is revision 6's decision. AppleHV's `vm_create` returns only 0, HV_ERROR, HV_DENIED or HV_FAULT, never
  HV_UNSUPPORTED, so HV_ERROR is the Apple-consistent refusal (O13). This is a documented partial row until A2
  (ownback/Ryzentosh#93).
- On a VM without the in-kernel APIC, AppleHV's answer is HV_NO_DEVICE, returned before any copyin (O13, answered
  in the RE addendum). It covers three traps:
  - task trap 10 (`vm_request`);
  - task trap 11 (`vm_intr_msi`);
  - thread trap 13 (`vcpu_request`).

  A1 creates no APIC VM, so this applies to every A1 VM. MSI delivery is A2.
- thread trap 8 (`set_shadow_access`) returns HV_UNSUPPORTED, AppleHV's answer without VMCS shadowing.

Both missing features are **parity gaps**: every Tahoe-capable Mac has the in-kernel APIC and VMCS shadowing. Each gets
a matrix row and an issue until A2 closes it (§8). Virtualization.framework and QEMU create VMs without the in-kernel
APIC (A0 Q7; QEMU `hv_vm_create(HV_VM_DEFAULT)`), so A1 still reaches every exit target in §2.

What VZ needs is confirmed from the 25G241 binary. The x86_64 slice of the VZ XPC service
(`com.apple.Virtualization.VirtualMachine`) imports exactly these Hypervisor.framework calls:
- `hv_vm_create/destroy/map/unmap/protect`;
- `hv_vcpu_create/destroy/run_until/interrupt/invalidate_tlb/read_register/write_register/read_msr/write_msr/
  enable_native_msr/set_tsc_relative`;
- `hv_tsc_clock`, `hv_vmx_read_capability`, `hv_vmx_vcpu_read_vmcs/write_vmcs`.

There is no APIC, address-space, PIO-notifier or MSI call, and no other x86 `hv_*` name among its strings, so nothing
is looked up at run time. amdhv's trap log of a running VZ VM agrees: task traps 12/13 and thread traps 1/7 on the
hot path (`docs/CAPABILITIES.md:40-60` @627b9f1). So A2 isn't on VZ's path. T5/T6 depend only on A1 and on O4/O9.

PIO notifiers (task traps 8/9) use xnu's own `hv_io_notifier_grp_alloc/add/remove/fire/free` (kpi.private), the same
implementation AppleHV calls. Address spaces (task traps 2/3, thread trap 6) are NPT roots (§4.7).

**`hv_vm_map` (task trap 4): AppleHV's checks, in order** (O21, answered: [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682), item 3; H for AppleHV,
M where marked). The framework checks nothing and calls the trap directly. The backend returns the same code at the
same step:

| Step | Check | Result |
|---|---|---|
| a | no VM, or the VM is inactive | HV_NO_DEVICE |
| b | the 0x28-byte copyin faults | **HV_ERROR** (not HV_FAULT) |
| c | space id ≥ 64, or not allocated | HV_BAD_ARGUMENT |
| d | `uva + size` overflows; `gpa + size` > 2^48 or wraps; `uva + size` > 2^47. A value equal to the limit is allowed. The bounds are fixed, not taken from the CPU's address width | HV_BAD_ARGUMENT |
| e | `HV_MEMORY_UEXEC` (0x8) without MBE | HV_BAD_ARGUMENT |
| f | the bind fails (AppleHV: `mach_vm_remap`, fixed, no copy, no overwrite). This covers **size 0** (H) and a gpa that is already mapped (M) | HV_ERROR |
| g | the protect fails (AppleHV: `vm_protect`, the max-protection call first when `HV_MEMORY_MAXPROT` is set). The bind of step f is **not** undone | HV_ERROR |

- **No error code exists for alignment.** An unaligned gpa is rounded down to its page; an unaligned uva is rounded
  down and the size rounded up (H). Unaligned arguments succeed.
- Unknown flag bits are ignored.
- Our own refusals stay distinct from Apple's table: EXEC without READ is HV_UNSUPPORTED, because NPT can't express
  execute-only (§4.7, §8). That is a documented deviation; where it sits in the order above is decided at M2.
- Still open: the exact error for an already-mapped gpa (M above).

### 4.4 Callbacks

xnu calls every slot except `resume` without a NULL check once a target exists (`suspend` even without one), so all
are set except `memory_pressure`, which xnu never calls on x86 (O20, answered: [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682), item 1, H). Contexts are from A0b B3, AppleHV's bodies from
A0b B2:

| Slot | xnu calls it | AppleHV does | RyzentoshCPUHV does |
|---|---|---|---|
| dispatch | `machine_switch_context`/`machine_stack_handoff`, switching the thread in; current CPU, interrupts and preemption off | VMPTRLD its VMCS; load guest DR0–3 if the guest owns the DRs | nothing to load: an SVM run iteration leaves no guest state on the CPU (§4.10). Empty body |
| preempt | the same, on **every** switch-out (block, yield, preemption) | VMCLEAR (+ shadow VMCS), clear "launched"; restore host DRs | empty body, for the same reason |
| suspend | `acpi_sleep_kernel`, boot CPU, after every other CPU is off and the local APIC is down; no lock may be taken | clock update; each vCPU saves guest TSC = tsc + offset unless TSC-relative | the same clock update and per-vCPU guest-TSC save (so guest time continues across host sleep), lock-free, through the published registry slots only (§4.5) |
| thread_destroy | `machine_thread_destroy`, any thread, preemptible | VMCLEAR, remove the vCPU from its VM under the VM lock, release | detach and release the vCPU under the VM lock |
| task_destroy | `machine_task_terminate`, any thread, preemptible; also from `task_complete_halt` on **exec** | deregister and free the VM under the global lock | mark the VM dead, destroy spaces, unpin memory, drop the SVM reference; vCPU objects still referenced by thread targets stay allocated and fail every thread trap with HV_ERROR until their thread dies |
| volatile_state | `set_debug_state64` (`HV_DEBUG_STATE`) from the thread doing `thread_set_state`; the target thread may be another one and may be running; preemptible | set the DR-mode flags, no lock | set an atomic flag on the vCPU: from the next run on, MOV-DR exits are forced and DR0–3 are swapped around VMRUN |
| resume | `acpi_sleep_kernel`, boot CPU, **before the other CPUs restart** | `tsc_base = rdtsc; generation++` | the same, lock-free; re-base saved guest TSCs; nothing for SVM, which the run path ensures before every VMRUN (§4.6, revision 6) |
| memory_pressure | never: `_hv_callbacks`+0x38 is only stored (`hv_set_callbacks`) or zeroed (`hv_release_callbacks`), never loaded (O20, H) | NULL | NULL |

`suspend` and `resume` run with every other CPU off, but a thread can be preempted in the middle of an update or while
it holds a VM lock. So these two take no locks and read only the registries' atomically published slots and per-object
fields that are atomics (§4.5). O10 is answered: `suspend` runs with interrupts off (RE addendum).

### 4.5 Objects, ownership and locking

| Object | Owner / lifetime | Lock |
|---|---|---|
| `RyzentoshCPUHV` (IOService) | IOKit; lives until shutdown (§4.2) | `fLock` (IOLock): VM count, SVM enable refcount, per-CPU arrays |
| VM and vCPU registries | the service; fixed-slot arrays sized at `start()` | slots published and cleared with atomic stores (below) |
| `HvVm` (OSObject) | the task's target (`hv_set_task_target`); retained by each vCPU; freed when the task dies and the last vCPU is gone | `spacesLock` (IOLock): spaces, mappings, pins, PIO notifier group; never held across VMRUN |
| `HvSpace` | owned by its VM (64 per VM, id 0 = default) | the VM's `spacesLock` |
| `HvVcpu` (OSObject) | the creating thread's target (`hv_set_thread_target`); all thread traps run on that thread (A0 Q1) | none for its own state (single thread); cross-thread fields are atomics: pending-interrupt mask (task trap 13), `inGuestCpu`, the deadline, the last-flushed `tlbGen` |
| Shared RW/RO regions, commpage | `IOBufferMemoryDescriptor` (`kIOMemoryKernelUserShared`), mapped into the task as A0 Q4/Q5 record (RW for rw, read-only for ro and the commpage) | the VM's |

**Registries.** VMs live in a fixed-slot array owned by the service; each VM's vCPUs in a fixed-slot array of the size
AppleHV's per-VM limit allows (A0 Q1). An object is fully initialised before its slot is published with a release
store. Teardown clears the slot first and frees the object afterwards. The suspend/resume callbacks walk the slots with
acquire loads; because they run with every other CPU off, no free can run during them, and an object they can reach
is either fully built or not yet unpublished.

The task-level lifetime races RyzenHV lists are closed by design: map vs destroy from two threads by reference counts
plus the VM's lock (destroy marks the VM dead first; a map that finds it dead fails); a stale vCPU target after
`exec()` by xnu itself, which calls `task_destroy` from `task_complete_halt` on exec (A0b B3), plus the rule above that
a vCPU outlives its VM as an inert object until its thread dies.

### 4.6 SVM on the CPUs

- **A global refcount over VM lifetime** (revision 6). This is AppleHV's VMX model: `host_vmxon` in
  `hv_vmx_vm_t::init`, `host_vmxoff` in `deinit` (RE note Q3).
  - **The first `vm_create`** does three things:
    - It allocates, for every possible CPU (`ml_get_max_cpus()`), a 4 KiB host save area and a 4 KiB host VMCB for
      VMSAVE/VMLOAD of host state.
    - It runs `mp_rendezvous_no_intrs` to check each CPU (CPUID, VM_CR.SVMDIS).
    - It sets `EFER.SVME` and `VM_HSAVE_PA` (C001_0117) on each CPU.
  - **If any CPU fails the check,** `vm_create` undoes the CPUs it changed, frees what it allocated, logs one fault
    and returns HV_ERROR. An asymmetric machine isn't expected; this is a check, not a fallback.
  - **The last `vm_destroy`** clears `VM_HSAVE_PA` and `EFER.SVME` on every CPU and frees. With no VM, no CPU has
    SVME set, so other hypervisor drivers see the CPU as Apple's kernel left it (T14).
- **Ensured before every VMRUN** (revision 6).
  - The problem:
    - A CPU leaves S3, or an offline period, with EFER = 0.
    - xnu has no hook for a CPU coming online (RE note Q3).
    - VMRUN with SVME clear is #UD, which is a kernel panic.
  - So before every VMRUN, with interrupts disabled, the run path reads this CPU's `EFER.SVME` and `VM_HSAVE_PA`. It
    sets either one if it is wrong.
  - Decision D2 (Architect, [PR handoff](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676061178)): each is read first and written only when it differs. T15 measures
    the cost of the two reads per entry.
  - This replaces revision 5's generation counter, which the `resume` callback bumped. That counter covered sleep
    only.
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
  EXEC → !NX. NPT can't express execute-only, so a map or protect request with EXEC but without READ is refused with
  HV_UNSUPPORTED instead of being widened to readable; the synthesized EPT_VPID_CAP doesn't claim execute-only (bit 0)
  or mode-based execute (so flag bit 3 is refused as on a CPU without MBE). Execute-only guest mappings are a parity
  gap (§8).
- **Bind at map, pin on first fault** (revision 6; answers O17).
  - **`hv_vm_map` binds; it wires nothing.**
    - It binds the guest range to the task's pages at map time. The pages are shared, without copy-on-write, as
      AppleHV's `mach_vm_remap(copy = FALSE)` shares them (RE addendum, O17).
    - So a host `munmap` or `mmap(MAP_FIXED)` over the range after the map doesn't change what the guest sees (T7
      case).
    - The binding object is chosen at M2 from the KPI the RE lists. One option is a memory entry for the range;
      another is a remap into a map the backend owns. The candidates are `mach_vm_remap`, `vm_map_create` and
      `vm_map_wire_and_extract` (Private), and `vm_map_wire`/`unwire` and `pmap_find_phys` (Unsupported).
  - **The first nested page fault pins.** A fault on a GPA in a bound range pins that page, or its 2 MiB block when
    the whole block is bound with the same rights, and installs the NPT entry. Whether 2 MiB blocks are pinned at
    all is decided at M2 (decision D4, [PR handoff](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676061178)), under two hard constraints: the exit-48 contract stays
    exact for unbound GPAs and MMIO, and every wired page counts against the cap. What happens next depends on the run
    call, as on AppleHV (RE addendum O4/O17; revision 6 corrects earlier revisions):
    - under `run_until`, the guest resumes without a user exit;
    - under plain `run`, the page is pinned, but the exit still goes to user space as exit 48 with HV_SUCCESS.
  - **An unbound GPA** is exit 48 to user space (MMIO), with the GPA and qualification in the exit fields.
  - **Unmap, protect and VM destruction unpin.** Protect re-faults with the new rights. The downgrade protocol below
    makes sure the guest can never reach a page the host has reused.
  - **Write access follows the host range.**
    - A writable host range is pinned writable, even for a read-only guest mapping, so host and guest keep sharing
      one page.
    - A read-only host range is pinned read-only, and its guest mapping can't gain WRITE.
- **Parity deviation: pinned memory with a cap** (revision 6).
  - **Why.** AppleHV's guest memory is pageable. It stays coherent through the EPT pmap's PV list and INVEPT. xnu
    has no hook that would keep an NPT copy coherent: `pmap_flush_tlbs` has no indirect call, and `pmap_create*` is
    in no KPI set (RE addendum, O17). So A1 ships pinned memory as a documented deviation (§8).
  - **The cap.** Pinned pages are capped.
    - A run whose pin would exceed the cap returns **HV_ERROR**. That matches AppleHV's path for other fault results.
      Revision 5 said HV_NO_RESOURCES.
    - **The cap stands** (decision D5, [PR handoff](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676061178)). xnu never calls `hv_callbacks.memory_pressure` on x86
      (O20, answered: [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682), item 1, H), so no kernel hook will ask an NPT backend to give memory back.
    - **D5 is open until M2** (ruling 7 on M1a, [rulings](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676485738); §11, O19). Charging pins to the task's
      user-wire accounting fails this section's own argument: the task's `munlock` could then drop pages the NPT
      still maps ("Why not charge the task" below). M2 decides between two options: check each pin against xnu's
      global wire limit without charging the task, or a documented fixed cap. Either way the cap stands, because
      `memory_pressure` is never called. Until M2 decides, the O15 check below is the bound.
  - **What could lift it later.** Eviction driven by `mach_vm_pressure_level_monitor` or `mach_vm_pressure_monitor`
    (kpi.mach, H): a backend thread could use them to evict its own pins (L). That is a follow-up, not A1 (D5); A3
    owns pageable guest memory (§8).
- **Bound: xnu's own wire limit (the Orchestrator's ruling on O15, 2026-12-08).** There is no budget of our own.
  - **The check.** Before each pin, the backend runs the global check xnu makes for user wiring
    (`vm_map_preflight_global_wire_space`, `osfmk/vm/vm_map.c`, xnu-12377.121.6). The system's wired page count
    `vm_page_wire_count` (kpi.private) plus the pages to wire must not exceed `vm.global_user_wire_limit`.
  - **The limit's value** is xnu's own, read through `sysctlbyname` (kpi.libkern; O11, closed). It is read at each
    `hv_vm_create`
    and again before a pin is refused, so a limit raised by root applies at once and a lowered one from the next VM.
    On the bench it is 40 716 289 966 bytes: 48 GiB minus the 10.8 GB that xnu keeps back
    (`vm.global_no_user_wire_amount`).
  - **A refused pin** isn't satisfied. The run returns HV_ERROR (revision 6; was HV_NO_RESOURCES) and a fault is
    logged, at most once per VM.
  - **The check and the pin aren't atomic.** vCPUs pinning at the same moment can each pass, so the limit can be
    overshot by at most the number of concurrent pins times the block size (2 MiB). xnu's own check has the same race
    between its preflight and the wiring.
  - **Why a check is needed.** xnu applies its limits only to user wiring. Kernel wiring, which `prepare()` is, "never
    fails" (`vm_map_wire_count_add`). Without the check, an entitled process could wire the machine's memory away
    through `hv_vm_map`, and `com.apple.security.hypervisor` can be ad-hoc self-signed.
  - **Why not charge the task.** `vm_map_wire_external(…, user_wire = TRUE)` (kpi.unsupported) would put the pages
    on the task's mlock account. But the client can `munlock(2)` the range, which refunds the charge while our
    descriptor still holds the pages, and it can repeat that.
  - **What xnu checks that we don't.**
    - The per-task limit (`vm.user_wire_limit`, RLIMIT_MEMLOCK), because our pins aren't the task's user wiring.
      On the bench both are at least as large as the global limit.
    - The free low-memory pool (`vm_lopage_free_count`), which xnu adds to the wired count and which isn't exported.
      Leaving it out lets a pin through by at most that pool's size, 128 MiB by xnu's default sizing for this
      machine (`i386_vm_init.c`).
  - Touched guest pages stay wired until unmap, protect or VM destruction, where a real Mac can page them out (§8,
    A3).
- **Address spaces** (`vm_addrspace_create/destroy`, `vcpu_set_addrspace`): up to 64 roots per VM with AppleHV's id
  rules (A0 Q1). `vcpu_set_addrspace` switches the vCPU's nCR3 and gives it a fresh ASID: AMD tags TLB entries by
  ASID, not by nCR3, so entries from the old space would otherwise survive.
- **TLB and ASIDs.** A vCPU takes its ASID from the pool of the physical CPU it runs on, with that CPU's generation
  (AMD APM vol. 2 §15.16; the scheme bhyve and KVM use). It gets a **fresh ASID whenever it runs on a different
  physical CPU than last time**, when that CPU's pool wraps (a wrap flushes the CPU's whole TLB once), and on
  `vcpu_set_addrspace`. Without this, a vCPU that flushed on CPU Y and comes back to CPU X with a retained ASID would
  find its pre-unmap entries there. VMCB clean bits are cleared on every such change.
- **Downgrade protocol.** It covers unmap, protect to fewer rights, space destroy, and a map over a GPA that is already
  mapped (which downgrades the old pages first).
  1. Unmapper, under `spacesLock`: clear the NPT entries (single aligned stores) → increment the VM's `tlbGen` with a
     LOCK'd read-modify-write (a full barrier) → for each vCPU, record its `exitEpoch`, **then** read its
     `inGuestCpu` → `mp_cpus_kick` each CPU found in guest mode → for each of those vCPUs, wait while its `inGuestCpu`
     is still set **and** its `exitEpoch` still equals the recorded value. The wait is an `assert_wait`/`thread_block`
     event the vCPU thread signals after its exit, not a spin. The condition is checked again after `assert_wait` and
     before `thread_block`, so a signal in between isn't lost → only then drop the pins (`complete()`).
  2. vCPU, with interrupts disabled, before each VMRUN: store this CPU's number into `inGuestCpu` with XCHG (a full
     barrier) → then read `tlbGen` → if it differs from the generation this vCPU last flushed for, set `TLB_CONTROL` =
     flush this guest's ASID and record the new generation → VMRUN. After #VMEXIT: clear `inGuestCpu`, **then**
     increment `exitEpoch`, then signal any waiter.

  The order is the point. A vCPU that publishes `inGuestCpu` after the unmapper's scan necessarily reads the new
  `tlbGen` and flushes; a vCPU the scan sees is kicked and waited for. So no guest can use a translation to a page
  after its pin is dropped. Any entry after an observed increment follows the `tlbGen` bump and flushes.

  The wait ends at the first of "out of the guest" or "exited since the scan", so it is bounded by one kicked exit per
  vCPU. A vCPU that re-enters at once can't starve the unmapper while it holds `spacesLock`. Nor can a vCPU that exits
  and then blocks on `spacesLock` (a nested page fault), or one the client never runs again, hang it. Both orders are
  needed (review 2 confirmation, C1). If the unmapper read `inGuestCpu` before recording the epoch, or the vCPU
  incremented before clearing, an exit between the unmapper's two reads would leave it waiting for a second increment.
  That increment never comes while the vCPU waits for `spacesLock`.

### 4.8 VMX on SVM

The x86 framework speaks VMX: VMCS fields by encoding/slot, VMX capability words, VMX exit reasons and
qualifications. The backend emulates a VMCS on a VMCB (RyzenHV's approach, kept by amdhv; §6).

- **Capabilities.** The 0x100-byte `vcpu_if_config` (A0 Q5) is synthesized, never copied from a VMX MSR (there are
  none): VMX_BASIC, pin/proc/proc2/exit/entry allowed-0/allowed-1 and their TRUE forms, MISC, CR0/CR4 fixed bits,
  VMCS_ENUM, EPT_VPID_CAP, preemption-timer frequency, msr_info (offsets with A0b B9's correction: +0x40 entry,
  +0x48 exit). **Rule: the advertised words are AppleHV's restricted capabilities (A0b B9: forced-1 and configurable
  bits per word) intersected with what the SVM translation implements and a host test covers.** A bit AppleHV forces
  to 1 is forced here too (pin: external-interrupt and NMI exiting, virtual NMIs; proc: TSC offsetting, RDPMC exiting,
  unconditional I/O exiting, MSR bitmaps, secondary controls; proc2: EPT, VPID, unrestricted guest; exit: save debug,
  host 64-bit, load EFER; entry: load debug, load EFER). A configurable bit we don't implement becomes allowed-0, so a
  client degrades exactly as on an Intel CPU without that feature, and never sees more than a real Mac would show it;
  where a real Tahoe Mac would have the feature, that is a parity gap and §8 lists it.
  Controls the targets use (A0 Q7, QEMU `hvf.c`) must be in the set: HLT and MWAIT exiting, TSC offsetting, TPR
  shadow and "virtualize APIC accesses" (both below), RDTSCP, CR3/CR8 load/store exiting, RDTSC, PAUSE, WBINVD
  exiting, descriptor-table exiting, interrupt-window exiting (SVM VINTR), NMI-window exiting (below), unconditional
  I/O exiting, and the VMX preemption timer (pin bit 6, exit bit 22 "save preemption timer"; below). SVM has no
  intercept for RDRAND, RDSEED or XSAVES: RDRAND/RDSEED exiting are allowed-0, and "enable XSAVES" can't be enforced
  off (a guest that runs XSAVES against its CPUID gets it instead of #UD; documented). Virtualization.framework
  toggles RDRAND/RDSEED exiting (A0 Q7), and the RE shows it masks them through the capability word, indirectly
  (O9, answered).
- **Not advertised in A1**: VMCS shadowing (thread trap 8 → HV_UNSUPPORTED; a parity gap for A2, §8), TSC scaling,
  PML, EPT A/D (until a test needs them), MBE.
- **Preemption timer and `run_until` deadlines.** AppleHV implements a finite `vcpu_run_until` deadline with the VMX
  preemption timer, and returns HV_UNSUPPORTED only on a CPU without that capability (A0 Q1, thread trap 1). Every
  Tahoe Mac has it, so a client may rely on deadlines. SVM has no such timer, so A1 emulates it with a per-vCPU
  `thread_call`:
  - **Arming.** The call is armed at the deadline, or at the client's preemption-timer value converted with the
    advertised timer frequency.
  - **Firing.** It sets the vCPU's `deadlineHit` flag with a sequentially consistent store, then reads `inGuestCpu`
    and runs `mp_cpus_kick` on that CPU. The kick forces an INTR #VMEXIT.
  - **Checking.** The run loop reads `deadlineHit` only after it has published `inGuestCpu` (§4.10 step 2), and again
    after each exit. This is the §4.7 handshake: either the loop sees the flag and doesn't enter, or the thread call
    sees the vCPU in guest mode and kicks it. A deadline can't slip through between the two. A set flag only prompts
    a time check: the loop clears it and compares `mach_absolute_time()` with this run's deadline, and reports exit 52
    only if that deadline has passed. So a stale callout from an earlier `run_until` can't end a later run early
    (review 2 confirmation, nit a).
  - **Reporting.** VMX exit 52 (VMX-preemption timer expired), with "save preemption timer" semantics for the
    remaining count. `HV_DEADLINE_FOREVER` arms nothing.
  - **Lifetime.** The call is allocated with the vCPU (`thread_call_allocate_with_options`, kpi.mach). At vCPU
    destroy it is cancelled with `thread_call_cancel_wait` (kpi.private), which waits out a callout already running,
    and only then freed (`thread_call_free`) along with the vCPU. That call needs interrupts on; it panics with them off
    (`thread_call.c:1413-1425`), so it is never made from the run loop's interrupts-off window.
  - **Precision** is the thread call's latency (tens of µs), not the VMX timer's cycle granularity; T2 measures it.
- **NMI window (exit 8).** vNMI tracks the guest's NMI blocking (`V_NMI_BLOCKING` in `int_ctl`), but it has no
  NMI-window exit. So with NMI-window exiting on, the backend produces exit 8 itself, in VMX's order:
  1. An event in the entry-interruption field is injected first, as VMX delivers it before any window exit. The
     backend also pends a self-IPI before that VMRUN (interrupts are off, so it is held until the guest is entered). The
     event is delivered, the IPI then forces an INTR #VMEXIT before the guest's next instruction, and the window is
     evaluated at that exit. That is VMX's order, without waiting for an unrelated exit that can be milliseconds away
     (review 2 confirmation, nit b). The self-IPI call is chosen at implementation, from the KPIs §4.1 links.
  2. If NMI blocking is clear and the interruptibility state has no MOV-SS blocking, exit 8 is reported without
     entering the guest. With MOV-SS blocking the window opens one instruction later, so that instruction is
     single-stepped first (as in 3).
  3. If NMI blocking is set, IRET is intercepted. The backend always single-steps the IRET:
     - it sets TF and RF in the guest RFLAGS, remembering whether the guest's own TF was set, and intercepts every
       exception vector while the step is armed;
     - when the IRET retires, the RFLAGS it popped are the guest's own, and the forced #DB intercept (§4.9) catches
       the single-step trap;
     - the backend leaves RFLAGS alone. It clears DR6.BS only if the guest's own TF was clear before arming; otherwise
       the trap is the guest's own and is delivered as usual. Then it disarms and reports exit 8.

     It never relies on the guest's IF.
  4. If the IRET faults instead (#GP, #NP, #SS, #PF), the all-vectors intercept catches the fault before delivery.
     The backend strips its own TF/RF from the saved RFLAGS, restoring the guest's values. It then re-injects the
     fault, or reports it as VMX exit 0 if the client's exception bitmap asks for that vector. The IRET intercept stays
     armed, since NMI blocking is still set. No TF of the backend's ever reaches a guest frame (review 2 confirmation,
     C3: it removes the leak revision 3 documented, the same wart as KVM's NMI single-step).
- **TPR shadow vs `V_TPR`.** CR8 reads and writes behave identically: VMX's TPR shadow and SVM's `V_TPR` with
  `V_INTR_MASKING` both virtualize them without an exit. The backend copies the value between the client's TPR
  register (rw region) and `V_TPR` (bits 7:4) around VMRUN.
  - VMX exit 43 (TPR below threshold) has no SVM counterpart. When the client's TPR threshold is non-zero, the backend
    intercepts CR8 writes and reports exit 43 when the new TPR[7:4] drops below the threshold. With threshold 0
    (QEMU's setting, A0 Q7) nothing is intercepted.
  - With `set_apic_address` (thread trap 9) and "virtualize APIC accesses", VMX virtualizes 32-bit accesses to the APIC
    page's TPR (offset 0x80) without an exit. Here the APIC-access GPA stays unmapped in the NPT. On its NPF the
    backend decodes the access from the DecodeAssists instruction bytes. An aligned 32-bit read or write at offset 0x80
    returns or updates `V_TPR`, runs the threshold check and resumes the guest. Any other access is reported as VMX
    exit 44 (APIC access) with the VMX qualification (page offset and access type).
  - A0's RyzenHV comparison lists its V_TPR emulation, with `set_apic_address` answering success, among the
    workarounds (A0 item 9). These rules define the emulation instead.
- **State.** Guest segment registers convert between VMX access-rights format and SVM's 12-bit attributes;
  interruptibility maps to `INT_SHADOW`; the activity state is kept in software; event injection maps the VMX entry
  interruption field to `EVENTINJ`; IDT-vectoring info comes from `EXITINTINFO`.
- **Exits.** SVM exit codes translate to VMX basic exit reasons with VMX-format qualification, instruction length
  (`nRIP - RIP`, NRIPS), guest linear/physical address and instruction info: CPUID, HLT, MWAIT, I/O (from IOIO
  EXITINFO1), RDMSR/WRMSR, CR access (DecodeAssists gives the GPR), XSETBV, task switch, interrupt/NMI window, external
  interrupt, EPT violation (from NPF EXITINFO1 bits) vs EPT misconfiguration, APIC access, preemption timer, triple
  fault (SVM shutdown), VM-entry failure (VMEXIT_INVALID → exit reason 33 with bit 31).
- Which exits the kernel absorbs follows AppleHV's `hv_vmx_vcpu_t::handle_exit` (0x594e; pinned by the A1 RE, O4):
  MOV-DR, I/O that hits a PIO notifier, an EPT violation on a mapped GPA under `run_until` only (under plain `run`
  the page is loaded and exit 48 still goes to user space; revision 6), RDPMC with `ACCEL_RDPMC`, a
  preemption-timer exit before the deadline, and external interrupts only when its boolean argument is set
  (`handle_irq` 0x100d2; otherwise external-interrupt exits go to user space). The SDK's `hv_vcpu_run` comment ("Use
  hv_vcpu_run_until(..., HV_DEADLINE_FOREVER) for an alternative that does not block on transparently handled
  VMEXITs", A0c Q4) fits the boolean being "called from run_until". Everything else, and any loop iteration with
  `hv_ast_pending()`, returns to user space. O4 is answered (RE addendum).
  - The boolean is `run`'s `until` flag: `hv_vcpu_run` is `run(-1, false)` and `run_until` is
    `run(deadline, true)`.
  - A kick (`hv_vcpus_exit`) reaches user space as exit 1 with HV_SUCCESS.
  - O9 is answered too (§11), so neither O4 nor O9 gates T5/T6 any more.
  - **`handle_irq` (0x100d2) has no check of host vectors** (O22, answered: [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682), item 4, H). It runs
    only under `run_until`, and resumes the guest unless an AST is pending, the kick bit is set, or the guest's
    performance counters overflowed. That last check (0x5918) reads IA32_PERF_GLOBAL_STATUS, index 0x25 in the
    store list. A guest PMI exits to user space; on an APIC VM it is injected instead. This corrects the addendum's
    O4: its "per-vector check (vcpu+0x40/+0x70)" is this counter-overflow check.
  - **How a host interrupt reaches the host on AppleHV.** `run` disables interrupts, enters the guest and restores
    IF **before** `handle_exit`. External-interrupt and NMI exiting are forced on, with ack-on-exit 0, so the host
    takes the interrupt through its own IDT. After the exit, `enter_guest` (0x5536) re-raises a host NMI (`int $2`)
    and a host #MC (`int $0x12`).
  - **The SVM obligations that follow** (§4.9, §4.10):
    - INTR and NMI are always intercepted;
    - STGI and the restore of the host IF come right after #VMEXIT, before any exit handling. A pending NMI is
      delivered at STGI (AMD APM, M);
    - an MC intercept re-raises #MC in host context;
    - on an external-interrupt exit under `run_until`, the backend resumes the guest unless an AST is pending or the
      kick bit is set, or, only if a guest PMU is exposed, the guest's counters overflowed. Then it exits to user
      space as AppleHV does. The RE ties this decision to `handle_irq` only; what an NMI exit does is not recorded.

### 4.9 Kernel-enforced isolation

Whatever the client writes, the backend enforces these invariants. They are checked in review and by T8/T11.
- **Single fetch.** The RW region is user-writable shared memory, including the 64 XSAVE areas (A0 Q5), and a second
  client thread can change it at any time. Every field the kernel uses (VMCB fields, the XRSTOR image, XCR0, MSR
  values) is copied once into kernel memory, validated on the copy and used only from the copy. Nothing is re-read from
  the shared region after validation. The RO region is never trusted on read-back either: it is mapped read-only, and
  the kernel keeps its own copy of what it wrote.
- **Default-deny control area.** The VMCB control area is rebuilt on every run from an allow-list, never copied from
  client state. Always intercepted:
  - the SVM instructions: VMRUN, VMLOAD, VMSAVE, STGI, CLGI, SKINIT, INVLPGA, VMMCALL (reported as VMCALL), and RDPRU;
  - **INVD**: VMX exits on it unconditionally, and run natively it would drop dirty cache lines, the host's included;
  - the other instructions VMX exits on unconditionally: **CPUID** (exit 10) and XSETBV;
  - **task switch** (exit 9);
  - physical INTR, NMI, SMI, INIT;
  - SHUTDOWN (a guest triple fault must never reset the host CPU; reported as VMX exit 2);
  - #MC, #DB and #AC (below);
  - MSR accesses to EFER, VM_CR, VM_HSAVE_PA, SVM key, TSC ratio, and every MSR not on the pass-through allow-list.

  Client-controlled exits (HLT, MWAIT, CR access, …) are added on top from the translated VMCS controls; they can add
  intercepts, never remove these. VMX's own instructions (VMXON, VMREAD, …) raise #UD natively on AMD. On Intel they
  exit unconditionally and the clients answer with #UD (QEMU's `hvf.c`), so the guest sees the same and they aren't
  intercepted. GETSEC has no AMD counterpart.
- **I/O.** The I/O permission map intercepts **every port** (VMX "unconditional I/O exiting" semantics), so a guest
  can never touch host ports such as 0xCF8/0xCFC or 0xCF9.
- The kernel's own nCR3, ASID, MSR/IO permission maps and `V_INTR_MASKING` = 1.
- **#DB and #AC** are always intercepted, whatever the client's exception bitmap says, and re-injected into the guest
  when the client didn't ask for them (reported when it did). Otherwise a guest can hold a core in an endless
  exception-delivery loop (the CVE-2015-5307 / CVE-2015-8104 class).
- **#MC.** An intercepted machine check is re-raised in host context with `INT 18` right after #VMEXIT, as soon as host
  state is back (after `VMLOAD` host and STGI), so xnu's machine-check handler sees it (KVM does the same; a fact, no
  code taken).
- **XCR0.** A guest XCR0 is valid only if bit 0 (x87) is set; AVX (bit 2) implies SSE (bit 1); the AVX-512 bits 5–7
  are all set or all clear, and set only with AVX; the MPX bits 3–4 are clear (no MPX on AMD); no bit lies outside the
  host's CPUID 0xD sub-leaf 0 mask (0x2e7 on the bench: x87, SSE, AVX, the three AVX-512 components and PKRU); and no
  reserved bit is set. XSETBV is always intercepted and emulated with the same rules (#GP into the guest otherwise).
  The kernel loads XCR0 only from the validated copy.
- **PKRU.** The host never saves or restores PKRU: the bench's host XCR0 is 0x7 (x87, SSE, AVX; `xgetbv` from user
  space, 2026-12-07), and SVM doesn't switch PKRU either. So on a CPU with PKU the backend keeps a **kernel-held PKRU
  per vCPU**, 0 at vCPU reset:
  - every guest entry loads that value, and every exit saves the guest's PKRU back into it, then sets PKRU to 0 before
    host XCR0 is restored. This happens **whatever the guest's XCR0 says**: a guest with CR4.PKE = 1 and XCR0 bit 9
    clear can still execute WRPKRU, and its keys must survive every exit (review 2 confirmation, C2);
  - the value is mirrored into the vCPU's XSAVE image, and taken from a client write of that image, only when the
    guest's XCR0 has bit 9, where an XSAVE with that XCR0 would put it.

  Both go through XSAVE/XRSTOR of component 9 under a temporary XCR0 that includes bit 9. XSAVE and XRSTOR manage PKRU
  whatever CR4.PKE says. So no vCPU can see a PKRU another context wrote, and no guest loses its own. Which XCR0
  values AppleHV accepts is O14, answered in §4.10.
- **XRSTOR image.** Before XRSTOR from the validated copy: XSTATE_BV ⊆ guest XCR0; the header's reserved bytes are
  zero; XCOMP_BV fits the form used (standard form: 0; compacted: bit 63 set and XSTATE_BV ⊆ XCOMP_BV ⊆ XCR0 | bit
  63); MXCSR has no bit outside MXCSR_MASK. A #GP from XRSTOR in ring 0 is a kernel panic. amdhv's
  `policy/FpuState.hpp` has the XCR0 rules (`validXcr0()`, line 45) and checks the area in place (`validArea()`, line
  78), as RyzenHV's did (lines 44–56 and 73). The backend keeps the rules and moves the check onto the copy.
- **GIF.** CLGI comes before `VMLOAD` of guest state, and STGI only after `VMLOAD` of host state, so no NMI or SMI can
  run xnu's handler on a guest-controlled GS base or other guest-loaded state. amdhv's `svm/SvmRun.S` (lines 59 and 127)
  does this, as RyzenHV's did (lines 60 and 123); the invariant binds any edit of that file.
- `EFER.SVME` = 1 in the guest save area (architectural requirement), hidden from the guest's view of EFER.

No kernel pointer or physical address is ever copied out. The RO region and commpage are mapped read-only into the
task.

### 4.10 Run loop, FPU, MSRs, TSC

- One run iteration, with interrupts disabled from before the FPU swap until after it:
  1. ensure SVM on this CPU (§4.6);
  2. ASID/TLB decisions and the `inGuestCpu`/`tlbGen` handshake (§4.7). Only then read `deadlineHit` (§4.8). A set
     flag only prompts the time check; if this run's deadline has passed, clear `inGuestCpu` and report exit 52
     without entering;
  3. save the live host XCR0 (XGETBV). xnu promotes threads to AVX-512 on first use, so on this AVX-512 CPU XCR0 is
     per thread. Then XSAVE host state. XSETBV the validated guest XCR0, with bit 9 added while the image and the
     kernel-held PKRU are restored (§4.9), and XRSTOR. Finally XSETBV the **exact** guest XCR0 before VMRUN: XGETBV
     isn't intercepted, so the guest must read its own value;
  4. save host DR6/DR7; swap TSC_AUX;
  5. CLGI, VMSAVE host, VMLOAD guest, `sti; vmrun; cli` (physical interrupts exit the guest through `V_INTR_MASKING`),
     VMSAVE guest, VMLOAD host, STGI;
  6. re-raise #MC if that was the exit (§4.9);
  7. restore host DR7 and DR6. #VMEXIT sets DR7 to 0x400 and leaves the guest's DR6, so an lldb hardware watchpoint on
     the vCPU thread would otherwise die after the first VMRUN. Restore the host's DR0–3 too if the guest's were
     loaded;
  8. refill the return-stack buffer; save guest FPU state, and the guest's PKRU into the kernel-held value (under the
     temporary XCR0), then set PKRU to 0 (§4.9); restore host FPU state, host XCR0 and TSC_AUX; interrupts on.

  After the iteration the CPU holds no guest state, which is why `dispatch`/`preempt` have nothing to save. No exit
  is handled before step 8 has turned interrupts back on, so a physical interrupt or NMI that ended the run reaches
  the host's IDT first, as on AppleHV (§4.8, O22).
- Debug registers: guest DR6/DR7 live in the VMCB. When the client lets the guest own the DRs (MOV-DR exiting off)
  and the thread has no host debug state, guest DR0–3 are loaded before VMRUN and saved after, inside the
  interrupts-off window; when the thread has host debug state (`volatile_state`, `hv_get_volatile_state`), MOV-DR
  exits are forced and the guest's DRs stay virtual. AppleHV swaps lazily at dispatch/preempt (A0b B2); a per-run swap
  gives the same guest-visible result without per-CPU state.
- MSRs: STAR/LSTAR/CSTAR/SFMASK/KernelGSBase/SYSENTER_* travel with VMSAVE/VMLOAD; FS/GS base and PAT in the VMCB;
  DEBUGCTL in the VMCB with LBR virtualization enabled (`LBR_VIRTUALIZATION_ENABLE`, gated on LbrVirt, §4.2), so a
  guest write never reaches the host's DEBUGCTL; SPEC_CTRL through `V_SPEC_CTRL` (Zen 4 has it); TSC writes adjust the TSC offset. `enable_managed_msr`/
  `set_msr_access` accept only MSRs AppleHV accepts (`msr_rlut`, A0 Q5; addressed by MSR index, §4.3) that exist on this CPU; Intel-only MSRs (Intel
  PMU, LBR, 0x10b, 0x49 where absent) return HV_UNSUPPORTED instead of a guest #GP later.
- TSC: VMX TSC offset ↔ VMCB `TSC_OFFSET`; `vm_sync_tsc` (task trap 7) and the TSC-relative vCPU option as AppleHV.
  Sleep time is hidden from the guest: its TSC continues from the value it had at `suspend` (O10, answered: AppleHV's
  vm+0x2a0 host snapshot and vcpu+0x188 guest base, rewritten into TSC_OFFSET after resume).
- Guest XCR0 (O14, answered; AppleHV's `static_init` and `prepare_misc`):
  - **The mask** is CPUID.(0xD,0).EAX & 0xE7: x87, SSE, AVX and AVX-512 state, never MPX, PKRU or AMX.
  - **A valid value:**
    - has bit 0 set;
    - has bit 1 set if bit 2 is set;
    - has all of 0xE4 set if any of bits 5–7 is set;
    - is a subset of the mask.
  - **An invalid value** is ignored and the previous one kept, with no error (M).
  - The guest XCR0 starts at 1.
  - It is switched in on every entry and back on every exit.
  - The §4.9 validity rules apply on top.

**Native MSRs the hardware doesn't switch (M2b; Architect, security review of `hvMsrPassthrough`).** A guest may make
indices 1–6 and 0x91–0x99 native, and 1–0x8F once managed (RE 2 item 1). VMRUN/#VMEXIT switch only the VMCB save
area and VMLOAD/VMSAVE only the segment/SYSCALL/SYSENTER set, so every native MSR has one of these outcomes
(`hvMsrNativeSwitch`, `hvMsrManualSwapList`, host-tested in `test_hvmsr.cpp`):

| MSR (index) | Outcome |
|---|---|
| STAR, LSTAR, CSTAR, SFMASK (1–4), KERNEL_GS_BASE (5), SYSENTER_CS/ESP/EIP (0x91–0x93), FS/GS base (0x94–0x95) | VMLOAD/VMSAVE switch them: native as asked |
| TSC_AUX 0xC0000103 (6) | **manual swap**: native-capable as on Apple; the run loop saves the host value, loads the guest's before VMRUN and restores the host's right after #VMEXIT, interrupts still off, before any host code that could run RDTSCP. Also swapped whenever RDTSCP isn't intercepted, since RDTSCP reads it regardless of the MSRPM |
| SPEC_CTRL 0x48 (7, managed) | VMCB SPEC_CTRL field when the CPU has V_SPEC_CTRL (Fn8000_000A EDX[20]), else a manual swap |
| Intel PMU/LBR/uncore 8–0x8F (but 7) | not in AMD's `msr_all_ids` (traps 3/4/10 answer HV_UNSUPPORTED); never native even if offered |
| TSC 0x10 (0x90) | reads native through TSC_OFFSET; writes always intercepted, exit to user space (RE 2 item 4) |
| DEBUGCTL 0x1D9 (0x96) | WRITE never native (trap 10 refuses it); a native read needs the guest's value: manual swap |
| ARCH_CAPABILITIES 0x10A (0x97) | offered only when CPUID.7.0:EDX[29]; read-only: a native read gives the hardware value, a write #GPs |
| PRED_CMD 0x49 (0x98), FLUSH_CMD 0x10B (0x99) | write-only commands without state: native-safe; offered only when the CPU has them |
| EFER and every MSR outside the table | always intercepted |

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

AppleHV's per-VM mitigation word (A0b B7; boot-arg `hv_migs`, default 0x3f with 0x08 cleared; the bench baseline
disagrees, open item O26) is exposed to clients
only as the opaque `HV_VM_MITIGATION_A..E_ENABLE` flags (A0c Q4: bits 1–4 and 6, i.e. internal 0x01, 0x02, 0x04, 0x08,
0x20). The backend keeps Apple's bit layout and gives each bit the AMD mechanism with the same purpose; the supported
mask is computed from CPUID at start, as AppleHV computes it from Intel's bits:

| Bit | AppleHV (Intel) | RyzentoshCPUHV (AMD) | Default |
|---|---|---|---|
| 0x01 (A) | L1D flush on every VM entry | clear CPU buffers (VERW) before every VMRUN, only if VERW clears them on this CPU (TSA, AMD-SB-7029). That is the case if VERW_CLEAR (Fn8000_0021 EAX[5]) is set. Zen 3 and Zen 4 never enumerate it, so there the microcode patch level (MSR 0x8B bits 31:0, read by the backend) must be at least the per-stepping minimum Linux uses (`amd_tsa_microcode[]`, `arch/x86/kernel/cpu/amd.c`); for the bench's family 19h model 61h stepping 2 that is 0x0A60120A, to be pinned against the Linux source at implementation. A stepping missing from the table means unsupported. The level is checked on every CPU in the §4.6 rendezvous, not only on the boot CPU, and A is offered only if all pass. The VERW is the memory-operand form (a selector in memory), which is the form that clears the buffers. `machdep.cpu.microcode_version` can't stand in: AMD_Vanilla replaces xnu's read of MSR 0x8B with the constant 186 | on if supported |
| 0x02 (B) | IBPB on every VM exit | IBPB (`PRED_CMD`) after every #VMEXIT; with IBPB_BRTYPE microcode this is also the guest→host SRSO mitigation. The bench reports neither IBPB_BRTYPE nor SBPB (§4.2), so there it isn't (§8) | on |
| 0x04 (C) | STIBP while in the guest | STIBP ORed into the guest's effective `SPEC_CTRL` (`V_SPEC_CTRL`), hidden from guest reads | on |
| 0x08 (D) | IBRS while in the guest | IBRS the same way | off |
| 0x10 | enhanced IBRS present (informational) | AutoIBRS present (Fn8000_0021 EAX[8]; set on the bench) | info |
| 0x20 (E) | no SMT sibling for the vCPU thread (`thread_set_no_smt`) | the same kernel call | on |

Always on, not a bit: return-stack-buffer refill after every exit. Turning a default mitigation off follows AppleHV's
entitlement rules (§4.12). SRSO between host user space and the host kernel is a host-wide question xnu doesn't
address on AMD; the ADR records it as a residual risk (§8) rather than inventing a partial fix.

## 5. A2: the in-kernel APIC (after A1 passes)

`HV_VM_ACCEL_APIC` VMs: task trap 10 (`vm_request`: MSI, LAPIC IRQ, IOAPIC assert/deassert/pulse/MMIO/state, ATPIC
ports/state, APIC bus frequency), task trap 11 (MSI), thread trap 13 (`vcpu_request`: LAPIC MMIO, APIC state,
load/store cache, APIC control, LVT trigger), with Apple's state formats (APIC 0xf8 B, IOAPIC 0x118 B, ATPIC 0x14 B,
A0 Q1) and AppleHV's rule that APIC VMs use `run_until`. MSI delivery (task trap 11, and trap 10 op 0x69) is A2's,
ownback/Ryzentosh#93 (revision 6). Every A1 VM has no APIC, so those traps answer HV_NO_DEVICE in A1 (§4.3). Source: bhyve `vlapic.c`/`vioapic.c`/`vatpic.c`
(BSD-2-Clause, copyable with notices after a license-auditor pass); AppleHV's class names (`hv_vlapic_t` etc.) suggest
the same lineage, but nothing of Apple's is translated. The virtual-APIC/TPR plumbing from A1 is reused. A2 also owns
the VMCS-shadowing gap (thread trap 8, §4.3): it decides how to close it, and the matrix row says unsupported until
then. A2 has its own candidate boot and tests (VirtualBox NEM with spaces and APIC if a client uses it; a
framework-level test of every `hv_vm_lapic_*`/`ioapic_*`/`atpic_*` call).

**No named client needs A2** (the control plane's #17 audit, C12/C13, 2026-12-07).
- QEMU master creates `HV_VM_DEFAULT` VMs, runs `hv_vcpu_run_until(HV_DEADLINE_FOREVER)` and emulates the APIC in user
  space (`target/i386/hvf/hvf.c:83-104, 244, 1031`). Of the APIC features it asks only for TPR shadow and "virtualize
  APIC accesses", which A1 offers (§4.8). UTM's QEMU backend is that QEMU.
- VZ uses neither feature (A0 Q7, §4.3).

So A2 gates no A1 exit and comes last in track A. It is still owed: a real Mac's AppleHV serves both features to any
program, so the parity rule requires them whether or not a third-party client asks. A named client raises A2's
priority; the lack of one doesn't remove it. VirtualBox NEM is the one to check (§7). amdhv offers its in-kernel APIC
only behind a boot-arg, so its author's VirtualBox report doesn't settle it. The matrix rows and issues (§8) stay open
until A2's framework-level tests pass. **A2 lands in phase 2, last in track A** (the Orchestrator's ruling on O18,
2026-12-08). A1 may ship first, with those matrix rows marked partial until A2 passes.

## 6. Reuse and provenance

amdhv (MIT, © 2026 Illia Haidai, @627b9f1; ported from RyzenHV @99627c6, same notice; §3.3). The licence audit is
done (§3.3). Each file is copied only with SPDX headers and its PROVENANCE row, and reviewed against
apple-driver-quality.md as it comes in. Paths are under amdhv's `kext/Source/`.

**The A1 PR's audit (revision 6, [license-auditor pass](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045414), before the first copy): copy allowed, with conditions, no
blockers.** It read the local clone with git only.
- `LICENSE` is MIT, `Copyright (c) 2026 Illia Haidai` (`LICENSE:3`), byte-identical at 627b9f1 and 923cb26. 923cb26
  is the next commit; in A1's files it changes only `core/VmRun.cpp` and three tests. `svm/`, `vmcs/` and
  `tools/hvf-smoke` are unchanged.
- No file has an SPDX or copyright header, and nothing lifted from GPL code was found. The KVM and QEMU mentions
  (`svm/SvmRun.S:62`, `core/VmRun.cpp:492`, `core/Vm.cpp:192`, `tools/hvf-smoke/main.c`, two tests) are behaviour
  notes on original code. No bhyve, xhyve, FreeBSD or APSL hits. No vendored material, no submodules, no Apple or
  xnu headers, no binaries, and no AI-use terms at either commit.
- **Conditions on every copy:**
  - each derived file starts with
    `// SPDX-License-Identifier: MIT` and
    `// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors`;
  - one PROVENANCE row per file, in the house style: our path | `nofendian17/amdhv @ 627b9f1` (or `@ 923cb26`, when
    the file comes from there) | upstream path | MIT (`third_party/amdhv/LICENSE`) | what changed;
  - the upstream LICENSE ships at `third_party/amdhv/LICENSE`, as the Lilu and VirtualSMCSDK copies do; it is added
    with the first copied file, not before;
  - the Apple-derived tables (`vmcs/VmcsFields.def`, `svm/HvMsrs.hpp`, `memory/HvSlots.hpp`,
    `core/HypervisorApi.hpp:5-9`) come from a generator that isn't in amdhv's tree: only their numeric facts are
    taken, re-derived and recorded, never their comments (condition 3 of §3.3);
  - "studied, not copied" rows for KVM and bhyve, if they are cited.
- **`tools/hvf-smoke`** links only the system Hypervisor.framework, libc and POSIX, with nothing vendored. It is
  the base of `tools/hvcheck` (§9 T2) and gets its own PROVENANCE row under the same conditions.

| Taken as the starting point | Then |
|---|---|
| `vmcs/VmcsFields.def`, `memory/HvSlots.hpp`, `svm/HvMsrs.hpp` (field, slot and MSR tables) | not copied: re-derived from the SDK header and A0's `vmcs_rlut`/`msr_rlut` (licence condition 3); slot 0 as Apple's |
| `memory/VmxMap.hpp`, `vmcs/VmcsState.hpp`, `svm/VMCB.hpp`, `vmcs/VmcsCaps.hpp` (VMCS-on-VMCB translation, VMCB layout, capability synthesis) + `tests/vmx_map_test.cpp`, `vmcs_state_test.cpp` | check against the capability rule of §4.8 (AppleHV's restricted words ∩ implemented); one host test per advertised control and exit |
| `memory/Npt.hpp`, `svm/Asid.hpp`, `svm/CleanBits.hpp` + `tests/npt_test.cpp`, `asid_test.cpp`, `clean_bits_test.cpp` | add lazy pinning, the downgrade protocol, a fresh ASID on migration, spaces (§4.7) |
| `policy/FpuState.hpp` + `tests/fpu_state_test.cpp` | move the checks onto the kernel copy (§4.9 single fetch); add the XCOMP_BV/MXCSR rules and the kernel-held PKRU (§4.9) |
| `svm/SvmRun.S` | add RSB refill, SPEC_CTRL handling, host DR6/DR7 and XCR0 restore; keep the CLGI/STGI order (§4.9) |
| `svm/TscOffset.hpp` + `tests/tsc_offset_test.cpp` | check against §4.10's TSC rules and the clock commpage; sleep compensation comes from the `suspend`/`resume` callbacks (§4.4) |
| `core/Frontend.cpp`, `core/Vm.cpp`, `core/VmShared.cpp`, `core/VmRun.cpp` (trap handlers, VM objects, run loop) | a reference for the handlers' logic only: the front end is rewritten (below) |
| `tools/hvf-smoke` (at amdhv's root, not under `kext/Source/`; a mini VMM on the public API only) | becomes `tools/hvcheck`, extended to the criteria of §9 T2 and signed with `com.apple.security.hypervisor` |

Rewritten for Apple's ABI and this ADR: the front end (traps, callbacks, policy, lifecycle). amdhv's has 16-entry
tables, boot-args, run-time eviction and an IOKit sleep path (§3.3). Also rewritten: SVM enable (lazy, no boot-args)
and memory lifetime. Not taken: §3.3. bhyve's APIC files for A2 (§5). Nothing from Linux KVM (GPL-2.0): facts only,
confirmed against the AMD APM. The TSA microcode minimums of §4.13 are facts taken from Linux's `amd_tsa_microcode[]`
(GPL-2.0). They get a "facts only" PROVENANCE row and a license-auditor note when the table is written. Nothing from
AppleHV beyond interface facts. §3.2's decoder is our own code from the 25G241 bytes.

AMDVirt (MIT, © 2026 Ho Hoang Nam and Illia Haidai, @84c6a49) and RyzenHV @99627c6 itself are prior art only: facts
with citations in §1, §3.2, §3.3 and §7. Taking AMDVirt's pin eviction for A3 would need its own licence pass, and
both names in the notice.

## 7. Alternatives considered

- **RyzenHV native mode as shipped:** rejected, §3.3 and F-0002.
- **AMDVirt or amdhv as shipped (prior art, §1).** Both are MIT forks of RyzenHV on the native path. amdhv's code is
  A1's starting point (§3.3, §6), but not as shipped. All three, RyzenHV included, release AppleHV's registration at
  run time and decode `hv_get_support()` to set `kern.hv_support` (the #15 survey; RyzenHV: `HvFrontend.cpp:1388-1420`
  and `:1459-1530`). Paths below are under `kext/Source/` unless stated.

  **What they confirm.** The `hv_support_kext` path carries VZ, Docker Desktop, Lima, UTM and QEMU on AMD. This is
  self-reported, on Zen 2 only. More user reports, none reproduced here (r/Ryzentosh, via the #15 survey,
  ownback/Ryzentosh#16):
  - amdhv's author (2026-11-21) lists VZ working natively, plus Docker Desktop 4.100, Colima, Kiri, VirtualBox
    7.2.22, the Android emulator and QEMU hvf. VirtualBox 7 uses Hypervisor.framework (NEM). Whether it needs the
    in-kernel APIC, which amdhv only offers behind a boot-arg, decides whether it's an A1 or an A2 client (§5).
  - The one Zen 4 report is a 7700X (Raphael, like the bench's CPU) on 26.7.2. It ran the Android emulator on
    RyzenHV "with several tweaks", which aren't described.

  amdhv records counters, e.g. a 32-minute, 6-vCPU VZ guest with 36.7 M exits, 30.5 M of them nested page faults
  (`docs/COMPATIBILITY_CHECKLIST.md:385`). AMDVirt's results are statements (`docs/TESTING.md`). Neither fork covers
  Zen 4 or 26.7.1.

  **What they change here.** §3.2: their in-kernel decode, with our bounds check added and AMDVirt's repeated store
  removed, is option A (their form is F).

  **What we don't take, and why:**
  - *Registration.* Both release AppleHV's trap tables and callbacks at run time, then register 16-entry tables and
    their own callbacks (AMDVirt `HvFrontend.cpp:1594-1631`, amdhv `core/Frontend.cpp:1922-1961`). Their own
    comments say Apple's callbacks are left alone. Their personalities use their own match category, so AppleHV
    still loads. That is the `start()`-time stealing review 1 ruled out for §3.1. It also releases tables with no
    answer to traps already in flight (§4.2).
  - *Coverage.*
    - AMDVirt stubs task traps 2/3/8–11/14/15 and thread traps 6/8/13–15 (spaces, PIO notifiers, `vm_request`, MSI,
      `set_addrspace`). It sends `run_until` to the same handler as `run`, "the deadline is not honoured yet"
      (`HvFrontend.cpp:1564-1572`).
    - amdhv implements traps 0–13 with spaces, PIO notifiers and an opt-in in-kernel APIC without an APIC timer.
      It cuts each run to a 10 ms slice (`core/VmRun.cpp:27, 107-109`), and its docs say a finite deadline is
      reported as exit 52 (`docs/CAPABILITIES.md:56-60`).
    - Both cover what VZ calls (§4.3), which is consistent with their VZ reports.
    - amdhv derives its VMX capability words from what it implements (`vmcs/VmcsCaps.hpp`), the rule of §4.8.
  - *TSC.*
    - AMDVirt sets the offset from the client's absolute or relative TSC (read from the RW page,
      `HvFrontend.cpp:1189-1213`), with no compensation for host sleep. Its own tests record "TSC warped"
      (≈2000–2700 cycles) in Linux guests. A one-time per-core correction didn't help, and "the host skew changes at
      run time" (`docs/TESTING.md:28`).
    - amdhv computes the offset in a sync cell (`svm/TscOffset.hpp`). After host sleep it folds the measured host
      TSC loss into the offset, reloads the VMCB and flushes the ASID (`core/VmRun.cpp:286-297`).
    - Neither scales.
    - These are inputs to §4.4/§4.10 and T9. VZ uses the TSC-relative option (§4.3), so that path matters first.
  - *Memory.*
    - AMDVirt pins lazily per chunk on first touch, under a global limit of half of RAM. Over the limit it unpins
      blocks the guests haven't touched lately (`Vm.cpp:84-92`), with boot-args to change both. It flushes the
      guest TLB on every VMRUN.
    - amdhv pins at map time within per-VM limits (`core/VmShared.cpp:92-110`).
    - Neither handles the host unmapping or reprotecting the backing memory.
    - AMDVirt's reclaim is a reference for A3 (§8).
  - *Isolation.*
    - Both validate a kernel copy of the FP area and intercept XSETBV.
    - Only amdhv always intercepts #DB, #AC and #MC (`vmcs/VmcsState.hpp:116-117`). AMDVirt's exception intercepts
      are the client's bitmap as given (`VmcsState.hpp:300`).
    - Neither intercepts RDPRU. §4.9 stays as written.
  - *Crutches (AMDVirt).*
    - It flags HyperKit and Parallels by process name (`HvFrontend.cpp:356-359`).
    - A boot-arg switches off the entitlement check (`:447-450`).
    - For every client but HyperKit it hides AMD-only CPUID bits, because VZ (15.1) copied leaf 0x80000008 EBX
      through, its Linux guest wrote MSR 0x49, and VZ answered with #GP (`:1072-1080`). That is a per-client special
      case (out); the underlying question is O16.
    - amdhv has no process-name cases and always checks the entitlement (`core/Frontend.cpp:417-422`).
- **A shim or a replacement Hypervisor.framework:** a framework replacement; out of bounds.
- **Our own core from scratch:** possible, but the MIT translation layer (RyzenHV's, carried on by amdhv) and its
  tests save months and already match Apple's slot table. We keep the parts that are logic and rewrite the parts that
  are policy.
- **RyzenHV @99627c6 as the base instead of amdhv:** the same lineage and notice, but it lacks the trap coverage,
  deadline handling, derived capability words and tests listed in §3.3, and carries the shim and patcher that would
  have to be removed. Rejected (§3.3).
- **bhyve's SVM backend as the core:** mature, BSD-licensed, but built around FreeBSD's VM and vmm ioctl ABI, not the
  VMX-shaped framework ABI. Used for A2's APIC and as a reference for ASID/TLB handling.
- **DriverKit:** impossible; VMRUN and MSRs need ring 0.

## 8. Consequences and known gaps

- **Wired guest memory.** A1 pins guest pages on first touch and keeps them wired until unmap, protect or VM
  destruction. The pins stay within the cap (O19) and xnu's own global wire limit (§4.7).
  - On a real Mac guest memory isn't wired at all. AppleHV builds the guest space on an EPT pmap and faults it with
    `vm_fault`; it imports no wire call. So the pager is the only limit there, and guest pages can be compressed or
    paged out.
  - Here VMs run, but overcommit and compression of guest pages don't happen.
  - Our pins also count in the wired total that xnu's own `mlock` check uses. So a large guest can make another
    process's `mlock(2)` fail with the limit reached, where on a Mac it wouldn't.
  - **Pageable guest memory is the real parity target**: **A3**, with a matrix row and an issue. A3 reclaims under
    pressure with the downgrade protocol. xnu never calls the `memory_pressure` slot on x86 (O20, answered, H), so A3
    needs another kernel signal. The exported candidates are `mach_vm_pressure_level_monitor` and
    `mach_vm_pressure_monitor` (kpi.mach); using one without polling is A3's first research item.
  - The Orchestrator accepted the wired interim for A1, under xnu's limit (O15, 2026-12-08).
- **Parity gaps until A2:** the in-kernel APIC (§5) and VMCS shadowing (thread trap 8). Every Tahoe-capable Mac has
  both; each gets a matrix row and an issue.
- **Execute-only guest mappings** are refused (NPT can't express them, §4.7); matrix row.
- **Pinned guest memory with a cap** (§4.7, revision 6). Binding now matches AppleHV: at `hv_vm_map`, shared, not
  wired. Pinning on first touch, and HV_ERROR past the cap, are the deviation. Its matrix row stays until A3 or a
  safe eviction path (a follow-up on the pressure monitor; O20 showed xnu offers none through `hv_callbacks`).
  - One observable side effect is still open. Under plain `run`, a 2 MiB block pin produces fewer exit-48s than
    AppleHV, which gives one per first-touched page (RE addendum O17). Whether plain `run` pins only 4 KiB, and
    whether 2 MiB pins exist at all, is decided at M2 (D4, §4.7).
- **`HV_VM_ACCEL_APIC` returns HV_ERROR until A2** (§4.3, revision 6). This is a partial matrix row
  (ownback/Ryzentosh#93).
- **Preemption-timer precision** is the thread call's latency, not the VMX timer's (§4.8).
- **New attack surface.** A kernel-mode hypervisor is reachable by any entitled process. §4.9 lists the invariants the
  reviewer checks; T8 and the fuzzing run T11 (§9) exercise them.
- **Private variable and ordering.**
  - `hv_support_available` (§3.2) is found through the shape of the exported `hv_get_support()`. This deviates from
    PHASE2-PLAN's first wording (§3.2.2).
  - If a future build changes that shape or moves the variable out of `__DATA,__common`, nothing is written: the
    backend still works and `kern.hv_support` stays 0, visibly (fail closed, T16). The per-build check (condition 7)
    finds the change before the build is approved.
  - Each publish proves its own order (§3.2.1, condition 8). A boot whose publish thread call runs after the root
    mount runs as D, which the Orchestrator accepted, with T1 counting such boots (O15).
- **No unload.** Once the trap tables are registered the PlugIn can't be stopped or unloaded until shutdown (§4.2);
  updating it needs a reboot, like any boot kext.
- **CPU vulnerabilities the firmware leaves open.**
  - The bench's CPU reports no SRSO_NO, SBPB or IBPB_BRTYPE (§4.2). So mitigation B's IBPB doesn't stop SRSO from
    guest to host, and SRSO across the whole host is not something a backend can fix alone.
  - TSA is different. Zen 3 and Zen 4 never enumerate VERW_CLEAR, and VERW clears the buffers once the microcode is
    new enough (§4.13). So mitigation A depends on the patch level. The backend reads it at start (MSR 0x8B), and
    bridge 0008 is to record Linux's value (cpu.md C9). BIOS 4005
    (AGESA 1.3.0.1d per ASUS's list) is later than AMD's ComboAM5PI 1.2.0.3 fix, so A is expected to be available.
    That mapping is unverified and doesn't matter to the code, which reads the MSR. If the patch level is below the
    minimum, A stays unsupported: the state Linux reports as "Vulnerable: No microcode".
  - These are residual risks for a firmware or microcode update; documented, not hidden.
- **kpi.private and the sandbox library** from a non-Apple kext: OpenCore injection links them; an Auxiliary KC
  install via `kmutil` may refuse. Delivery stays OpenCore injection.
- Another hypervisor that sets `EFER.SVME` itself (VirtualBox 6's kernel driver) can't run a VM at the same time as an
  HVF VM; with no HVF VM running it is unaffected (lazy enable). A real Mac's VMX has a kernel refcount for this
  (`host_vmxon`); SVM has none to share.

## 9. Test plan

**Bench runs are at most 5 minutes each** (owner rule, revision 6). T11, T12 and T15 are rescaled to fit.

**Host (any machine, `make test`, clang + gcc, ASan/UBSan):**
- capability synthesis against the §4.8 rule; every VMX field ↔ VMCB mapping; every exit translation (SVM exit code +
  EXITINFO → VMX reason + qualification), including the exit-8, exit-43/44 and deadline → exit-52 paths; segment
  attribute conversion;
- NPT build/unmap/protect incl. fragmented descriptors and lazy pinning; xnu's wire-limit check at the limit, one page
  over, and with the limit raised between `hv_vm_create` and a refusal (re-read), a refusal logged once per VM; ASID
  allocator (migration, wrap, space switch); the downgrade protocol and the `inGuestCpu`/`tlbGen` handshake (every interleaving of the two
  sides), including the `exitEpoch` wait against a vCPU that re-enters at once, one that exits between the
  unmapper's two reads and then blocks on `spacesLock`, and one that is never run again; the deadline flag against
  `inGuestCpu` (every interleaving with the thread call), and a stale callout from an earlier `run_until` that must
  not end a later run; the exit-8 state machine (pending injection with the self-IPI, MOV-SS blocking, the IRET step
  with and without the guest's own TF, a faulting IRET, with no backend TF in any guest frame);
- XCR0 validity rules; XSAVE image validation (bad header, XSTATE_BV ⊄ XCR0, both XCOMP_BV forms, MXCSR reserved
  bits); single fetch (the validators run on a copy while a second thread mutates the source);
- the policy function (each entitlement/SDK/sandbox/hv_disable/mitigation case); trap argument validation tables;
- the §3.2 decoder: both accepted shapes with positive and negative displacements; every single-byte change of
  either shape, truncated input, and a near-miss that stops one byte short, all refused; the slide arithmetic of
  condition 3 for a slid and an unslid header; the bounds check at both section edges;
- the publish's fail-closed paths (§3.2.2), with the readers, the header lookups, `vfs_rootvnode`/`vnode_put` and
  the store mocked:
  - the refusals:
    - a refused decode;
    - `getsectdatafromheader` returning NULL or a size under 4;
    - `__TEXT` not found in the header;
    - an address one byte outside either section edge;
    - a misaligned address;
    - an initial value other than 0 through either reader (1, and an arbitrary value);
    - `sysctlbyname` failing or returning a wrong length at step 2;
    - a mounted root at step 1;
  - the read-backs: a mismatch through either reader at step 4, or `sysctlbyname` failing there;
  - each refusal makes no store and each read-back case stores 1 then 0. Every case logs exactly one line with its
    reason, sets `HVSupportPublished = false`, and leaves `start()` returning true with the trap tables registered;
  - `vnode_put` runs exactly once for every non-NULL `vfs_rootvnode()`;
  - the step-5 case (a vnode only at the second call) is not a refusal: the value stays 1, `HVSupportOrdered =
    false`, one fault line.

**Bench build:** `make kext symbols analyze kclink package` (kclink now with RyzentoshCPUHV, kpi.private and the
sandbox library), plus a read-only check that the build's KDK still has the §3.2 shape of `hv_get_support`
(condition 7).

**Candidate boot (Orchestrator, EFI lock), after B1:**
| # | Test | Pass |
|---|---|---|
| T1 | `ioreg`: RyzentoshCPUHV attached on IOResources in category AppleHV, and **AppleHV not attached**; `kern.hv_support` = 1; `kern.hv.*` present; `HVSupportPublished` = true and **`HVSupportOrdered` = true** (§3.2.1). Recorded: the publish time's offset from "PCI configuration end" (the margin), remoted's "initializing virtualmachine device", and the kextstat tags of AMFI, Sandbox and RyzentoshCPUHV (§4.1). A running tally of boots that ran as D because the root was already mounted, each reported with its timeline; more than 1 in 10 goes back to the Orchestrator (O15) | all, on every candidate boot |
| T2 | Framework API suite and A1's exit (2) (`tools/hvcheck`, derived from amdhv's MIT `tools/hvf-smoke`, which uses the public API only; signed with `com.apple.security.hypervisor`; revision 6): VM/vCPU lifecycle, map/unmap/protect, spaces, registers, VMCS, MSRs, FP state, run, run_until with finite deadlines (exit 52, measured lateness), interrupt from another thread, PIO notifier. **Conformance to the RE notes** (A0/A0b/A0c): there is no Intel-Mac reference run, so this shows conformance to what the RE recorded, not measured parity | every case returns the codes and exits the RE notes record |
| T3 | Policy: unentitled binary → HV_DENIED; `sysctl kern.hv_disable=1` (as root, Orchestrator) → HV_DENIED | both |
| T4 | QEMU `-accel hvf` boots a Linux guest to a shell | boots |
| T5 | A Virtualization.framework Linux guest (Apple's sample, ad-hoc signed with `com.apple.security.virtualization`) boots. Runs only after O4 and O9 are closed | boots |
| T6 | Docker Desktop (VZ backend) `docker run hello-world` (install needs the owner's OK). Runs only after O4 and O9 are closed | runs |
| T7 | `kill -9` a VM process with 4 vCPUs and 4 GiB mapped and touched: wired memory returns to its baseline (`vm_stat`); 100 create/destroy cycles: no growth. Wire limit (§4.7): root (Orchestrator) raises `vm.global_no_user_wire_amount` so that `vm.global_user_wire_limit` sits 2 GiB above the current wired total; a VM that touches 4 GiB gets HV_ERROR after about 2 GiB, with one fault line; the sysctl is then restored | all; the host stays responsive throughout |
| T8 | Guest isolation: a guest triple fault, a guest `out 0xcf9`, a guest `invd`, a guest `hlt` loop, a guest storm of `cpuid`; a PKRU probe (one VM sets PKRU, a second VM with CR4.PKE = 1 and XCR0 bit 9 clear reads 0 on the same CPU) and a PKRU persistence case (a guest with CR4.PKE = 1 and XCR0 bit 9 clear writes PKRU, takes a forced exit, reads it back unchanged); an #AC-loop and a #DB-loop guest; garbage fpstate (bad XCR0, XSTATE_BV, MXCSR); a second client thread mutating the RW region and the XSAVE areas during runs; unmap while a vCPU runs; `mach_vm_protect` to RW on the RO region and on the commpage mapping; `exec` with a live VM | host unaffected, exits reported, protect refused, no panic |
| T9 | Sleep/wake ×3 with a running VM. Blocked while the firmware framebuffer prevents system sleep (TESTPLAN P7); until it runs, the matrix shows parity item 6 as unproven | VM continues |
| T10 | Regression: sensors (P3–P5), MCE block (P2), idle power with no VM equals B1's number (SVM off) | unchanged |
| T11 | Fuzzing from user space: random and mutated arguments to all 28 traps, and random RW-region contents between and during runs, in runs of at most 5 minutes each | no panic, no leak, only documented error codes |
| T12 | SMP migration stress: 8 vCPU threads unpinned across all 24 CPUs for 5 minutes while another thread maps, unmaps and protects | no stale-translation access (guest-side checksums), no panic |
| T13 | SVM-off fallback: a test build whose `probe()` declines | AppleHV attaches as today, `kern.hv_support` 0, nothing else changes |
| T14 | `EFER.SVME` clear on every CPU with no VM: a read-only diagnostic sysctl counts the CPUs with SVME set | 0 after boot and after the last VM exits |
| T15 | Speed, after T5/T6 pass (§2 item 5). Every run is at most 5 minutes (owner rule; revision 6), so the workloads are rescaled to fit. One Linux guest image, the same vCPU count and RAM, run under VZ on the bench and under Linux KVM on the same machine (a bridge task). Workloads: CPU-bound (a kernel build); memory-bound (a large `memcpy`/page-touch run, which exercises lazy pinning); exit-heavy (`docker build` of a fixed Dockerfile with Docker Engine inside the same guest, so disk and network go through virtio). Recorded from AppleHV's kdebug codes (§4.1): exits per second by reason, nested page faults, and mean host cycles per exit; also the cost of D2's per-VMRUN reads of `EFER.SVME` and `VM_HSAVE_PA` (§4.6). KVM is the closest reference we can run, since no Intel Mac is available. | CPU-bound within 10% of KVM. The other two are recorded against KVM; a gap above 2× is analysed by exit reason and fixed or explained before A1 ships |
| T16 | Fail closed (§3.2.2, condition 6). Three test-only builds, one boot each. They come from a compile-time switch the release build doesn't have, and their version string says so: (a) shape: the decoder expects one byte of the frame form changed, as a new macOS build would present; (b) bounds: the check is run against `__DATA,__data` instead of `__DATA,__common`; (c) guard: the publish thread call is entered 30 s after `start()` instead of at once, when the root is mounted on every boot, so the real `vfs_rootvnode()` returns a vnode at step 1. The value is captured with `hv_get_support()` before and after each publish attempt and logged by the test build | on each boot: `kern.hv_support` = 0, and the logged value is 0 before and after (nothing written); exactly one fault line naming the check (shape, bounds, root mounted); `HVSupportPublished` = false with that reason; RyzentoshCPUHV attached and AppleHV not attached; `kern.hv.*` present and T2's lifecycle subset passes for a client that skips the `kern.hv_support` check; T10's checks unchanged; no panic |

## 10. Rollback

Disable the PlugIn's `Kernel/Add` entry and reboot: AppleHV takes the category again and the machine is as today (the
PlugIn can't be unloaded at run time, §4.2). Without SVM (BIOS off) `probe()` declines on its own.

## 11. Open items

Closed while writing this ADR: AppleHVClient doesn't exist (A0b B1, A0c Q3); callback contexts (A0b B3); `exec()`
calls `task_destroy` (A0b B3); `hv_support_available` is writable data (A0b B6); VZ's `isSupported`/validation and
entitlements (A0c Q1/Q2); mitigation bits (A0b B7); `vmx_cap_constraints` (A0b B9); HV_FAULT (A0c Q4). Closed in the
revision after review 1: where 25G241 calls `PE_initialize_console(kPEEnableScreen)` relative to root mount, and the
first reader of `kern.hv_support` (§3.2.1; remoted, A0c open item 3); no kext imports `_hv_get_support` (§3.2); the
§4.2 CPUID gates on the bench (cpuidump, 2026-12-07 20:30Z). Closed in revision 2: who writes `hv_support_available`
in 25G241, the shape of `hv_get_support`, and the KPI sets of `hv_get_support`, `_mh_execute_header`,
`getsegbynamefromheader` and `getsectdatafromheader` (§3.2); VZ's Hypervisor.framework imports (§4.3). Closed in
revision 5: O15, answered by the Orchestrator on 2026-12-08. Guest memory stays wired in A1, checked against xnu's
global wire limit with no budget of our own (§4.7), and pageable memory (A3) is the real parity target (§8). A boot
whose `start()` follows the root mount runs as D, and T1 counts such boots (§3.2.1).

**Status at revision 6 (2026-12-13).**
- Sources: the A1 [RE note](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675330175) (Q1–Q5) and its [O-item addendum](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434), both static on 25G241, and the A1 PR's [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682) (items 1–5, same builds; M1a).
- Confidence: H means read in the binary; M means binary plus inference.
- The revision 5 table below is kept as the record.

| Id | Status | Answer, or what is still open | Where |
|---|---|---|---|
| O4 | **answered** (H) | `handle_exit`'s boolean is `run`'s `until` flag (`run(-1, false)` / `run(deadline, true)`). The exits the kernel absorbs are the Q3 table, with row 48 corrected: resolved only under `run_until`. A kick reaches user space as exit 1 with HV_SUCCESS. Corrected by O22: the addendum's "per-vector check (vcpu+0x40/+0x70)" is the guest counter-overflow check | [addendum O4](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.8 |
| O8 | **runtime-only** | Is VM_CR.SVMDIS 0 in this BIOS? Read at the M1 candidate boot | §4.2 |
| O9 | **answered** (M/H) | Ordinary VZ guests keep AppleHV's default proc2, so RDRAND/RDSEED exiting is off. VZ writes proc2 only in its nested-VMX emulation, which the capability word masks. Runtime-only: whether x86 VZ exposes VMX to a guest | [addendum O9](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.8 |
| O10 | **answered** (H interrupts; M/H TSC) | `suspend` runs on the boot CPU with interrupts off and the other CPUs offline. vm+0x2a0 is the shared host-TSC snapshot and vcpu+0x188 the saved guest-TSC base. After resume, TSC_OFFSET is rewritten so sleep time is hidden | [addendum O10](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.4, §4.10 |
| O11 | **answered** (H) | Private has `hv_*`, `_mh_execute_header`, `getsegbynamefromheader`, `proc_sdk`, `cs_valid`, `csproc_hardened_runtime`, `mp_cpus_call/kick` and `thread_call_cancel_wait`. Unsupported has `getsectdatafromheader`, `mp_rendezvous_no_intrs`, `cpu_number` and `tsc_get_info`. BSDKernel has `vfs_rootvnode` and `vnode_put`. Mach has `thread_call_{allocate_with_options,enter_delayed,free}`. **`_sysctlbyname` is exported in com.apple.kpi.libkern**, as an alias of `_kernel_sysctlbyname` (both at 0xffffff80007e74f0), read from the kernel's `__LINKINFO,__symbolsets` (all 9 sets, 25.6.0). `_kernel_sysctlbyname` is in no set under its own name. `_hv_support_available` is in no set (§3.2 stands) | [RE note Q1, contradiction 4](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675330175); [PR-stage RE items 2, 5](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682); §3.2, §4.1 |
| O12 | **runtime-only** | Is the in-memory kernel header slid? Log both values once at the M1 candidate boot | §3.2.1 |
| O13 | **answered** (H) | On a non-APIC VM, task traps 10 and 11 and thread trap 13 return HV_NO_DEVICE before any copyin. `vm_create` never returns HV_UNSUPPORTED, so A1 refuses `ACCEL_APIC` with HV_ERROR | [addendum O13](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.3 |
| O14 | **answered** (H; M: an invalid value is ignored) | The mask is CPUID.(0xD,0).EAX & 0xE7. The validity rules apply, the value starts at 1, and it is switched on every entry and exit | [addendum O14](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.10 |
| O16 | **answered** (H) | VZ makes 0xc0000081–84, 0xc0000100–102, 0x174–176 and 0x10 native, but not 0x49. A guest write to 0x49 exits to VZ, as with AppleHV (§2 item 3). Classified at T5 | [addendum O16](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.10 |
| O17 | **answered** (H mechanism; M observable) | AppleHV binds at `hv_vm_map` with `mach_vm_remap(copy = FALSE)` into a pageable guest map. No kernel hook keeps an NPT copy coherent. Under plain `run`, every first touch is exit 48 to user space | [addendum O17](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434); §4.7 |
| O18 | answered (revision 5) | Phase 2, last in track A | §5 |
| O20 | **answered** (H) | xnu never calls `hv_callbacks.memory_pressure` on x86: `_hv_callbacks` (0xffffff8000dfce50, 8 slots) +0x38 is only stored by `hv_set_callbacks` and zeroed by `hv_release_callbacks`. Every other slot has the call sites A0b B3 gives. AppleHV registers NULL there and has no eviction of its own. So the cap stands (D5); pressure-monitor eviction is a follow-up | [PR-stage RE item 1](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682); §4.4, §4.7, §8 |
| O21 | **answered** (H; M for an already-mapped gpa) | `hv_vm_map` checks a–g in AppleHV's order; a copyin fault is HV_ERROR; size 0 is HV_ERROR; no alignment error exists, unaligned arguments are rounded to pages | [PR-stage RE item 3](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682); §4.3 |
| O22 | **answered** (H) | `handle_irq` checks no host vector. It resumes unless an AST, the kick bit or a guest counter overflow (IA32_PERF_GLOBAL_STATUS) is pending. Host interrupts reach the host's IDT because `run` restores IF before `handle_exit`; NMI and #MC are re-raised after the exit. The SVM obligations are in §4.8 | [PR-stage RE item 4](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682); §4.8, §4.10 |

**Open at revision 6.** None of these blocks M0. Nothing below is guessed; each needs evidence or a ruling.

| Id | Question | Closed by |
|---|---|---|
| O19 | **The memory cap's value.** The cap stands. D5 is open until M2 (ruling 7): charging the task's user-wire accounting fails §4.7 (`munlock`). M2 decides between checking each pin against xnu's global wire limit without charging the task, and a documented fixed cap | Architect at M2 ([PR handoff, D5](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676061178); [rulings](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676485738)), before M2's memory code |
| O23 | **Docker Desktop's own pre-checks before VZ.** Read amdhv `docs/DOCKER_DESKTOP.md` and AMDVirt `docs/TESTING.md` first | research, then T6 |
| O24 | **The OpenCore Boot KC link proof** (`make kclink`). **kpi.private: answered at M1b** on the bench (25G241): the HV PlugIn links in the full pass and alone, every import resolved and every `hv_*` import nonzero (§12 "M1b"). Still open: the sandbox library (no import until M2's policy), and whether OpenCore resolves kernel externals that are in no KPI set, such as `_hv_support_available` (in none of the 9 sets, O11) | `make kclink` at M2 for the sandbox library; a probe symbol for the rest |
| O25 | **The exact error for a `hv_vm_map` over an already-mapped gpa** (M: HV_ERROR) and the thread-trap answer for a NULL thread target (A0 records only task-trap answers; thread trap 13 follows O13: HV_NO_DEVICE) | RE, before M2's trap code |
| O26 | **The default mitigation word.** §4.13 gives AppleHV's default as 0x3f with 0x08 cleared (A0b B7). The [M1 baseline](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676952187) on the bench (25G241, AppleHV loaded) reads `kern.hv.vmx_mitigations` 1 and `kern.hv.vmx_supported_mitigations` 33 (0x21: A and E). Whether the default word is masked by the supported word before it is published, and so what RyzentoshCPUHV publishes on the bench, is open | RE of AppleHV `init_mitigations`, before M2's `kern.hv.vmx_*` leaves |

Revision 5's table, kept as the record:

| Id | Question | Closed by |
|---|---|---|
| O4 | The boolean argument of AppleHV's `handle_exit` (run_until mode vs APIC VM) and the full list of exits `run()` absorbs. Gates T5/T6 | RE of `hv_vmx_vcpu_t::run` 0x66ae, before code beyond the skeleton |
| O8 | Is SVM enabled in this BIOS (VM_CR.SVMDIS = 0)? The CPUID part of the §4.2 gates is answered by the bench dump (§4.2) | bridge 0008 Part A step 2 |
| O9 | Does Virtualization.framework mask RDRAND/RDSEED exiting by the capability word (SVM can't intercept them)? Gates T5/T6 | RE of the VZ XPC's control setup, before code beyond the skeleton |
| O10 | Interrupt state at the `suspend` call (no `cli` in `acpi_sleep_kernel`); what AppleHV's vm+0x2a0 / vcpu+0x188 do after resume | A0b open items 1 and 3 |
| O11 | KPI-set membership of the remaining imports (`cpu_number`, `thread_call_*`, `sysctl_*`, `mp_*`, `proc_sdk`, `cs_valid`, `csproc_hardened_runtime`); the §3.2 ones are answered | the KDK's System.kext symbol sets (copies in `temp/cpu-re/kpi/`), then `make kclink` |
| O12 | Whether the in-memory kernel header is slid in the Boot KC. Condition 3's arithmetic is right either way; this pins which case the T1 boot actually takes | implementation: log both values once on the first candidate boot |
| O13 | AppleHV's answer for task trap 11 and thread trap 13 on a VM without the in-kernel APIC (HV_NO_DEVICE is inferred) | RE of AppleHV traps 11 and 13 |
| O14 | AppleHV's guest-XCR0 rule: which values it accepts and when it loads them (rw pending flag 0x20, A0) | RE of AppleHV `prepare_run` |
| O16 | VZ and AMD's CPUID. AMDVirt reports that VZ (15.1) copies leaf 0x80000008 EBX from the host, so its Linux guest sees AMD's IBPB bit, writes MSR 0x49, and VZ injects #GP (§7). Does VZ on 25G241 make 0x49 native through `hv_vcpu_enable_native_msr` (it imports it, §4.3; 0x49 is in AppleHV's `msr_rlut`, A0)? Either way the backend doesn't absorb the exit: a non-native 0x49 write goes to the client as with AppleHV (§2 item 3). If VZ's answer then breaks Linux guests, that is VZ reacting to AMD's CPUID, classified with evidence at T5 | RE of the VZ XPC's native-MSR calls, before T5 |
| O17 | Bind guest memory at `hv_vm_map` (a memory entry for the range, pinned lazily from it) instead of at first touch, to match AppleHV's `mach_vm_remap` binding (§4.7, §8) | implementation, with a T7 case that replaces the host mapping between map and first touch |
| O18 | Does A2 (the in-kernel APIC and VMCS shadowing) land in phase 2 or later? No named client needs it, but parity requires it (§5) | **Answered** by the Orchestrator on 2026-12-08: phase 2, last in track A. A1 may ship first with the A2 rows partial (§5) |

## 12. Review record

### Review 1 (claude-fable-5-2/high, 2026-12-07): request changes

Blocking findings and where they are addressed: B1 (when the `kern.hv_support` store can happen) in §3.2, §3.2.1 and
§4.2; B2 (isolation invariants) in §4.9 and §4.10; B3 (downgrade ordering, ASIDs, map-over, space switch) in §4.7.
Should-fix: S1 §4.7/§8; S2 §4.3/§4.8/§8; S3 §4.2/§4.8 (the bench's CPUID dump of 2026-12-07 20:30Z answers its
request to dump Fn8000_000A); S4 §4.10; S5 §4.4/§4.5; S6 §4.2; S7 §3.2; S8 §9; S9 §4.8/§11; S10 §2, §4.3 and §4.6.
Nits: T1 "not attached" (§9), exec-only refused (§4.7), #MC re-raise (§4.9), the F-0002 reference (FINDINGS).

**Ruling on §3.1: parity path.** `probeCandidates` picks by score within a category and skips a personality whose
category is taken; the replacement branch needs `IOPrimaryDriverTerminateOptions` on the client, which we don't set.
No boot/non-boot combination terminates us, and when we arrive first the break comes before `isModuleLoaded`, so
AppleHV is never loaded. This is IOKit's own selection, made in `Info.plist`, with a `probe()` that declines honestly,
and stronger than the ADR-0001 precedent because the holder is a working driver for the CPU present. Conditions: T1 on
every candidate; no `start()`-time stealing; the strict `probe()` of §4.2 (S3).

**Ruling on §3.2: not a workaround; platform enablement.** Option A is none of what the parity rule forbids (no script,
daemon, timing, boot-arg or code patch), and it yields the real-Mac observable that parity target 5 requires; D fails
"if a real Mac can, we must". It is also not what a real Mac's driver does, so it is classed as platform enablement,
like the AMD_Vanilla patches but narrower, and recorded that way rather than as plain parity. B is worse than first
stated (§3.2 table). The acceptance holds only if:
- the store is ordered before the first reader by argument, with no wait in `start()` (§3.2.1);
- S7's hardening and fail-closed-to-D are in place (§3.2 conditions 3 and 6);
- it is re-verified for every pinned build (condition 7).

If the ordering can't be shown, A degrades into a late fix-up, which is a workaround: A1 then ships D and escalates.

Review 1's open questions:
- `PE_initialize_console(kPEEnableScreen)` relative to IOResources matching and root mount: answered in §3.2.1.
- An Intel Mac for T2: none available, so T2 is relabelled as conformance.
- AVX-512 promotion: xnu promotes threads on first use, so the backend saves and restores the live XCR0 either way
  (§4.10).
- Wired guest memory: O15.

### Revision 2 (prior art, 2026-12-07)

AMDVirt and amdhv (§1, §7) find `hv_support_available` by decoding `hv_get_support()` in the kernel. 25G241's
`hv_get_support` has exactly the decoded shape, and every primitive the bounds check needs is exported. So §3.2's
option A now takes the address from that decode, as the last step of `start()`.

That removes from §3.2.1 Lilu, the two-event latch, the TooLate case and Lilu's thread call. It adds a dependency on
one exported function's shape, checked per pinned build (condition 7). Review 1's ruling on §3.2 was given on the
Lilu variant (now A-L), so the re-check rules on A.

Also added:
- the 25G241 writer sweep (only `kernel_bootstrap` writes the variable; no kext references it);
- the "IOKit" resource's publisher (§3.2.1);
- the VZ XPC service's Hypervisor.framework imports (VZ needs nothing from A2, §4.3);
- O16, VZ and MSR 0x49.

AMDVirt's repeated store (F) and both forks' run-time eviction of AppleHV are recorded as rejected.

### Review 2: re-check of revision 2 (claude-fable-5-2/high, 2026-12-07, on 3336bbe): request changes

Two blocking findings, both small text fixes; the reviewer checked every 25G241 fact behind option A again.

**Blocking findings and where they are addressed:**
- **N1.** §3.2.1 was still an assumption, and a late `start()` would publish silently. Addressed in §3.2 (mechanism
  steps 1 and 5, conditions 8 and 9) and §3.2.1: the per-boot root-mount guard.
- **N2.** INVD was missing from the always-intercept list. Addressed in §4.9, together with the other
  VMX-unconditional exits.

**Should-fix:**
- F1 (deadline race): §4.8, §4.10 step 2.
- F2 (thread-call lifetime, `thread_call_cancel_wait` in kpi.private): §4.8, §4.1.
- F3 (exit 8): §4.8.
- F4 (LbrVirt): §4.2, §4.10.
- F5 (PKRU): §4.9, §4.10. The host XCR0 was read on the bench: 0x7.
- F6 (downgrade wait): §4.7, `exitEpoch`.
- F7 (binding at first touch): §4.7, §8, O17.
- F8 (O16 must not absorb the exit): O16.

**Nits:** `hv_trace_guest_*` aren't KPI (§1 table, §4.1); remoted's second check (§3.2.1); condition 3's header and
wrap wording; the rate-limited HV_NO_RESOURCES log (§4.7).

**Re-ruling on §3.2: the ruling carries over to A**, platform enablement and not a workaround. A is better than A-L:
the shape dependency is static per pinned build and fails closed, where Lilu added a third-party kext, TooLate and a
second asynchronous step. Added conditions: the root-mount guard (now 8), the OID check (in 7), the atomic store with
a barrier (now 9). The facts the reviewer re-checked:
- the bytes at 0xffffff80003ffd30;
- `__DATA,__common` (0xffffff8000c9e000 + 0x1bcda0) containing the variable;
- exactly three RIP-relative references in the kernel;
- the `hv_support` OID as the only data pointer (0xffffff8000f08390);
- the KPI sets;
- condition 3's slide arithmetic: correct whether or not the header is slid, and a mixed case fails the bounds check.

**Re-ruling on §3.2.1.** Fact 1 holds. `publishPMRootDomain`'s only caller is in `IOPMrootDomain::start`, reached from
`PMInstantiatePowerDomains` before any PCI nub exists. Without the guard the argument had a hole. With condition 8 the
review-1 condition is met: every boot that publishes carries its own proof, and every other boot is D with a fault.

**Review 2's open questions, answered in revision 3:**
- `vfs_rootvnode`/`vnode_put` are in kpi.bsd (KDK `BSDKernel` set).
- Sandbox is in the Boot KC and loads right after IOKit starts (§4.1).
- Host XCR0 is 0x7 (§4.9).
- An IOResources driver blocking in `start()` now costs D, never a late publish (§3.2.1).
- O15 is narrowed.

### Confirmation of revision 3 (claude-fable-5-2/high, 2026-12-07, on 019f9bb): approve with nits

N1, N2, F1–F8 and review 2's nits are closed, and the §3.2.1 per-boot proof is sound. The reviewer checked the KPI
symbols, `_PE_init_iokit`, `_load_security_extensions_function` and `_mac_late` against the 25G241 binaries. Both
rulings of review 2 stand unchanged, and O15 as narrowed is the right question for the Orchestrator. The reviewer
asked for three text fixes (C1–C3), to land before code; applied as written, they need no further round. Revision 4
applies them:
- **C1.** The `exitEpoch` wait could deadlock: the epoch was recorded after reading `inGuestCpu`, and the vCPU
  incremented it before clearing `inGuestCpu`. Fixed in §4.7 (both orders, and a wait condition that ends at the first
  of "out of the guest" or "exited since the scan"); host tests in §9.
- **C2.** "Else 0" for PKRU reset the keys of a guest with CR4.PKE = 1 and XCR0 bit 9 clear at every exit. Fixed in
  §4.9 (kernel-held PKRU per vCPU) and §4.10 steps 3 and 8 (XCR0 at VMRUN is exactly the guest's); persistence case in
  T8.
- **C3.** The exit-8 IRET step overwrote the flags the IRET popped, and its faulting case let a TF into a guest
  frame. Fixed in §4.8 step 3 (RFLAGS left alone; DR6.BS cleared only for the backend's own step) and step 4
  (all-vectors intercept while armed; strip and re-inject). The leak revision 3 documented is gone.
- **Nit a** (a stale callout ending a later run: §4.8 "Checking", §4.10 step 2) and **nit b** (the self-IPI after an
  injected event: §4.8 step 1) are applied.
- **Citations** for §3.2.1: `bsd_init`'s `rootvnode` store and `bsd_utaskbootstrap` call, the six writers, the
  memory-order clause on `bsd_init`'s side, `vnode_get`'s NULL case. Condition 7 now re-verifies that the only NULL
  store precedes `bsd_utaskbootstrap`.

### Prior art 2: the #15 survey (Orchestrator, 2026-12-07), checked by the Lead

The Orchestrator forwarded the #15 investigators' verdict. The Lead checked each point in the clones (`repositories/`,
read only) before using it:
- All three backends release AppleHV's registration at run time and decode `hv_get_support()`. Confirmed, RyzenHV
  included (§7). The category hold (§3.1) and §3.2 stay the parity path.
- amdhv as A1's base: taken (§3.3, §6), after a license-auditor pass (OK with conditions, §3.3).
  - Its trap coverage, deadline, capability words, entitlement check and tests are as stated.
  - Its handling of host sleep with a live VM rests on an IOKit notifier and a polling wait. Neither is taken: §4.4's
    callbacks need neither.
  - Its VZ records are on Zen 2. 26.7.3 is inferred from the dates.
- VZ needs no in-kernel APIC. This was already §4.3. QEMU creates its VMs with `HV_VM_DEFAULT` too (§4.3), so
  QEMU/UTM is an A1 target as well. A2 (the in-kernel APIC and VMCS shadowing) closes parity gaps that no exit
  target uses.
- The VZ XPC's `com.apple.security.hypervisor` entitlement was already confirmed by a codesign dump on the bench
  (A0c Q2).
- 0xfae94008 is HV_FAULT. A0c Q4 already closed this from the 26.5 SDK header; amdhv's `kHvFault`
  (`core/Frontend.cpp:119`) agrees.
- AMDVirt's lazy pinning (`kext/Source/Vm.cpp:84-124`: 2 MiB chunks, a global limit of half of RAM, clock eviction)
  is the model §4.7's lazy pinning already follows. Its eviction stays a reference for A3.

### Field reports (the #15 survey's read of r/Ryzentosh, 2026-12-07, after CPU#6 merged)

Evidence and one test, no design change:
- §2 item 1: UTM's QEMU backend refuses while `kern.hv_support` is 0 (RyzenHV issue 4, read by the Lead). Refined in
  revision 5: the check is UTM's new-VM wizard asking `VZVirtualMachine.isSupported`, and QEMU itself doesn't read the
  sysctl (§2 item 1).
- §2 item 5: the guests must also run at usable speed, so T15 is new. It compares against KVM on the same machine, and
  CPU-bound work must be within 10% of KVM.
- §2: Parallels on 25G241 needs RyzenHV's shim, `amfi_get_out_of_my_way` and build-locked patches. AMFI off breaks
  DRM, so a native backend with AMFI on is the only path that keeps both (F-0002).
- §7: amdhv's author's list of working clients (VirtualBox 7.2.22 among them, a possible A2 client) and a Zen 4 report
  (7700X, 26.7.2, RyzenHV with undescribed tweaks).
These are user reports and nothing was reproduced. They change no section the reviewer approved; T15 adds a test.

### Revision 5 (2026-12-08, after CPU#7 merged): the deviation, fail-closed, O15

At the Orchestrator's request:
- **§3.2.2 names the deviation** from PHASE2-PLAN's first wording ("resolved symbol (Lilu), never by decoding code").
  It says why decode plus bounds beats symbol resolution here, and what makes it not the forks' workaround.
  PHASE2-PLAN's A1 bullet now points there.
- **Fail closed** is spelled out in §3.2.2 and condition 6. T16 tests it on hardware, and the host tests drive every
  refusal path.
- **The re-check must rule on §3.2.2 by name.**

Also in this revision:
- **The OID read-back.**
  - `sysctlbyname` is in kpi.libkern, as an alias of `kernel_sysctlbyname`. So mechanism steps 2 and 4 also read
    `kern.hv_support` through its OID.
  - That checks on every boot what condition 7 checks per build: the decoded address is the variable the sysctl
    reports.
  - The forks make the same read (the prior-art note §3).
- **O15 answered** (§4.7, §8, §11).
  - The Orchestrator first ruled "no budget of our own; xnu's normal limits apply".
  - The Lead showed two things. xnu limits only user wiring: in `vm_map_wire_count_add`, kernel wiring never fails.
    And charging the task can be undone with `munlock(2)`.
  - The ruling became xnu's own global mlock check on each pin.
  - D on a late `start()` is accepted, with a tally in T1.
- **Mitigation A gates on the microcode patch level** (§4.13), after the control plane's assumption check C9.
  - Zen 3 and Zen 4 never enumerate VERW_CLEAR.
  - `machdep.cpu.microcode_version` is AMD_Vanilla's constant 186, so the backend reads MSR 0x8B itself.

### Re-check of revision 5 (claude-fable-5-2/high, 2026-12-08, on cf92e57): approve with nits

No blocking findings. Revision 4's fixes C1–C3 are present as written.

**Ruling on §3.2.2: accepted.** Option A remains platform enablement and not a workaround, now as a declared deviation
from the plan's wording "through the resolved symbol (Lilu), never by decoding code". Review 2's ruling stands under
conditions 1–9.
- The two reasons are accurate and sufficient: no Lilu dependency, and no TooLate case or second asynchronous step.
- The forks' versions are workarounds because of what surrounds the decode, not the decode itself: a boot-arg and a
  LaunchDaemon, a repeated store, run-time eviction, no bounds check and no ordering. A has none of these and fails
  closed.
- The reviewer checked the fork facts against the clones.

The other rulings:
- **Fail closed** meets the Orchestrator's requirement. T16 (a)–(c) is adequate for hardware; the initial-value and
  read-back paths can only be forced on the host.
- **`sysctlbyname`** is in kpi.libkern and safe to call from `start()`, and the per-boot OID check is worth its cost.
- **§4.7's four claims** hold: kernel wiring never fails; `munlock` refunds independently of the descriptor's hold;
  `vm_page_wire_count` is in the Private set; 128 MiB.
- **§8's framing** is correct.
- **§4.13:** the AMD_Vanilla patch only changes the kernel's own read.

Nits and where they are applied:
- §3.2.2: a symbol-table walk of our own is rejected too; the read-back through both readers is moved out of the
  differences (the forks do it too); RyzenHV's daemon runs at boot under launchd, not "after login" (also fixed in §1,
  the §3.2 table row E and F-0002); amdhv's user-client toggle and un-publish on stop, which condition 5 excludes.
- Host tests (§9): `getsectdatafromheader` NULL or short, no `__TEXT`, `sysctlbyname` errors at steps 2 and 4, an
  initial value other than 0 or 1, `vnode_put` exactly once, and the step-5 recording case.
- Condition 7: `make kclink` proves the Libkern link. Step 4 notes the calling context.
- §4.7: the check-then-pin race and its bound. §8: our pins can make another process's `mlock` fail.
- §4.13: a stepping missing from the table means unsupported; the level is checked on every CPU; VERW uses the memory
  operand; the GPL facts get a PROVENANCE row (§6). The AGESA mapping is marked unverified in §8.

### The #17 assumption audit (Orchestrator, 2026-12-08, after the re-check): facts only

The Orchestrator forwarded the control plane's #17 audit (`docs/Research/assumptions-2026-12/cpu.md`,
ownback/Ryzentosh#19) and asked for its items 4, 6 and 7 in this PR. The Lead re-checked the QEMU, UTM and ryzen_smu
sources at the audit's commits, and RyzenHV issue 4. There is no design change, and the re-check above doesn't cover
these edits:
- §2 item 1 and §3.2: current QEMU and UTM don't read `kern.hv_support` (C12). Revision 4's reading of RyzenHV issue 4
  as a sysctl check is corrected. The publish is still required for VZ (A0c Q1) and `remoted` (§3.2.1). (Superseded
  by the delta re-check below: UTM reads it through VZ.)
- §5: no named client needs A2 (C12, C13). A2 is built when a client needs it, and the parity gaps stay open.
  (Superseded by the delta re-check below: A2 is still owed, and the Orchestrator placed it in phase 2, O18.)
- Outside this ADR: the SMU mailbox triples and SMN access (PHASE2-PLAN), and F-0004's answer for the ~112 W ceiling
  (the X3D voltage cap, C5).

### Delta re-check of the #17 edits (claude-fable-5-2/high, 2026-12-08, on 06d13dd and 241bbad): request changes

PR #8 had already been merged, so the fixes are in CPU#9. **Q1: the §3.2 rulings stand.** Neither depended on UTM or
QEMU as readers. The findings, each verified by the Lead, and where they are applied:
- **Blocking: "may shrink to nothing" contradicted the parity rule.** A real Mac serves both A2 features to any
  program. §5 now says A2 gates no A1 exit, comes last in track A and is still owed. A named client raises its
  priority. O18 leaves the phase to the Orchestrator. PHASE2-PLAN and the status line say the same.
- **The UTM correction over-corrected.** UTM's new-VM wizard asks `VZVirtualMachine.isSupported`, so UTM depends on
  `kern.hv_support` through VZ. RyzenHV's sysctl write is a separate switch, not part of native mode. Fixed in §2
  item 1, §3.2, the field-report note above, F-0002, STATE and CHANGELOG.
- **"The committer" understated amdhv's authorship.** The history at 627b9f1 has more contributors (§3.3 item 4).
  The Orchestrator was asked to confirm that its ruling covers them. Applied in §3.3, PROVENANCE, PHASE2-PLAN and
  STATE.
- **Afterwards (Orchestrator, 2026-12-08):** A2 lands in phase 2, last in track A, and A1 may ship first with the A2
  rows partial (O18). The amdhv ruling covers every contributor. The Lead fetched the full history (219 commits at
  627b9f1), and PROVENANCE lists the authors. Applied in §3.3 item 4, §5, §11, PHASE2-PLAN, PROVENANCE and STATE.
- Nits:
  - PROVENANCE's intro now covers its "Planned" table, and the bhyve/KVM "studied" row is due at copy time.
  - The A0 note's QEMU and UTM open items are answered.
  - The Raphael PM-table count is 14, not 18 (PHASE2-PLAN). The audit has the same miscount.

Models: design by claude-opus-5-5/max (Lead); RE by claude-opus-5-5/high (reverse-engineer ×2) and by the Lead (the
§3.2.1 evidence, the CPUID dump, revision 2's and 3's 25G241 facts); web facts by claude-haiku-5-5/medium
(web-researcher); reviews 1 and 2 and the confirmation by claude-fable-5-2/high (reviewer); the revision after review 1
by claude-opus-5-5/max (a fork of the Lead); the prior-art survey by claude-opus-5-5/high (worker, citations
spot-checked by the Lead); the licence audit of amdhv by the license-auditor agent; revisions 2, 3, 4 and 5 by the
Lead; the delta re-check of the #17 edits by claude-fable-5-2/high (reviewer).

### Revision 6 (draft, 2026-12-13, the A1 PR for ownback/Ryzentosh#92, milestone M0)

**Evidence.**
- The A1 [RE note](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675330175) and its [O-item addendum](https://github.com/ownback/Ryzentosh/issues/92#issuecomment-7675605434).
- Binaries (25G241): kernel 1291D44A, AppleHV 3D8ED9BA, Hypervisor.framework E6A1094A, VZ XPC 194120BA.
- The Issue stage's handoff (ownback/Ryzentosh#92) set the decisions below.
- Nothing from amdhv is copied in M0.

**Corrections, made where the text stands:**
- **The `hv_support` store** is in `kernel_bootstrap_thread()` (+0x4ba), not `kernel_bootstrap()` (§1 table, §3.2).
- **Thread traps 3, 4 and 10** take the framework's MSR index (≤ 0x99), not the MSR number (§4.3, §4.10).
- **Exit 48 on a mapped GPA** resumes the guest only under `run_until`. Plain `run` loads the page and still exits
  to user space (§4.7, §4.8).
- **kpi.private isn't new for this repo:** the PM PlugIn already links it (`src/pm/Info.plist`; §4.1).

**Decisions:**
- **Base:** amdhv @627b9f1 (MIT, © 2026 Illia Haidai). Single files may be copied from @923cb26, each with its own
  PROVENANCE row. A license-auditor pass runs before the first copy (§3.3).
- **AppleHV loses the match.** It loses IOMatchCategory "AppleHV"; there is no eviction and no boot-arg (§4.1).
- **`HV_VM_ACCEL_APIC`** returns HV_ERROR until A2 (ownback/Ryzentosh#93). On a non-APIC VM, task traps 10 and 11
  and thread trap 13 return HV_NO_DEVICE (§4.3, §8).
- **MSI delivery is A2** (§5; PHASE2-PLAN A1).
- **SVM enable:** a global refcount over VM lifetime, with `EFER.SVME` and `VM_HSAVE_PA` ensured before every VMRUN
  (§4.6).
- **Guest memory** (§4.7, §8):
  - It binds at `hv_vm_map`, sharing the task's pages without copy-on-write, and pins on the first NPT fault.
  - Unmap, protect and destroy unpin.
  - An unmapped GPA is exit 48 to user space.
  - Pinned memory with a cap is a documented parity deviation, because xnu has no NPT coherence hook.
  - A run past the cap returns HV_ERROR.
- **hvcheck,** derived from amdhv `tools/hvf-smoke`, is A1's exit (2) (§9 T2).
- **Bench runs** (T11, T12, T15) are rescaled to at most 5 minutes each (§9).

**Left open:** O19, O23, O24 and O25 (§11). None is answered by assumption.

**Sections changed:** the status block, §1 table, §3.2, §3.3, §4.1, §4.3, §4.4, §4.6, §4.7, §4.8, §4.10, §5, §6,
§8, §9 and §11.

**M1a (2026-12-13): the PR-stage answers.**
- Evidence: the [PR-stage RE](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045682) (same builds as above), the [license-auditor pass](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676045414) and the Architect's
  decisions D1–D5 in the [PR handoff](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676061178).
- Answered:
  - **O11** (§3.2, §11): `_sysctlbyname` is in com.apple.kpi.libkern, as an alias of `_kernel_sysctlbyname`.
  - **O20** (§4.4, §4.7, §8): xnu never calls `memory_pressure` on x86.
  - **O21** (§4.3): the `hv_vm_map` check order a–g. A copyin fault and size 0 are HV_ERROR; no alignment error
    exists, because arguments are rounded to pages.
  - **O22** (§4.8, §4.10): `handle_irq` checks no host vector, and the SVM obligations follow from it. It also
    corrects O4's "per-vector check", which is the guest counter-overflow check.
  - `_hv_support_available` is in no KPI set, so §3.2 stands (O24 keeps the kclink probe).
- Decisions:
  - **D1:** the `machdep.ryzentosh` sysctl parents are owned by the main kext's `RyzentoshCPUSysctl` service, which
    the PlugIns find at run time (N1, ADR-0002 item 23). AppleHV's sysctls stay under `kern.hv` (§4.11). Where
    T14's read-only diagnostic sysctl lives isn't decided; if it goes under `machdep.ryzentosh.cpu`, D1 applies.
  - **D2:** `EFER.SVME` and `VM_HSAVE_PA` are read before every VMRUN and written only when they differ; T15
    measures the cost (§4.6).
  - **D3:** T11 and T12 are rescaled to at most 5 minutes (§9, already in this revision).
  - **D4:** 2 MiB pinning is decided at M2, under two hard constraints: the exit-48 contract stays exact, and every
    wired page counts against the cap (§4.7, §8).
  - **D5 (open, M2):** the cap stands; pressure-monitor eviction is a follow-up, not A1. M1a preferred charging
    xnu's own user-wire limits; ruling 7 (M1b, below) reopened that (§4.7, §11 O19).
- §4.3: HV_FAULT is no longer described as the code for every copyin fault.
- §6: the audit's verdict and conditions are recorded: the header form, a PROVENANCE row per file,
  `third_party/amdhv/LICENSE`, numbers only from the Apple-derived tables, and `tools/hvf-smoke`. §3.3's condition 1
  now points there.
- New open item: **O25.**
- Nothing from amdhv is copied in M1a.

**M1b (2026-12-13): the PlugIn skeleton, the Architect's [rulings](https://github.com/ownback/Ryzentosh-CPU/pull/14#issuecomment-7676485738) on M1a applied.**
- **Code.** `RyzentoshCPUHV` (`src/hv/`, bundle `com.ryzentosh.cpu.hv`) with the pure logic of `src/model/Hv*`:
  the §4.2 probe gates, §4.2's start order (`hvStart`), the §3.2 publish (`hvPublishSupport`) and the trap check
  (`hvCheckTrap`). The personality is §4.1's: IOResources, `IOResourceMatch` "IOKit", category "AppleHV",
  `IOProbeScore` 1000. `make symbols` compares it with the KDK's AppleHV, which has the same provider and match keys
  and no `IOProbeScore`. Nothing from amdhv is copied in M1.
- **Rulings applied:**
  1. The unwind stops at the task table (§4.2).
  2. SVMDIS is the gate, LOCK only names the reason; VmcbClean, leaf 8000_000A and a readable VM_CR are gates.
  3. NULL targets: task traps 1, 4 and 12 answer HV_NO_DEVICE (A0). The O25 rows refuse with a provisional code
     until the RE answers O25: the other task traps (except 0) HV_NO_DEVICE, every thread trap HV_ERROR. Amended at
     M2a (reviewer F1): thread trap 13 answers HV_NO_DEVICE, as the O13 addendum records for a non-APIC vCPU.
  4. The kmod stop routine is a runtime gate (`RCPU_UNLOAD_GATE`, §4.2); `terminate()`/`requestTerminate()` refuse
     once the task table is registered. `RCPU_REFUSE_UNLOAD` is unchanged for the main kext and PM.
  5. `start()` ends at "registered, publish scheduled"; the publish runs from a thread call (§3.2, condition 1).
  6. A thread-table failure schedules nothing, logs one fault line and sets `HVSupportReason` to `thread-traps`.
     The reason is `hvStartStepString`'s, not a new publish reason (the five publish reasons stay §3.2.2's).
  7. D5 is open until M2 (§4.7, O19).
  8. The match category is covered by the plist check (`tools/kext/check_hv_plist.py`).
- **Builds** (never a boot-arg; INTERFACES.md "Build variants"). The production build registers everything and never
  publishes: no VM can be created before M2, so `kern.hv_support` stays 0. `make hv-publish` publishes (T1);
  `make hv-t16a-shape`, `hv-t16b-bounds` and `hv-t16c-guard` are T16 (a)–(c).
- **The link proof (O24, first part).** On the bench (25G241), `make kclink` links the HV PlugIn in the full pass and
  alone (hv-alone), every import resolved and none to 0. The `hv_*` imports, all nonzero: `hv_set_traps`,
  `hv_set_callbacks`, `hv_release_callbacks`, and in the publish builds `hv_get_support`. kpi.private therefore links
  for a non-Apple kext. Not covered yet: the sandbox library of §4.1, which M1 neither declares nor imports (it comes
  with M2's `vm_create` policy, §4.12, and its kclink proof then), and whether OpenCore resolves a kernel external
  that is in no KPI set (`_hv_support_available`), which wasn't probed: §3.2's decode stands.
- **What `start()` publishes at M1:** the callbacks (dispatch, preempt, thread_destroy, task_destroy and
  volatile_state do nothing, since M1 never sets a target; suspend and resume keep the clock commpage; memory_pressure
  NULL); the clock commpage (§4.11, generation 1); `kern.hv`, `kern.hv.clock.tsc_base`, `.tsc_clock_last` and
  `.generation`; the properties `HVBuild`, `HVSupportPublished`, `HVSupportReason` (and `HVSupportOrdered` after a
  publish); the 14 task and 14 thread stub traps.
- **Expected-missing at the M1 boot, until M2:**
  - `kern.hv.vmx_mitigations` and `kern.hv.vmx_supported_mitigations` (§4.13: bit A needs the microcode check on
    every CPU in §4.6's rendezvous, and the bits mean nothing before the run path exists);
  - VM creation: task trap 0 answers HV_ERROR, as AppleHV does on this CPU today, so every other trap refuses;
  - the client policy (§4.12), the commpage mapping into a VM task, the VM and vCPU registries' contents, the
    per-VM callback work and AppleHV's kdebug codes (§4.1);
  - `kern.hv_support: 1` in the production build (only `hv-publish` sets it), and T16's T2 lifecycle subset.

Models: the A1 plan by the Architect (claude-opus-5-5/xhigh); this revision's text by the Developer
(claude-opus-5-5/high). Not yet reviewed.

**M2a (2026-12-13): the M1 review's non-blocking findings F1–F7.**
- F1: thread trap 13 with no vCPU answers HV_NO_DEVICE (O13), pinned in `test_hvtraps.cpp`.
- F2: `vm_create`'s client policy (§4.12) is M2 work: it needs `proc_sdk` and the sandbox library, which isn't
  declared or kclink-proven yet (O24). M2a writes its failing host tests; until M2b, task trap 0 answers HV_ERROR to
  every caller, as AppleHV does on this CPU.
- F3: a publishing HV PlugIn can't be built under the production version (INTERFACES.md "Build variants").
- F4: the unload gate is an `HvTrapsGate` asked through the host-tested `hvUnloadAllowed` (§4.2).
- F5: TESTPLAN notes that the B1 sysctl rows need the main kext.
- F6: §4.2's gate list follows `HvProbe.h` (ext-leaves, vm-cr-unreadable; VmcbClean unconditional); O26 records the
  mitigation default against the bench baseline.
- F7: `start()` runs once per boot (`hvStartOnce`): after a failure `probe()` declines, nothing is retried and the
  fault line is logged once.
- Tests first for the M2 core (criteria 4-6): the interfaces in `src/model/Hv{ClientPolicy,Limits,Msr,Pio,Map,
  GuestMem,Exit,Xcr0,SvmEnable,Tpr}.h` with deliberately wrong stubs, and 77 host tests that fail until M2b. The
  vm_create order follows A0 Q3 and the RE note (HV_DENIED for `hv_disable` before the 64-bit check). The cap's value
  (O19) and the pin unit (4 KiB or 2 MiB) stay parameters; the memory tests run with both. Three tests derive from
  amdhv's (PROVENANCE.md); `third_party/amdhv/LICENSE` is the byte copy.
