# Prior art: AMDVirt and amdhv (AMD-V backends for Hypervisor.framework)

> **Provenance of this note.** It is a read-only survey by a worker (claude-opus-5-5/high) for ADR-0004, written
> 2026-12-07 for the CPU Lead. No code from either repo is in this repository, and nothing was built or run. The Lead
> re-checked the citations that ADR-0004 relies on: registration, the `kern.hv_support` decode and its repeated
> store, trap coverage, TSC, pinning, the forced intercepts, the AMDVirt crutches, the entitlement checks, and the VZ
> trap log. The rest is as the worker reported it. Both repos are MIT. Copying anything needs a license-auditor pass
> and PROVENANCE rows first (`licensing.md`). The 25G241 facts this survey left open are now answered in ADR-0004
> §3.2 and §4.3: the bytes of `hv_get_support`, the writers of `hv_support_available`, and VZ's imports.

Read-only study, 2026-12-07. Repos under `~/Projects/Ryzentosh/repositories/`:

- **AMDVirt** (liamhnam) at `84c6a49`
- **amdhv** (nofendian17) at `627b9f1`
- **RyzenHV** (`ryzen-hypervisor.framework`, OverlordDev) at `99627c6`, the baseline. It is used only to say what each repo changed.

Citation form: `repo@commit:path:line`. Code paths:

- AMDVirt kext code is under `kext/Source/`.
- amdhv kext code is under `kext/Source/{core,svm,vmcs,policy,memory,arch}/`.
- "COMPAT" is short for `amdhv@627b9f1:docs/COMPATIBILITY_CHECKLIST.md`.

**Conventions**

- Trap and callback names follow A0 (`docs/LLMs/re/A0-applehv-hvf-abi.md`).
- **Code** marks what the source does. **Doc** marks what a README, CHANGELOG or doc page claims.
- **Inference** marks my own reading.
- Nothing was built or run. I used only grep, sed, diff and git log.
- All three clones are shallow, with a single commit each. There is no history to mine.

---

## 1. Provenance

### Licence and authorship
- **AMDVirt.** MIT. Holders are "Ho Hoang Nam" and "Illia Haidai" (`AMDVirt@84c6a49:LICENSE:3-4`). The single commit is by Ho Hoang Nam, dated 2026-11-12 (git log).
- **amdhv.** MIT. The only holder is "Illia Haidai" (`amdhv@627b9f1:LICENSE:3`). The single commit is by "Nullable" (nofendian17), dated 2026-12-06 (git log).
- **RyzenHV.** MIT, "Illia Haidai" (`RyzenHV@99627c6:LICENSE:3`). The single commit is dated 2026-11-06.
- **SPDX headers.** None in any of the three repos. I grepped `SPDX` across all files; the only hits were in docs, and none of them was a header.
- **Provenance files.** No per-file provenance notes and no PROVENANCE file in either repo. The README credits below are the only provenance statements.

### Stated derivation (Doc)
- **AMDVirt** credits OverlordDev's ryzen-hypervisor.framework for "the SVM core, VMX-on-SVM translation" (`AMDVirt@84c6a49:README.md:87`).
- **AMDVirt** says it removed the in-kernel client patcher, the userland shim, the DYLD stand-ins, the install scripts and the manager app (`AMDVirt@84c6a49:CHANGELOG.md:19-20`).
- **amdhv** calls itself a "simplified rewrite of the RyzenHV project: native mode only, no shim, no client patches" (`amdhv@627b9f1:README.md:8`).
- **amdhv** says "Ported from RyzenHV (MIT) — keep that copyright when redistributing" (`amdhv@627b9f1:README.md:224`).
- **amdhv** code comment: "unlike the RyzenHV project this was ported from" (`amdhv@627b9f1:kext/Source/core/Frontend.cpp:28-31`).
- **Neither repo mentions the other.** I grepped each repo for the other's name and found nothing.

### Measured similarity to RyzenHV (inference from my diff tooling)
Method:
- Lines were normalised: whitespace collapsed, and the class, macro and header-guard prefixes `RYZENHV_`, `AMDVIRT_` and `AMDHV_` were unified.
- `difflib.SequenceMatcher` ratios are given as "share of RyzenHV kept / share of the other file that is RyzenHV".

**AMDVirt vs RyzenHV**

| Similarity | Files |
|---|---|
| Near-identical (≥0.98 both ways) | `FpuState.hpp`, `HvSlots.hpp`, `Log.cpp`, `PhysMem.cpp`, `VMCB.hpp`, `VmxMap.hpp`, `Shared.h`; exactly 1.00 for `SVM.cpp`, `SvmRun.S`, `VmcsFields.def`, the user client `.cpp` |
| Extended | `HvFrontend.cpp` 1620→1884 lines (0.99/0.85); `Vm.cpp` 1235→1607 (0.99/0.76); `Vm.hpp` 0.98/0.82; `MsrMap.hpp` 0.97/0.85; `VmcsState.hpp` 0.99/0.93; `Npt.hpp` 0.99/0.96 |
| Remaining small files | Differ only in renames and header guards |

- **Removed by AMDVirt:** RyzenHV's `HvPatch.cpp`, `shim/`, the app and most scripts.
- **Added by AMDVirt:** `kext/Source/GuestRegions.hpp`, `tools/hvf-race-test/`, `tests/regions_test.cpp`.
- **Whole kext:** about 88 % of AMDVirt's normalised lines also occur in RyzenHV.

**amdhv vs RyzenHV**

| Similarity | Files |
|---|---|
| Identical | `HvSlots.hpp` 1.00, `VmcsFields.def` 1.00, `PhysMem.hpp` 1.00, `KernelDecls.hpp` 1.00 of RyzenHV |
| Edited | `SvmRun.S` 0.97/0.93, `VMCB.hpp` 0.95/0.90, `Log.hpp` 0.92, `FpuState.hpp` 0.89/0.77, `Npt.hpp` 0.97/0.77, `VmcsState.hpp` 0.95/0.71, `VmxMap.hpp` 0.92/0.80, `MsrMap.hpp` 0.94/0.51, `SVM.cpp` 0.82/0.59, `X86.hpp` 0.98/0.67 |
| Rewritten | `core/Frontend.cpp` vs `HvFrontend.cpp` 0.59/0.47 (57 % of RyzenHV's lines survive); `Vm.cpp` split into `Vm.cpp`/`VmRun.cpp`/`VmShared.cpp` (85 % of RyzenHV's lines survive, but only 52 % of amdhv's are RyzenHV); `UserClient.cpp` 0.28/0.92; `Shared.h` 0.61/0.56 |

- **Whole kext:** 56 % of amdhv's lines are RyzenHV's, and 74 % of RyzenHV's lines survive in amdhv.
- **New in amdhv:** `arch/ApicMmio.hpp`, `arch/ApicState.hpp`, `core/HvIonAbi.hpp`, `core/HvKextAbi.hpp`, `core/HypervisorApi.hpp`, `memory/SpacePool.hpp`, `policy/{RunDeadline,SleepPolicy,TlbPolicy,VmTargetPolicy}.hpp`, `svm/{Asid,CleanBits,HvSupportDecode,TscOffset}.hpp`, `vmcs/VmcsCaps.hpp`, plus 23 host tests.

### Independence (inference)
- I took the 589 normalised lines that occur in AMDVirt but not in RyzenHV. Only 11 of them occur in amdhv, and all 11 are trivial. Examples: the `kHvDenied` constant, an `hv_get_task_target` declaration, `uint32_t sc = 1`.
- Both trees also keep the same RyzenHV-era comment block above `registerTraps` (see §2).
- **Inference:** both repos are independent derivations of RyzenHV. Neither derives from the other.

### Packaging (Code)
- All three `Info.plist` files have the same shape (`AMDVirt@84c6a49:kext/Info.plist:21-38`; the same shape in amdhv):
  - `IOProviderClass` = `IOResources`, `IOResourceMatch` = `IOKit`.
  - `IOMatchCategory` = the kext's own class name.
  - `IOUserClientClass`.
- No `IOProbeScore`, and no personality that competes with or blocks AppleHV.
- `OSBundleLibraries` include `com.apple.kpi.private` and `com.apple.kpi.unsupported` 12.0.0.

---

## 2. Registration path

Both repos use the xnu HV KPI directly: `hv_set_traps`, `hv_set_callbacks` and the `hv_*_target` setters. Neither uses a Lilu patch, an OpenCore kernel patch, a shim or a client patch.

### AMDVirt (Code)

**`registerTraps()`** (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:1594-1631`) runs these steps in order:
1. `hv_release_traps(HV_THREAD_TRAP)`, then `hv_release_traps(HV_TASK_TRAP)` (:1601-1602).
2. `hv_set_traps(HV_TASK_TRAP, kTaskTable, kTraps)`. On failure it warns and returns false (:1603-1606).
3. `hv_set_traps(HV_THREAD_TRAP, …)`. On failure it releases the task table and returns false (:1607-1612).
4. `hv_release_callbacks()` (:1614), then `hv_set_callbacks(cb)`. On failure it releases both trap tables and returns false (:1623-1627).

The callback struct is filled at :1615-1622:

| Slot | Function |
|---|---|
| `dispatch`, `preempt`, `thread_destroy` | `cbNoopVcpu` |
| `suspend`, `resume` | `cbNoop` |
| `task_destroy` | `cbTaskDestroy` |
| `volatile_state` | `cbNoopVolatile` |

Other facts:
- `kTraps` = 16, not 14 (:1566-1571). See §4.
- **Comment and code disagree.** The comment says Apple's callbacks "are left alone: they are only called for tasks and threads that have a target, and AppleHV never set one" (:1596-1599). The code releases them at :1614.
- **`setMode`** (:1633-1661). Mode 0 unregisters, except that it refuses while `gLiveVms > 0` (:1636-1637). The message there is "the kernel calls the callbacks without a NULL check". Apple's tables are not put back. Modes 1 and 2 register; mode 2 makes the stubs answer success, for debugging (:63).
- **Start** (:1938-1975):
  - The frontend is **on by default** whenever `svm::activeOnAllUsable()` is true. `amdvirt_hv=0` turns it off (:1953-1957).
  - It also parses `amdvirt_tpr_shadow` and `amdvirt_entitlement`.
  - Stop is at :1977-1990.
- **Kext start** (`AMDVirt@84c6a49:kext/Source/AMDVirt.cpp:56-147`):
  - Kill switch `-amdvirtoff`.
  - Bisect aids `amdvirt_stage` and `amdvirt_slow` (the latter is an `IOSleep`).
  - SVM is switched on by default when all CPUs are usable; `amdvirt_enable_svm=0` disables it (:130-143). Then `hv::start` runs (:145).
  - A sleep/wake notifier calls `svm::suspend()`/`resume()` (:110-113, 161-184).
- **When `hv_set_traps` fails:** a warning, `registerTraps` returns false and the frontend stays off. There is no retry.

### amdhv (Code)

**`registerTraps()`** (`amdhv@627b9f1:kext/Source/core/Frontend.cpp:1922-1961`):
- Same release-then-set sequence as AMDVirt, including `hv_release_callbacks()` before `hv_set_callbacks`.
- It must be called with `gTargetLock` held.
- It carries the same contradictory "callbacks are left alone" comment (:1927-1930).

The callback struct:

| Slot | Function |
|---|---|
| `dispatch`, `preempt`, `thread_destroy`, `volatile_state` | no-ops |
| `suspend` | `cbHvSuspend`, which calls `svm::noteSuspend` |
| `resume` | `cbHvResume`, which calls `noteResume` (:1430-1440) |
| `task_destroy` | `cbTaskDestroy` |

Other facts:
- **Callback ABI.** The struct has 8 fields, defined in `amdhv@627b9f1:kext/Source/core/HvKextAbi.hpp:1-32`. The file cites xnu-11417.140.69 (macOS 15.8.3) and xnu-12377.121.6 as identical.
- **`setMode`**: :1970-1998.
- **Start** (:2116-2148):
  - The frontend is **opt-in**: boot-arg `amdhv_hv` is required (:2136).
  - It also parses `amdhv_tpr_shadow`, `amdhv_apic` and `amdhv_fpu_check`.
- **Stop** (:2153-2163) keeps the lock and the registration while live VMs exist.
- **Kext start** (`amdhv@627b9f1:kext/Source/core/AMDHV.cpp:46-107`):
  - Kill switch `-amdhv_off`.
  - SVM is **opt-in** with `amdhv_enable_svm=1` (:91-103). Then `hv::start` runs (:105).
  - The sleep handler (:128-159) handles `WillSleep`, `WillNotSleep` (which cancels the suspend) and `HasPoweredOn`.
  - Stop (:109-126) skips `disableAll` when live VMs exist.

### User-space components (Code/Doc)

**AMDVirt**
- **No shim.** Tools that use the raw IOUserClient path: `tools/amdvirt-info`, `amdvirt-guest-test`, `amdvirt-long-test`, `amdvirt-map-test`, `amdvirt-vmx-test`.
- Tools that use public HVF: `hvf-smoke`, `hvf-race-test`, `hvf-ro-map-test`.
- Scripts: `scripts/check-kext-symbols.sh`, `collect-debug.sh`, `gen-vmcs-fields.py`, `install-to-efi.sh`.
- AMDVirt still ships RyzenHV's full private IOUserClient VM API, with VmCreate, Map, Run and so on (`AMDVirt@84c6a49:include/AMDVirtShared.h:103-126`).
  - It is root-only by default.
  - `amdvirt_allow_users=1` lets the console user in (`AMDVirt@84c6a49:kext/Source/AMDVirtUserClient.cpp:24-40`).
  - The same file has a `TODO(security)` at :39.

**amdhv**
- Tools: `tools/amd-info`, `hvf-probe`, `hvf-smoke`.
- Scripts: `scripts/install-to-efi.sh` (edits config.plist and adds boot-args), `qemu-test.sh`, `sleep-test.sh`, `check-kext-symbols.sh`.
- The IOUserClient is reduced to GetInfo, ReadLog, SetLogLevel, GetStats, SelfTest and HvControl (`amdhv@627b9f1:include/AMDHVShared.h:50-65`; `kext/Source/core/UserClient.cpp:55-90`). State changes need admin.
- The docs say the `exit_*` helpers would need a "userspace interpose shim". That shim is out of scope and not shipped (`amdhv@627b9f1:CHANGELOG.md:270-271`; `docs/APIC_PENDING.md:68-73`).

### How AppleHV is kept off the traps
- **Code (both repos):** AppleHV's tables are released at runtime and replaced, as described above.
- **Not found in either repo:** a personality or `IOMatchCategory` claim against AppleHV, an OpenCore `Kernel→Block` entry, or a Lilu hook. I grepped for `AppleHV`, `Block`, `IOMatchCategory`, `IOProbeScore` and `Lilu`.
- **AMDVirt comment on load order.** "This kext starts before Apple's AppleHV (its kextstat index is lower), and AppleHV … may store 0 into hv_support_available" (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:1746-1750`). The registration comment (:1597) instead assumes AppleHV registered first. The two comments disagree.
- **Inference (from A0):** AppleHV's start calls `enable_callbacks` and then `enable_traps`.
  - If AppleHV starts after the kext, its `hv_set_traps` fails, because the kernel accepts one registration.
  - Per A0, `hv_set_callbacks` stores only when callbacks are not already enabled.
  - Neither repo handles or documents that case.

---

## 3. `kern.hv_support`

Both repos overwrite `hv_support_available` in place. They find its address by decoding `hv_get_support`'s machine code. They do not replace the OID.

### AMDVirt (Code)
- **`addressFromCode`** (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:1670-1681`):
  - Byte-compares `hv_get_support` against `55 48 89 e5 8b 05`, with `f[10]==0x5d` and `f[11]==0xc3`. That is `push rbp; mov rbp,rsp; mov eax,[rip+disp32]; pop rbp; ret`.
  - Returns `f + 10 + disp`.
  - Only this frame-pointer form is accepted.
- **Why it doesn't replace the OID.** The comment says "replacing the OID panicked the kernel" (:1664-1669).
- **`setSysctl`** (:1704-1744):
  1. Checks that the current value is 0 or 1.
  2. Checks that `sysctlbyname("kern.hv_support")` equals the value at the decoded address.
  3. Writes 1.
  4. Reads back through `hv_get_support()` and through the OID, and restores the old value if they mismatch.
- **Default and retry.** It runs by default; `amdvirt_hv_sysctl=0` disables it (:1963).
  - A `thread_call` re-checks every 5 s for 60 ticks (5 minutes) and writes 1 again if the value went back (:1746-1785).
  - The stated reason is that AppleHV may store 0 after the kext starts (:1747-1749).

### amdhv (Code)
- **`decodeSupportPtr()`** (`amdhv@627b9f1:kext/Source/svm/HvSupportDecode.hpp:1-43`):
  - Accepts the same frame form, and also the frameless form `8b 05 disp32 c3`.
  - Returns `f + mov_off + 6 + disp`.
  - It never dereferences the address.
  - It has a host test: `tests/hv_support_decode_test.cpp`.
- **`setSysctl`** (`amdhv@627b9f1:kext/Source/core/Frontend.cpp:2001-2111`):
  - The same checks as AMDVirt.
  - Plus a second witness before the write: `hv_get_support()` must equal the decoded int (:2089-2098).
- **When it runs:**
  - It is called once from start by default; `amdhv_hv_sysctl=0` skips it (:2144-2146).
  - There is no retry thread.
  - It only runs if the frontend is enabled (`amdhv_hv`).

### Baseline, for contrast (Code/Doc)
- RyzenHV already decodes `hv_get_support()` the same way, frame form only (`addressFromCode`, `RyzenHV@99627c6:kext/Source/HvFrontend.cpp:1459-1470`). It stores through `setSysctl`, with the same 0/1 and OID checks (:1483-1530).
  - The front end runs only with boot-arg `rhv_hv=1`, and the store only with `rhv_hv_sysctl=1`. Both are off by default (:1696-1704).
  - So option F's decode starts in RyzenHV.
- It releases AppleHV's registration before registering its own, the same sequence as both forks (:1388-1420; the comment is at :1390-1394).
- It shipped `scripts/hv-sysctl-daemon.sh`, a launchd daemon that runs `rhv-info hv sysctl 1`. Both forks dropped that daemon.
- These RyzenHV facts were added on 2026-12-07 after the Orchestrator's #15 verdict. The Lead checked them in the clone.

### Install docs
- **AMDVirt:** Kernel→Add only, "no boot-args", and it "does not depend on Lilu" (`AMDVirt@84c6a49:docs/INSTALL.md:27-41`).
- **amdhv:** boot-args `amdhv_enable_svm=1 amdhv_hv=1` (`amdhv@627b9f1:docs/INSTALL_TO_EFI.md:87-114`).
  - The example also contains `revcpu=1 vsmchbkp=0`, which the doc labels host-specific.
  - No kernel patches.

### Timing
- **Code:** both write from `IOService::start`, which runs when the `IOResources` match fires during kext load.
- **Inference:** per A0 (B5), xnu sets `hv_support_available` in `kernel_bootstrap_thread` before kexts load, so the kext's write is always later.
- **Not found:** anything that orders the write before the sysctl's first user-space readers. AMDVirt's 5-minute rewrite loop is its only mitigation.

---

## 4. Trap and feature coverage

### Trap tables (Code)
Both register 16 entries per table. Per A0, AppleHV registers 14.

**AMDVirt** (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:1566-1571`)
- **Task traps:**
  - Real: 0 `vm_create`, 1 `vm_destroy`, 4 `map`, 5 `unmap`, 6 `protect`, 7 `sync_tsc`, 12 `vcpu_create`, 13 `vcpu_interrupt`.
  - Logged stubs: 2/3 (space create/destroy), 8/9 (I/O notifiers), 10 (vm_request APIC/IOAPIC/ATPIC), 11 (`intr_msi`), 14, 15.
- **Thread traps:**
  - 0 and 1 both map to `tVcpuRun`. `run_until`'s deadline is "not honoured yet" (:1568).
  - Real: 2 `invalidate_tlb`, 3/4 managed MSR on/off, 5 `vcpu_destroy`, 7 `read_vmcs` slot, 10 `set_msr_access`, 11 (sync special registers), 12 (capability of a writable slot).
  - 9 `set_apic_address` returns success and does nothing (:1481-1485).
  - Stubs: 6 `set_addrspace`, 8 `set_shadow_access`, 13 (vcpua request), 14, 15.
- **Guards:**
  - Task traps after create go through `TG()`. Thread traps go through `VG()`, which checks against a live-VM registry and vCPU membership (:1534-1561).
  - The registry is `gLiveVms` (:137, 289, 354).

**amdhv** (`amdhv@627b9f1:kext/Source/core/Frontend.cpp:1852-1862`)
- Every trap from 0 to 13 is wired in both tables. 14 and 15 are logged stubs.
  - Thread 8 `set_shadow_access` and thread 9 `set_apic_address` are no-ops.
  - Thread 1 is a separate `tVcpuRunUntil` (:1381-1386).
- **Guards:**
  - Task traps re-resolve the target through `vmPin`, under `gTargetLock` (:244-258).
  - Thread traps take the thread target directly, with no membership guard. For example, `vcpuRun` casts `target` (:1022-1027).

### `vm_create` (Code)

**AMDVirt** (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:439-477`)
- Requires `com.apple.security.hypervisor` or `com.apple.vm.hypervisor` via `IOTaskHasEntitlement` (:449).
- `amdvirt_entitlement=0` turns the check off (:153, 447).
- `flags & 0x400` (`HV_VM_ACCEL_APIC`) returns `HV_UNSUPPORTED` (:462).

**amdhv** (`amdhv@627b9f1:kext/Source/core/Frontend.cpp:411-470`)
- Entitlement check via `IOCurrentTaskHasEntitlement`, with no switch (:417-430).
- `ACCEL_APIC` is refused unless `amdhv_apic=1` (:159, 2131).

### Capability words (Code)

**AMDVirt** uses a constant `kCaps[17]` (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:130-133`).

| Word | Value | Notes |
|---|---|---|
| pin-based | `0x3f00000016` | No preemption timer |
| proc-based | `0xf7d9fffe04006172` | TPR-shadow bit 21 is OR'd in unless the client is HyperKit (:413-416) |
| entry | `0xd3fb000011fb` | |
| exit | `0x3feffb00036dfb` | |
| misc | `0x40040` | |
| proc2 allowed-1 | `0x10ea` | EPT, RDTSCP, VPID, WBINVD exiting, unrestricted guest, INVPCID; no VMCS shadowing |
| EPT/VPID | `0xf0106114040` | Walk length 4, WB, 2 MiB pages, INVEPT, single and all context, INVVPID types |

**amdhv** derives the words in `amdhv@627b9f1:kext/Source/vmcs/VmcsCaps.hpp:85-222`.

| Word | Value | Notes |
|---|---|---|
| pin | must `0x16`, may `0x1f` | No preemption timer |
| proc | must `0x04006172`, plus a may-set | Bit 21 only with TPR shadow |
| proc2 | may bits 1, 3, 6, 7, 12 | VPID not offered |
| entry | {`0x11ff`, `0xd3ff`} | |
| exit | {`0x36dff`, `0x3fefff`} | |
| basic | `0x98100000000001` | |
| TRUE_ENTRY / TRUE_EXIT | `0xd3fb000011fb` / `0x3feffb00036dfb` | |
| misc | `0x40040` | |
| CR0 fixed0 / fixed1 | `0x20` / `0xffffffff` | |
| CR4 fixed1 | `0xffffff` | |
| VMCS_ENUM | `0x5c` | |
| EPT/VPID | bit 6 and bit 14 only | |

- `controlAllowed` in `vmcs/VmcsState.hpp` rejects stores of control bits that were not advertised.

### VMCS-on-VMCB translation (Code, inherited from RyzenHV in both)
- **Field mapping table:** `AMDVirt@84c6a49:kext/Source/VmxMap.hpp:75-171`. Field kinds:
  - `KIND_SHADOW`.
  - `KIND_VMCB`: segments, CR0/3/4, DR7, RSP/RIP/RFLAGS, SYSENTER, DEBUGCTL, PAT, TSC offset `0x2010`, exception bitmap `0x4004`→`interceptExc`, CR2, DR6, TPR→V_TPR.
  - `KIND_SEG_AR`, `KIND_EFER`, `KIND_READONLY`, `KIND_EXT_DR` (DR0–3).
- **Known gaps listed in the file:** CR0/CR4 read shadows, MSR and I/O bitmaps, VPID, posted interrupts.
- **AMDVirt's `applyControls`:** `kext/Source/VmcsState.hpp:244-317`.

### VZ needs, item by item
VZ's trap usage as amdhv observed it (Doc, `amdhv@627b9f1:docs/CAPABILITIES.md:40-60`):
- task 12 `vcpu_create`
- thread 1 `run_until` with `HV_DEADLINE_FOREVER`
- thread 7 `read_vmcs`
- task 13 `vcpu_interrupt`

The doc says VZ issues no in-kernel APIC, IOAPIC, PIO-notifier or address-space call.

| VZ need | AMDVirt | amdhv |
|---|---|---|
| a. `vm_create` + entitlement | Yes, switchable (:449) | Yes, always (:417) |
| b. map/unmap/protect | Yes; `space` must be 0 (`HvFrontend.cpp:1458-1467`) | Yes, plus up to 64 spaces (`core/VmShared.cpp:420-460`, `memory/SpacePool.hpp`) |
| c. `vcpu_create`/`destroy` | Yes | Yes |
| d. `run_until` deadline | Ignored; 0 and 1 map to the same run | `~0`→none, `0`→1 (:1381-1386); `stopTime = min(slice, deadline)` (`policy/RunDeadline.hpp:26-32`); an expired deadline returns VMX reason 52 without entering the guest (`core/VmRun.cpp:121-131, 207-212`); 10 ms slice (`VmRun.cpp:27`) |
| e. `vcpu_interrupt` / kick | `fKick` + `mp_cpus_call(1<<cpu, NOSYNC)`, 64-CPU limit (`kext/Source/Vm.cpp:1126-1133`) | Same pattern, with an in-flight flag (`core/Vm.cpp:506-533`) |
| f. `read_vmcs` exit fields | Yes (thread 7) | Yes (thread 7) |
| g. Event injection 0x4016 | Yes, with requeue | Yes; also feeds pending in-kernel APIC vectors into 0x4016 when the slot is free (`Frontend.cpp` ~1270-1294) |
| h. NMI-window exiting | Not supported ("Known gaps", `VmcsState.hpp:11-12`) | Answered right away in the frontend (`Frontend.cpp:1240-1263`) |
| i. CPUID fix-ups | Hides AMD-only bits for every non-HyperKit client: 0x80000001 ECX and 0x80000008 EBX (IBPB family). Comment: VZ on macOS 15.1 passed IBPB through and the Linux guest panicked in `write_ibpb()` (`HvFrontend.cpp:1072-1091`) | Masks PKU/OSPKE in leaf 7 for all clients (`Frontend.cpp:1037-1038`) |
| j. TSC relative/absolute | Applied (see §5) | Applied (see §5) |

**Other surface (amdhv only, Code)**
- **PIO notifiers.** Traps 8/9 use xnu `hv_io_notifier_grp_*` (`core/HvIonAbi.hpp`).
  - An OUT exit fires the notifier and steps RIP (`core/VmRun.cpp` ~385-398).
  - An IN exit goes to the client.
- **MSI and the in-kernel APIC.** These are opt-in.
  - Trap 11 `tLapicMsi` and trap 10 `tIntCtl` ops 0x6a–0x7a are decoded in `arch/ApicState.hpp`.
  - LAPIC and IOAPIC MMIO are emulated on NPF, using DecodeAssists or the guest's instruction bytes (`VmRun.cpp:431-555`).
  - ICR INIT/SIPI and EOI are published through exitinfo in the ro page.
- **No APIC timer.**
  - `set_apic_bus_freq` is a no-op (COMPAT:177).
  - ApicState only stores the timer registers (`arch/ApicState.hpp:35-37`).
  - `inject_extint`, `apic_read`/`write`, LSC, ctrl and `trigger_lvt` are no-ops (`Frontend.cpp:1800-1826`; `docs/APIC_PENDING.md:58-60`).

**AMDVirt has none of the following:** address spaces, PIO notifiers, MSI, APIC or deadlines.

---

## 5. TSC

### AMDVirt (Code)
- **`tVmSyncTsc`** (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:818-835`): sets offset = requested TSC − `rdtsc` and writes it to every vCPU's field `0x2010`.
- **Per-vCPU TSC values from the shared RW page** (:1189-1213), applied when flags `0x100` is set:
  - If the absolute value at `rw+0xc68` is nonzero, offset = abs − `rdtsc`.
  - Otherwise offset = rel (`rw+0xc78`) + commpage[1] − commpage[0].
- The comment there reads the framework's layout "from its disassembly" on macOS 15.1. It says VZ uses the relative form with one value for all vCPUs, and that ignoring it gave Linux "TSC warped randomly between CPUs" (:1189-1196).
- A guest `WRMSR TSC` becomes a new offset. `RDMSR TSC` is native (`kext/Source/Vm.cpp` ~1402-1428, ~1594-1604).
- The TSC commpage is set to seq=1 and zeros (`HvFrontend.cpp:380-384`).
- **Not found** (searched `sleep|suspend|resume|scal|skew` near TSC code):
  - Sleep compensation. The suspend and resume callbacks are no-ops.
  - TSC scaling.
  - Per-CPU skew correction.
- **Doc:**
  - "TSC warped" is still open, about 2000–2700 cycles. A one-time per-core correction did not help, and the host skew changes at run time (`AMDVirt@84c6a49:docs/TESTING.md:28`).
  - Host TSCs drift between cores and the guest sees it when vCPUs migrate. Docker sets `tsc=reliable` (`AMDVirt@84c6a49:README.md:74-75`).

### amdhv (Code)
- **`svm/TscOffset.hpp:19-112`:**
  - Functions `guestOffset`, `sleepLoss`, `flagsAfterSync` and `chooseOffset`.
  - A `SyncCell` seqlock.
  - A host test: `tests/tsc_offset_test.cpp`.
- **`tVmSyncTsc`** (`core/Frontend.cpp:985-1006`) runs under `vm->lock` and `tscLock`. `foldHostTscLossIntoClockLocked` adjusts commpage+8 (:972-982).
- **`vcpuRun`** chooses between the absolute, relative and sync offsets (`Frontend.cpp:1121-1137`).
- **Sleep:**
  - `svm/SVM.cpp` records the TSC before sleep. On wake, if the TSC went backwards, `hostTscLoss += before − after`.
  - `compensateHostTscLoss` runs on an epoch change (`core/VmRun.cpp:90-97, 290-299`).
  - `applyPendingTscSync` is in `core/Vm.cpp:535-542`.
- `WRMSR` and `RDMSR TSC` are emulated (`VmRun.cpp:610-630`).
- **No TSC scaling** (COMPAT:282).
- **Doc:** Linux on QEMU needs `tsc=reliable` (`amdhv@627b9f1:docs/QEMU.md:167-190`). The docs contain no "TSC warp" wording.

---

## 6. Guest memory

### AMDVirt (Code)
- **Lazy pinning is the default.** `amdvirt_lazypin=0` turns it off (`AMDVirt@84c6a49:kext/Source/Vm.cpp:84-85, 116`).
  - A global pin limit defaults to half of RAM, overridable with `amdvirt_pin_limit_mb` (:84, 103).
- **`map`** records the region (up to 1024, in `GuestRegions.hpp`) together with its user VA, and pins nothing.
- **`faultIn`** (:617-650):
  - Wires the 2 MiB chunk around the faulting GPA with `IOMemoryDescriptor::withAddressRange(...)->prepare()` (:641).
  - Falls back to a read-only wiring by clearing `PERM_W` (:647).
  - Eager mode pins at map time (:486), with the same read-only fallback (:402) and an `overPinLimit` check.
- **Eviction** is a clock sweep over NPT accessed bits (`Npt.hpp:259`, `testClearAccessed`):
  - The functions are `evictLocked` (:707-719), `evict` and `reclaim` (:751). `reclaim` crosses VMs and is called from the run path (:1201).
  - Eviction kicks the vCPUs and takes the write lock. It relies on the comment "every VMRUN flushes the guest's TLB, so the removed pages are gone for it" (:747).
  - The map size cap is `AMDVIRT_MAP_MAX_SIZE` = 16 GiB.
- **ASID:**
  - Round-robin from 1 to numAsids−1, one per vCPU object. ASIDs are shared after wrap, and nothing frees them (:828-839).
- **TLB control:**
  - `TLB_FLUSH_GUEST` (3) when FlushByAsid is available, otherwise `TLB_FLUSH_ALL` (`Vm.hpp:202`).
  - It is applied on **every** VMRUN (`Vm.cpp:1237`).
- **Clean bits** are always 0, with the comment "we never use clean bits yet" (`Vm.cpp:1238`).

### amdhv (Code)
- **Pins at map time** in `mapDescriptorLocked` (`amdhv@627b9f1:kext/Source/core/VmShared.cpp:322-395`), with a read-only fallback.
- **Limits** (:92-110, 398-409):
  - `kMaxLiveBackings` = 256K.
  - Mapped bytes at most 75 % of `max_mem`.
  - A cap on NPT table pages.
  - 16 GiB per map.
- **Map, unmap and protect** all do `kickAll`, take the write lock, then bump `fTlbGen` (:545-649).
  - `protect` refuses to add W to a read-only wiring.
- **ASID:** a per-vCPU bitmap pool, freed on destroy (`svm/Asid.hpp`; `core/Vm.cpp:60-112, 189-203`). `amdhv_asid=0` falls back to flush-all.
- **TLB:**
  - `TlbPolicy` flushes by ASID when the generation changed, when forced, or when the vCPU moved to another CPU (`policy/TlbPolicy.hpp:39-46`).
  - Clean bits are marked dirty on a CPU change (`core/VmRun.cpp:371-372`; `svm/CleanBits.hpp`).

### Host unmap or reprotect of the backing VA
- **Not found in either repo.** I searched `munmap|reprotect|mprotect|cow|vm_map_` in the kext sources.
- **Inference:** wired pages stay wired through the IOMemoryDescriptor, so the guest keeps the old physical pages after the host unmaps or reprotects the VA.
- **Inference (AMDVirt lazy mode):** a range the host remaps after `hv_vm_map` but before the guest touches it is resolved through the recorded user VA at fault time, so it picks up the new backing.

---

## 7. Isolation details (Code)

### Shared pages
- GPRs, the dirty bitmap and the flags are read into locals once per run.
- The FP area is `bcopy`'d into a kernel buffer and then validated:
  - `validXcr0`
  - xcr0 ⊆ host XCR0
  - `validArea`
- Where:
  - AMDVirt: `AMDVirt@84c6a49:kext/Source/Vm.cpp:1624-1636`, specifically :1628-1629.
  - amdhv: `amdhv@627b9f1:kext/Source/core/Vm.cpp:691`.
- Both trim XSTATE_BV to xcr0|3.
- AMDVirt reads the TSC rel/abs words and the slot values straight from the shared page, with no copy (`HvFrontend.cpp:1197-1198`).

### XCR0
- XSETBV is always intercepted:
  - AMDVirt: `V4_XSETBV_BIT` in `kext/Source/VmcsState.hpp:253`.
  - amdhv: `kext/Source/vmcs/VmcsState.hpp:367`.
- The guest XCR0 is swapped in, and the host XCR0 is restored after VMRUN:
  - AMDVirt: `Vm.cpp:1287-1352`.
  - amdhv: `VmRun.cpp:307-330, 397-401`.

### World switch (`SvmRun.S`)
- All three repos use the same order: `clgi` → `vmsave` host → `vmload` guest → load GPRs → `vmrun` → store GPRs → `vmsave` guest → `vmload` host → `stgi`.
- **Where `sti` sits differs:**
  - RyzenHV and AMDVirt put `sti` immediately before `vmrun` (`AMDVirt@84c6a49:kext/Source/SvmRun.S:59-121`).
  - amdhv moves `sti` to right after `clgi` and cites an AMD erratum and KVM (`amdhv@627b9f1:kext/Source/svm/SvmRun.S:60-64`).

### Exception intercepts
- **amdhv** always ORs `kHostInterceptedExceptions` (#DB, #AC, #MC) into `interceptExc` (`vmcs/VmcsState.hpp:118, 306, 428`).
  - It reinjects #DB and #AC when the client did not ask for them (`core/VmRun.cpp:410-430`).
  - #MC leads to `int $0x12` on the host (:381-382).
- **AMDVirt:** `interceptExc` is exactly the client's exception bitmap. The comment is "interceptExc is the exception bitmap itself" (`VmcsState.hpp:300`; `VmxMap.hpp:153`). #DB and #AC are not forced.

### Other intercepts
- Both use a fixed always-on set plus bits derived from the VMX controls. They do not copy the client's control area.
- The exception is AMDVirt's exception bitmap, noted above.
- **RDPRU intercept: not found.** `interceptVec5` is never written. I grepped `rdpru|RDPRU|interceptVec5`.

### Debug registers
- Host DR0–3, DR6 and DR7 are saved and restored:
  - AMDVirt: `Vm.cpp:1316-1347`.
  - amdhv: `VmRun.cpp:340-345, 389-393`.

### EFER.SVME and VM_HSAVE_PA
- Both are set on every CPU through an `enableAll` rendezvous at start (`AMDVirt@84c6a49:kext/Source/SVM.cpp:133-151, 310-343`). They stay set for the kext's lifetime.
- They are cleared on sleep and set again on wake (`suspend` :360-370).
- `disableAll` runs at stop.
- `ensureThisCpu` repairs SVME and HSAVE before every VMRUN (:438-457), because "CLGI without SVME is a #UD panic" (`Vm.cpp:1267`).
- amdhv adds an SVME readback, a `gStopping` gate, suspend checks (return codes −3/−4) and `gOn` synchronisation (`amdhv@627b9f1:kext/Source/svm/SVM.cpp`).

### Run during suspend
- **AMDVirt** returns `kIOReturnNotReady`, which ends the client's run (`Vm.cpp:1258-1284`).
- **amdhv** waits with an `IOSleep(20)` poll and honours kicks (`VmRun.cpp:156-181`). The epoch and ordering rules are in `policy/SleepPolicy.hpp`.
  - The wait exists because amdhv tears SVM down from IOKit's WillSleep, while user threads still run.
  - Its earlier answer there, `kIOReturnNotReady`, made VZ kill its guest with SIGILL (`docs/SLEEP_S3.md:89`, `CHANGELOG.md:53`, `docs/COMPATIBILITY_CHECKLIST.md:317`).
  - ADR-0004 §4.4 uses xnu's own `suspend`/`resume` callbacks instead, which run with every other CPU off.

### amdhv-only host protections
- Requires EFER.NXE (`core/Vm.cpp:150-156`).
- IBPB on VM switch and a SPEC_CTRL swap (`VmRun.cpp:26-38, 374-382`).
- A TSC_AUX swap.
- Guest SVM instructions get #UD.

---

## 8. Special cases and crutches (Code)

### Process-name checks (AMDVirt only)
- `proc_selfname` is compared with "com.docker.hyper" / "hyperkit", which sets `vm->hyperkit`, and with "prl_vm_app", which sets `vm->parallels` (`AMDVirt@84c6a49:kext/Source/HvFrontend.cpp:355-359`; fields :192-193).
- These flags drive:
  - The CPUID answers (:1086).
  - The TPR-shadow offer (:413).
  - How much is logged (:497, 592, 691, …).
  - Skipping Parallels' APIC page at GPA 0xFEE00000 (:1472-1478).
  - The Parallels CPUID fix-up (:853, 1068).
  - Parallels event handling (:1141).

### amdhv
- No name checks. `proc_selfpid` is used only in log lines.

### Boot-args
- **AMDVirt:** `AMDVirt@84c6a49:README.md:57-69`, plus `amdvirt_tpr_shadow`, `amdvirt_stage`, `amdvirt_slow` and `amdvirt_allow_users`.
- **amdhv:** `amdhv@627b9f1:README.md:125-146`. Its frontend and SVM need boot-args; the defaults are off.

### Polling and sleeps
- **AMDVirt:**
  - The 5 s × 60 sysctl thread call.
  - `while (vm->busy) IOSleep(1)` in `vm_destroy` (`HvFrontend.cpp` ~500-501).
  - The `amdvirt_slow` `IOSleep`.
- **amdhv:**
  - The `IOSleep(20)` suspend wait.

### Debug modes
- **AMDVirt:** a flight recorder, and HvControl commands 0–8 (`include/AMDVirtShared.h:133-146`). Mode 2 makes stubs answer success.
- **amdhv:** HvControl commands 0–4.

### Changes to Apple code
- Neither repo patches Apple code. Both overwrite one kernel variable, `hv_support_available` (§3).

---

## 9. Kernel-version dependence (Code/Doc)

- **`hv_get_support` byte pattern.** Both depend on it: AMDVirt accepts one form, amdhv two (§3).
  - No hardcoded kernel offsets were found. I grepped for numeric kernel addresses and slides.
- **Framework layout constants.** The shared-page offsets come from reversing the framework and are fixed in both repos:
  - 0xe18/0x6d8 slice sizes
  - 0xc68/0xc70/0xc78 TSC words
  - 0xc80 registers
  - ro-page 0xe8/0xf1/0x3d9/0x6c1
  - info 0x118
- **Slot table.** `HvSlots.hpp` is identical in all three repos.
- **amdhv thread-13 tag** is decoded from the low byte. This was observed on 15.8.3 (`core/HypervisorApi.hpp:55-69`).
- **Callback struct** layout is pinned to xnu-11417 and xnu-12377 (`core/HvKextAbi.hpp:1-32`).
- **Claimed OS versions (Doc):**
  - AMDVirt: macOS 15.1 only. "macOS 26 not tested" (`AMDVirt@84c6a49:docs/TESTING.md:34`).
  - amdhv: 15.8.3 (24H241) and macOS 26.7.3 (SDK 26.5) (`amdhv@627b9f1:README.md:184-187`; COMPAT:51, 384).
    - On 26.7.3, runs on 0.5.0 (2026-11-28) and 0.6.0 (2026-12-06) report `make test`, hvf-smoke, selftest and `kern.hv_support=1`.
    - The README says the "x86 Hypervisor.framework surface is unchanged from the 15.x SDK".
- **A comment in both repos:** "on some systems (macOS 26) only one is online then" (`AMDVirt@84c6a49:kext/Source/AMDVirt.cpp:188`; `amdhv@627b9f1:kext/Source/core/AMDHV.cpp:163`).

---

## 10. Claims (Doc) and evidence quality

### AMDVirt (`AMDVirt@84c6a49:docs/TESTING.md:1-36`)
- **Hardware:** ASUS G14 GA401, Ryzen 7 4800HS (Zen 2), macOS 15.1, November 2026.
- **Clients claimed to work:**
  - Docker Desktop 4.99.0.
  - Lima 2.3.0 (vz).
  - UTM 5.0.8 AV (Linux, 2 vCPU).
  - UTM QEMU+HVF Linux.
  - Windows partially.
- **Results:**
  - `HV_DENIED` for unentitled callers works.
  - A race test of 220 rounds.
  - **Fails:** TSC warp, and a firmware hang on reboot.
  - **Untested:** sleep, long runs, 16 vCPU, macOS 26.
- **Evidence:** statements only. No logs or counters are pasted.
- CHANGELOG 0.1.0 is unreleased and undated.

### amdhv
- **Hardware:** Ryzen 5 3600 (12 threads).
- **Clients:** Docker Desktop 4.100.0, Kiri 0.2.2, colima 0.10.3, VirtualBox 7.2.22, Android emulator 37.3.10, QEMU 11.1.3 (`amdhv@627b9f1:README.md:82-89`; `docs/CLIENTS.md:23-32`).
- **Evidence:**
  - A table of recorded runs with UUIDs and counters (COMPAT:375-391). It includes a VZ guest of 32 min, 6 vCPU / 4 GiB, with 36,748,682 exits and 0 invalid exits (COMPAT:385).
  - The limit-validation row on 0.2.0 notes "unsigned process created a VM" (COMPAT:386). That predates the entitlement check.
  - Pasted `hvf-probe` output (`docs/CAPABILITIES.md` ~161-200).
  - Measured S3 runs (`docs/SLEEP_S3.md`).
  - A Parallels refusal log excerpt (`README.md:112-116`).
  - The per-client pages are mostly commands and statements.
- **Version inconsistency:** the docs call the tree v0.6.0 (`docs/CAPABILITIES.md:35-39`), but `Info.plist` and the CHANGELOG are at 0.6.2.
- **CHANGELOG dates:**

| Version | Date |
|---|---|
| 0.1.0 | 2026-11-14 |
| 0.1.2, 0.2.0 | 2026-11-22 |
| 0.3.0, 0.3.1 | 2026-11-23 |
| 0.3.2 | 2026-11-25 |
| 0.3.3, 0.4.0 | 2026-11-26 |
| 0.5.0 | 2026-11-27 |
| 0.5.1 | 2026-12-05 |
| 0.6.0, 0.6.1, 0.6.2 | 2026-12-06 |

- Neither repo claims testing on Zen 4 or on 26.7.1 (25G241).

---

## Differences from RyzenHV @99627c6

| Area | RyzenHV (baseline) | AMDVirt @84c6a49 | amdhv @627b9f1 |
|---|---|---|---|
| Relationship | — | Light fork, renamed; ~88 % of lines shared | Rewrite and restructure; 56 % of lines from RyzenHV |
| Frontend enable | `rhv_hv` boot-arg | On by default when SVM is active; `amdvirt_hv=0` turns it off | Opt-in `amdhv_hv` |
| SVM enable | boot-arg | On by default (`amdvirt_enable_svm=0` turns it off) | Opt-in `amdhv_enable_svm=1` |
| `kern.hv_support` | Off by default (`rhv_hv_sysctl=1`) plus a launchd daemon | On by default; frame-form decode; 5 s × 5 min rewrite thread | On by default; two decode forms plus an extra witness; one write; host test |
| Shim, client patcher, app | Present (`HvPatch.cpp`, `shim/`, app) | Removed | Removed |
| Private IOUserClient VM API | Full | Kept (root, or `amdvirt_allow_users`) | Stripped to info, log, stats, selftest, control |
| Entitlement on `vm_create` | — | Yes, switchable | Yes, always |
| Trap guards | — | Live-VM registry, `TG`/`VG` membership | `vmPin` for task traps; none for thread traps |
| Spaces, PIO notifiers, MSI, APIC | Stubs | Stubs | Real (APIC and MSI opt-in) |
| `run_until` deadline | Ignored | Ignored | Honoured (slice clamp, reason 52) |
| Capability words | Constant | Constant (plus TPR bit) | Derived from the implementation; unadvertised bits rejected |
| TSC | `vm_sync_tsc` offset only (`RyzenHV@99627c6:kext/Source/HvFrontend.cpp:714-715, 462`) | Rel/abs per vCPU, WRMSR→offset | Seqlock, sleep-loss compensation, emulated MSR |
| Sleep | suspend/resume | Same; a run during suspend fails | Epoch, suspend wait, callbacks wired |
| ASID and TLB | ASID 1, TLB_FLUSH_ALL every VMRUN (`RyzenHV@99627c6:kext/Source/Vm.cpp:681, 917`) | Round-robin per vCPU; FLUSH_GUEST every VMRUN; clean bits 0 | ASID pool; gen/CPU-based flush; clean bits |
| Memory | Pinned at map (no `lazypin`/`faultIn` in `RyzenHV@99627c6:kext/Source/Vm.cpp`) | Lazy pin, clock eviction, global limit | Pinned at map; per-VM byte, backing and NPT-page limits |
| #DB/#AC/#MC | Client bitmap | Client bitmap | Always intercepted, reinjected |
| `sti` placement | Before `vmrun` | Before `vmrun` | After `clgi` |
| Speculation controls | — | — | IBPB on switch, SPEC_CTRL and TSC_AUX swap, NXE check |
| CPUID fix-ups | AMD bits hidden for HyperKit (`RyzenHV@99627c6:kext/Source/HvFrontend.cpp:179, 771`) | AMD bits hidden for all non-HyperKit clients | PKU/OSPKE masked |
| Process-name checks | Yes (`RyzenHV@99627c6:kext/Source/HvFrontend.cpp:283-284`) | Kept (HyperKit, Parallels) | None |

(The baseline column is from the same diff work. "—" means I found no such code in RyzenHV.)
