# A0c: VZ / HVF user-side checks on the bench (25G241)

Status: answered Q1–Q6; open items marked **OPEN** or **PARTIAL**. Read-only RE on the bench Mac (macOS 26.7.1,
25G241, x86_64) plus the SDK headers. Follows `A0-applehv-hvf-abi.md`; nothing there is redone. No Apple bytes in
this repo; pseudocode is paraphrased. Addresses are unslid shared-cache VAs, with the offset from the image's
`__TEXT` base in brackets.

## Targets and evidence

| Id | Target | Build / UUID | Method |
|---|---|---|---|
| C1 | `Virtualization.framework/Versions/A/Virtualization` (dyld shared cache, `__TEXT` 0x7FFB198CE000) | 89082BDC-41D5-3A86-9709-5E65FC7475BB, minOS/SDK 26.7 | lldb static target (a dummy binary in `/tmp` that links VZ), `disassemble`, `image lookup`; `dyld_info -imports` |
| C2 | `Hypervisor.framework/Versions/A/Hypervisor` (cache, `__TEXT` 0x7FFB13DF5000) | E6A1094A-19F0-34FE-A55D-F5217B3A89D1 (= A0 E4) | lldb static disassembly of all of `__text` + `__stubs`; `dyld_info -imports -linked_dylibs` |
| C3 | `Virtualization.framework/.../XPCServices/com.apple.Virtualization.VirtualMachine.xpc` x86_64 slice | 194120BA-64DC-37F8-8F0F-5649E174796B (= A0 E5) | `codesign -d --entitlements - --arch x86_64` (full); `llvm-objdump -d` on the Dell copy (`temp/cpu-re/vz/`) |
| C4 | `dyld_shared_cache_x86_64h` + `.01`–`.06` + `.map` (Preboot cryptex) | 25G241 | Python scan of the raw files for exact C strings; file offset -> VA via each subcache's mapping table -> image via the `.map` `__TEXT` ranges |
| C5 | On-disk binaries in `/usr/{libexec,sbin,bin}`, `/System/Library/{Frameworks,PrivateFrameworks,CoreServices}`, `/System/Applications`, `/Applications` | 25G241 | `grep -rlsa` for `kern.hv_support`, `com.apple.private.hypervisor`, `AppleHVClient` |
| C6 | Live registry and kext state | 25G241 | `ioreg -l -w0 -c AppleHV`, `kmutil showloaded --list-only [--collection boot/sys/aux]`, `kextstat`, `sysctl kern.hv_*` |
| C7 | CLT SDK headers `MacOSX26.5.sdk` (Hypervisor.framework, Virtualization.framework `VZError.h`, `VZVirtualMachine.h`) | SDK 26.5 (no 26.7 SDK on the bench) | read |
| C8 | `Virtualization.framework/Resources/Localizable.loctable` (en) | 25G241 | `plutil` + key search |
| C9 | KDK `AppleHV.kext` (A0 E1) and KDK `kernel` (A0 E2) | 3D8ED9BA-2C51-3C31-921B-674CA3C940C1 / 1291D44A-... | `strings` only (no AppleHV analysis here) |

Tooling notes: `dyld_info -disassemble` and `-objc` die with SIGBUS (rc 138) on the Virtualization image; lldb with a
static target reads cache images fine. lldb labels every cache stub with one wrong symbol name. Stub targets were
resolved like this: Hypervisor's 14 stubs are in alphabetical import order (checked against argument patterns, e.g.
`malloc_type_malloc(0x1000, typeid)`, `SecTaskCreateFromSelf(NULL)`). In VZ, the `kern.hv_support` call is a
5-argument `(name, &int, &len=4, NULL, 0)` call and `sysctlbyname` is VZ's only sysctl-family import (C1).

## Q1. Who checks `kern.hv_support`

**`+[VZVirtualMachine isSupported]`** (C1, 0x7ffb199cc950 [+0xFE950]):
```
int v = 0; size_t len = 4;
return sysctlbyname("kern.hv_support", &v, &len, NULL, 0) == 0 && v != 0;
```
No `hv_capability`, no trap, no XPC round trip. The SDK header says that when virtualization is unavailable "no
VZVirtualMachineConfiguration will validate" (C7, `VZVirtualMachine.h:119`).

**`-[VZVirtualMachineConfiguration validateWithError:]`** (C1, 0x7ffb19997de0 [+0xC9DE0]), first steps:
```
ents = VzCore::VirtualizationEntitlements::from_current_process()   // cached OptionSet, SecTask-based
if !(ents & bit0) && ![self <selector, unresolved>]  -> error (localized string; very likely
                                                        "...doesn't have com.apple.security.virtualization entitlement", C8)
same sysctlbyname("kern.hv_support") as above
if sysctl failed || v == 0 -> populate_virtualization_support_error_if_needed(0, outError); return NO
... then device/platform validation
```
- `populate_virtualization_support_error_if_needed(const Base::VirtualizationHardwareSupportError&, NSError**)`
  (0x7ffb198d2e50 [+0x4E50]): value 0 or 1 -> `Vz::make_error(2 = VZErrorInvalidVirtualMachineConfiguration,
  localized string)`; other values -> no error. The x86 validate path always passes 0. **PARTIAL:** the two string
  keys were not read (CFString VA not readable statically). The en loctable has exactly "Virtualization is not
  available on this hardware." and "Nested virtualization is not available on this hardware." (C8), so value 0 is
  very likely the first one.
- `entitlements_from_task<SecTask>` (0x7ffb19a91940 [+0x1C3940]) reads, in order: `com.apple.private.virtualization`
  (sets 3), `com.apple.security.virtualization`, `com.apple.vm.networking`,
  `com.apple.private.ggdsw.GPUProcessProtectedContent`, `com.apple.private.virtualization.security-research`,
  `com.apple.private.virtualization.private-vsock`, ... **PARTIAL:** exact bit per key not mapped.
- `kern.hv_support` has exactly two xrefs in VZ (0x7ffb19997e28 validate, 0x7ffb199cc967 isSupported). The check runs
  **in the client app's process** (VZ framework). The VZ XPC binary has no `kern.hv_support` string (C3); its sandbox
  profile `com.apple.Virtualization.VirtualMachine.sb` allows reading it (sysctl-read list, around line 226).
- VZ framework imports no `hv_*` symbols; all HVF calls happen in the XPC (C1 imports, A0 Q7).

**Images that reference `kern.hv_support`** (exact C string):

| Where | Image | Use |
|---|---|---|
| cache `.03` 0x7ffb19ab2aec | Virtualization.framework | isSupported + validateWithError (above) |
| cache `.01` 0x7ff91240d199 | PrivateFrameworks/Install.framework/Frameworks/DistributionKit.framework | not analysed: installer framework, not a boot reader (Open 3) |
| on disk | `/usr/libexec/remoted` | reader at boot, closed (Open 3) |
| on disk | VZ XPC `.sb` sandbox profile | sysctl-read allow |

Hypervisor.framework: no string, no sysctl import (C2, as A0 found). Live values on the bench: `kern.hv_support: 0`,
`kern.hv_vmm_present: 0`, `kern.hv_disable: 0` (C6).

## Q2. Entitlements

VZ XPC x86_64 slice, full key list (31 keys; all `Bool true` unless noted) (C3): `adi-client` (string),
`com.apple.ane.iokit-user-access`, `com.apple.aned.private.adapterWeight.allow`, `com.apple.aned.private.allow`,
`com.apple.developer.kernel.increased-memory-limit`, `com.apple.private.AppleVirtualPlatformIdentity`,
`com.apple.private.FairPlayIOKitUserClient.Virtual.access`, `com.apple.private.PCIPassthrough.access`,
`com.apple.private.amber.client`, `com.apple.private.ane.privileged-vm-client`, `com.apple.private.apfs.no-padding`,
`com.apple.private.biometrickit.allow-match`, `com.apple.private.fpsd.client`,
`com.apple.private.ggdsw.GPUProcessProtectedContent`, **`com.apple.private.hypervisor`**, `com.apple.private.proreshw`,
`com.apple.private.security.message-filter`, `com.apple.private.system-keychain`,
`com.apple.private.tcc.check-allow-on-responsible-process` (array), `com.apple.private.vfs.open-by-id`,
`com.apple.private.virtualization`, `com.apple.private.virtualization.linux-gpu-support`,
`com.apple.private.virtualization.plugin-loader`, `com.apple.private.xpc.domain-extension`,
`com.apple.security.hardened-process`, `com.apple.security.hardened-process.no-guard-objects`,
**`com.apple.security.hypervisor`**, `com.apple.usb.hostcontrollerinterface`, **`com.apple.vm.networking`**,
`keychain-access-groups` (array), `lskdd-client` (string). Signed platform binary, no team ID, runtime 26.7.0.

| Entitlement | In VZ XPC | Checked by x86 AppleHV `vm_create` (A0 Q3) |
|---|---|---|
| `com.apple.security.hypervisor` | yes | yes (the only one for SDK > 10.15) -> **VZ passes the policy** |
| `com.apple.private.hypervisor` | yes | no: string absent from AppleHV and the kernel (C9) |
| `com.apple.vm.hypervisor` / `.device-access` | no | only for SDK <= 10.15 |
| `com.apple.vm.networking` | yes | only for SDK <= 10.15 |

String `com.apple.private.hypervisor`: **0 hits in the whole shared cache** (C4). On disk (C5): the VZ XPC (its
entitlement blob only) and `AppleVirtualPlatform.framework/.../AppleVirtualPlatformIdentityService.xpc` (string in
code, not its own entitlement; purpose **OPEN**). `com.apple.security.hypervisor` in the cache: only
`AppSandbox.framework` (C4). This settles A0 open question 1: A0's partial dump stopped before the
`security.hypervisor` key.

## Q3. AppleHV user client

- No image in the shared cache contains the string `AppleHV` at all (C4). The VZ XPC has no `AppleHV` string (C3).
  The on-disk scan found no `AppleHVClient` (C5).
- Hypervisor.framework links only Security, CoreFoundation, Foundation, libobjc, libc++, libSystem; **no IOKit**.
  Imports (18): CFEqual, CFRelease, SecTaskCopySigningIdentifier, SecTaskCreateFromSelf, `_NSConcreteGlobalBlock`,
  `__CFConstantStringClassReference`, bzero, dispatch_once, dyld_program_sdk_at_least, free,
  mach_make_memory_entry_64, mach_port_deallocate, mach_task_self_, mach_vm_deallocate, mach_vm_map,
  malloc_type_malloc, memcpy, vm_page_mask (C2).
- VZ framework uses IOKit only for IOHIDSystem, IOHIDDevice, IOUSBHost*/IOUSBHostPassthrough and AppleTrafficMesh
  (C1). The VZ XPC's IOKit class strings are USB, IOPCIDevice, IOAESAccelerator, AppleVirtualPlatformHostKeyData and
  similar (C3).
- `ioreg -c AppleHV` (C6): `AppleHV` under IOResources: `IOClass`/`IOMatchCategory` = AppleHV,
  `IOProviderClass` = IOResources, `IOResourceMatch` = IOKit, `IOProbeScore` = 0, `IOUserClientClass` = AppleHVClient,
  `CFBundleIdentifier(Kernel)` and `IOPersonalityPublisher` = com.apple.driver.AppleHV. Registered/matched/active, no
  child user clients.
- Conclusion: the x86 user/kernel interface is only the machdep traps (A0). Nothing on 25G241 opens the AppleHV
  service. The `AppleHVClient` personality key has no user-space client.

## Q4. SDK facts (C7, MacOSX26.5.sdk Hypervisor headers)

- `err_sub_hypervisor = err_sub(0xba5)`, `err_common_hypervisor = err_local | err_sub_hypervisor`.

| Code | Name |
|---|---|
| 0 | HV_SUCCESS |
| 0xfae94001 | HV_ERROR |
| 0xfae94002 | HV_BUSY |
| 0xfae94003 | HV_BAD_ARGUMENT |
| 0xfae94005 | HV_NO_RESOURCES (no 0x04) |
| 0xfae94006 | HV_NO_DEVICE |
| 0xfae94007 | HV_DENIED |
| **0xfae94008** | **HV_FAULT** (closes A0 open question 4) |
| 0xfae9400f | HV_UNSUPPORTED |

- `hv_vm_options_t`: HV_VM_DEFAULT 0, HV_VM_SPECIFY_MITIGATIONS 1<<0, HV_VM_MITIGATION_A..D_ENABLE 1<<1..1<<4,
  HV_VM_MITIGATION_E_ENABLE 1<<6, HV_VM_ACCEL_APIC 1<<10. The `hv_vm_create` doc comment still says "flags RESERVED".
- `hv_vcpu_options_t`: HV_VCPU_DEFAULT 0, HV_VCPU_ACCEL_RDPMC 1<<0, HV_VCPU_TSC_RELATIVE 1<<1.
- `hv_capability_t`: HV_CAP_VCPUMAX 0, HV_CAP_ADDRSPACEMAX 1. Memory flags READ/WRITE/EXEC/UEXEC 1..8 and
  MAXPROT(_READ/_WRITE/_EXEC/_UEXEC) 1<<4..1<<8. MSR flags NONE/READ 1/WRITE 2.
- `HV_DEADLINE_FOREVER = (~0ull)` (`__HV_11_0`). `hv_vcpu_run` comment: "Use hv_vcpu_run_until(...,
  HV_DEADLINE_FOREVER) for an alternative that does not block on transparently handled VMEXITs".
- `hv_vmx_capability_t`: PINBASED 0, PROCBASED 1, PROCBASED2 2, ENTRY 3, EXIT 4, BASIC 5, TRUE_PINBASED 6,
  TRUE_PROCBASED 7, TRUE_ENTRY 8, TRUE_EXIT 9, MISC 10, CR0_FIXED0 11, CR0_FIXED1 12, CR4_FIXED0 13, CR4_FIXED1 14,
  VMCS_ENUM 15, EPT_VPID_CAP 16, PREEMPTION_TIMER 32.
- `hv_vmx_msr_info_t` (for `hv_vmx_get_msr_info`): ARCH_CAPABILITIES 0, PERF_CAPABILITIES 1, VALID PERFEVNTSEL 2,
  FIXED_CTR_CTRL 3, PERF_GLOBAL_CTRL 4, PERF_GLOBAL_STATUS 5, DEBUGCTL 6, SPEC_CTRL 7, NEED SPEC_CTRL 8.
- Exit-info kinds: VMX 1, INIT_AP 2, STARTUP_AP 3, IOAPIC_EOI 4, INJECT_EXCP 5, SMI 6, APIC_ACCESS_READ 7.
- **No header mentions `kern.hv_support`, sysctl or entitlements** (grep over all 22 headers). The only availability
  guidance is the per-function `__HV_10_10/10_15/11_0/12_0` macros. The "check `kern.hv_support`" guidance is not in
  this SDK (it is in Apple's online docs, not verified here).

## Q5. Where AppleHV lives (C6)

`com.apple.driver.AppleHV (1)`, UUID 3D8ED9BA-2C51-3C31-921B-674CA3C940C1 (matches A0 E1), load tag **128**, address
0xffffff7f94aad000, size 0x13724, deps `<46 9 8 7 6 3 1>`. It shows up in `--collection sys` and not in boot or aux,
so it lives in the **System KC**. It is loaded now. Info.plist `OSBundleLibraries`: kpi.mach/libkern/bsd/iokit/
unsupported/private 14.0.0 and `com.apple.security.sandbox` 300.0.

## Q6. Framework-side path of `hv_vm_create` / `hv_vcpu_create` (C2, C3)

- `hv_vm_create` (0x7ffb13df59d0 [+0x9D0]) tail-jumps to `hv_vmx_vm_create` (0x7ffb13df6f60 [+0x1F60]):
  `malloc_type_malloc(0x1000)` for the vCPU table (NULL -> **HV_NO_RESOURCES**), then task trap 0
  `{flags, &vcpu_interface_info}`. On any non-zero result it frees the table and **returns the kernel's code
  unchanged** (HV_ERROR, HV_DENIED, HV_FAULT pass through). On success it caches rw/ro/commpage pointers from
  info+0x100/0x108/0x110. **No framework-side checks before the trap**: no SDK check, no SecTask, no sysctl.
- `hv_vcpu_create` (0x7ffb13df5c20 [+0xC20]): task trap 12; **any non-zero kernel result -> HV_ERROR** (the code is
  collapsed). Then the user-side `hv_vmx_vcpu_create`; if that fails, thread trap 5 (destroy), then HV_ERROR.
- The only SecTask/`dyld_program_sdk_at_least` user is `__fixup_capability_block_invoke` (0x7ffb13df7570 [+0x2570]),
  run once from `hv_vmx_read_capability`: signing ID == a constant CFString (A0: `com.docker`) and not
  `dyld_program_sdk_at_least({macOS, 11.0})` -> `fixup_needed = 1`.
- VZ XPC (C3, call at 0x10025a833): `hv_vm_create(0)`. On non-zero it does not keep `eax` and builds a generic error
  object, so **VZ does not distinguish HV_ERROR from HV_DENIED**. **PARTIAL:** the text/code of that error is
  unresolved.

## What this means for the AMD backend (facts only; design is the architect's)

1. HVF clients (QEMU-style) reach the kernel with no user-side gate. VZ clients are gated twice in their own process
   on `kern.hv_support != 0` (isSupported, validateWithError). It is 0 on the bench, so every VZ config fails
   validation with VZErrorInvalidVirtualMachineConfiguration before the XPC starts.
2. There is no IOKit/AppleHVClient path to emulate. The traps are the whole ABI.
3. Entitlement policy: the VZ XPC carries `com.apple.security.hypervisor`, the only key x86 AppleHV checks for modern
   SDKs. `com.apple.private.hypervisor` is unused on x86.

## Open

1. String keys passed by `populate_virtualization_support_error_if_needed` (value 0 vs 1) and the selector in the
   validate entitlement branch (PARTIAL; needs a live process or a cache extractor).
2. Bit mapping of `VirtualizationEntitlements` (PARTIAL).
3. Why DistributionKit, `remoted` and AppleVirtualPlatformIdentity reference `kern.hv_support` /
   `com.apple.private.hypervisor`:
   - `remoted`: **CLOSED** (2026-12-07, Lead, disassembly of its 25G241 x86_64 slice, copied from the bench). It is a
     LaunchDaemon with KeepAlive true and ProcessType Interactive (`com.apple.remoted.plist`).
     `sysctlbyname("kern.hv_support")` at 0x10003c3fb, in the function at 0x10003c3de, runs in a block (literal at
     0x1000645d0) passed to `dispatch_once` (stub 0x10004e639), so it reads once per process. It caches `value != 0`,
     ORed with a second check at 0x10003a68d, in the flag at 0x10006e340, which gates the log line "initializing
     virtualmachine device" and that device's setup. Outside a VM guest that line means it read 1. It is the first
     reader at boot ([ADR-0004 §3.2.1](../decisions/ADR-0004-hvf-svm-backend.md)).
   - DistributionKit: not analysed. It is an installer framework, not a boot reader.
   - AppleVirtualPlatformIdentity and `com.apple.private.hypervisor`: still OPEN, and irrelevant to the backend (the
     entitlement is unused on x86, see above).
4. VZ XPC error built on `hv_vm_create` failure (PARTIAL).

## Bench sessions (UTC)

2026-12-07 19:35:35Z – 19:46:55Z (ssh, read-only; `/tmp/a0c` created and removed). SDK headers and nothing else were
copied to `~/Projects/Ryzentosh/temp/cpu-re/a0c/sdk-hv/` (gitignored).

2026-12-07 20:02Z – 20:22Z (Lead, ssh, read-only): `ioreg`, `log` and `nm` reads. `/usr/libexec/remoted` and the KDK's
IOPCIFamily binary were copied to the control plane's gitignored `temp/cpu-re/`; `/tmp` cleaned.
