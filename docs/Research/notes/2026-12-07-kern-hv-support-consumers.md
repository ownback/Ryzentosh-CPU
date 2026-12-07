# kern.hv_support consumers (Intel Mac, Hypervisor.framework)

Date: 2026-12-07. Author: web-researcher worker. Scope: which public clients and docs read the sysctl `kern.hv_support`, and how. Purpose: decide whether the RyzentoshCPU AMD-V backend must make `kern.hv_support` read 1.

Caveat on QEMU: the WebFetch tool returned model-summarised file contents, not raw text. Function names and calls below are as reported by that summary and should be re-checked with `grep` on a local clone before anyone relies on them. No QEMU source was copied.

## Summary

- Apple documents `kern.hv_support` as the runtime availability check for the Hypervisor APIs (Apple Hypervisor overview, URL below). Apple does not document what `hv_vm_create` returns when the sysctl is 0.
- Docker's troubleshooting page tells users to run `sysctl kern.hv_support` and reads 1 or 0 as "supports Hypervisor framework" or not. That is a user diagnostic, not a programmatic gate.
- libvirt (the only client found that reads it in code) probes it with `sysctlbyname("kern.hv_support")` to decide whether to advertise HVF to QEMU. QEMU itself does not expose a QMP query for HVF, which is why libvirt uses the sysctl.
- QEMU's x86 HVF path (`target/i386/hvf/hvf.c`, `accel/hvf/hvf-all.c`, `accel/hvf/hvf-accel-ops.c`) does NOT read `kern.hv_support` or call `hv_capability`. It calls `hv_vm_create(HV_VM_DEFAULT)` directly, and `hv_vmx_read_capability` per vCPU, and aborts on failure.
- Implication: no reviewed in-tree hypervisor client on the x86 side needs the sysctl to be 1 to make its API calls. Setting it to 1 only matters for apps and libvirt-style probes that gate on it. Whether an AMD backend should fake it is a policy question (see Open questions).

## Consumer table

| client | reads kern.hv_support? | how / where | URL | confirmed / UNVERIFIED |
|---|---|---|---|---|
| Apple Hypervisor framework docs | Documents it as the recommended check | Overview "Requirements": "At runtime, determine whether the Hypervisor APIs are available on a particular machine with the sysctl command, passing `kern.hv_support` as an argument." Also: "There can only be one virtual machine at a time per process." Intel requirement: "an Intel VT-x feature set that includes Extended Page Tables (EPT) and Unrestricted Mode." Page copyright 2026 | https://developer.apple.com/documentation/hypervisor (fetched as .md) | confirmed (primary) |
| Apple "Intel-based Mac" page | n/a (lists API) | Lists `hv_vm_create(hv_vm_config_t?)`, `hv_capability(hv_capability_t, UnsafeMutablePointer<UInt64>)` ("Gets the value of capabilities of the system."), `hv_vm_destroy()`. No sysctl mention in body | https://developer.apple.com/documentation/hypervisor/intel-based-mac | confirmed (primary) |
| Apple `VZVirtualMachine.isSupported` (Virtualization.framework, not Hypervisor) | No (separate API) | "A Boolean value that indicates whether the system supports virtualization." Discussion: "If virtualization is unavailable on the current device, no configuration is valid." Availability macOS 11.0+. Use `VZVirtualMachineConfiguration.validate()` to learn why | https://developer.apple.com/documentation/virtualization/vzvirtualmachine/issupported | confirmed (primary). Note: this is Virtualization.framework, which on Intel is a separate path from HVF |
| QEMU x86 HVF `target/i386/hvf/hvf.c` | No | `hvf_arch_vm_create()` returns `hv_vm_create(HV_VM_DEFAULT)` (no ACCEL_APIC flag). `hvf_arch_vcpu_exec()` calls `hv_vcpu_run_until(cpu->accel->fd, HV_DEADLINE_FOREVER)` then `assert_hvf_ok`. `hvf_arch_init_vcpu()` calls `hv_vmx_read_capability` for PINBASED, PROCBASED, PROCBASED2, ENTRY and `abort()`s on failure. Also `init_tsc_freq()` uses `sysctlbyname("machdep.tsc.frequency")` and `init_apic_bus_freq()` uses `hw.busfrequency` (not kern.hv_support) | https://raw.githubusercontent.com/qemu/qemu/master/target/i386/hvf/hvf.c | confirmed by summary only; re-check locally |
| QEMU `accel/hvf/hvf-accel-ops.c` | No | Contains `hvf_init_vcpu` (`hv_vcpu_create` non-aarch64), `hvf_vcpu_destroy` (`hv_vcpu_destroy`), `hvf_get_vcpu_stats` (`mach_timebase_info`). No `kern.hv_support`, no `hv_capability`, no `hv_vcpu_run`, no fpstate/space/APIC calls | https://raw.githubusercontent.com/qemu/qemu/master/accel/hvf/hvf-accel-ops.c | confirmed by summary only |
| QEMU `accel/hvf/hvf-all.c` | No | `hvf_accel_init` computes pa_range and IPA bits, then calls `hvf_arch_vm_create(ms, pa_range)`. `hvf_set_phys_mem` uses `hv_vm_map`/`hv_vm_unmap`; `do_hv_vm_protect` uses `hv_vm_protect`. No sysctl, no capability probe before `hv_vm_create` | https://raw.githubusercontent.com/qemu/qemu/master/accel/hvf/hvf-all.c | confirmed by summary only |
| QEMU hvf: fpstate / `hv_vm_space_*` / `hv_vcpu_set_space` / `HV_VM_ACCEL_APIC` | No (none found in the three files above) | Only a comment in `hvf_set_kernel_irqchip` mentions "macOS 12 onwards exposes an HVF virtual APIC"; no `HV_VM_ACCEL_APIC` symbol used. Not checked: remaining files under `target/i386/hvf/` (e.g. `x86_task.c`, `x86hvf.c`, `hvf-utils`) | https://github.com/qemu/qemu/tree/master/target/i386/hvf | UNVERIFIED for the files not fetched |
| libvirt `virQEMUCapsProbeHVF` (2018 Roman Bolshakov, reworked 2022 Andrea Bolognani) | YES | `if (sysctlbyname("kern.hv_support", &hv_support, &len, NULL, 0) < 0)`. Gated on `qemuCaps->arch == hostArch` and `qemuCaps->version >= 2012000` (QEMU 2.12+), plus x86 arch check. Commit message: "There's no QMP command for querying if hvf is supported, therefore we use sysctl interface that tells if Hypervisor.framwork works/available on the host." Advertises HVF capability only if sysctl nonzero | https://patchew.org/Libvirt/20220121175458.162675-1-abologna@redhat.com/20220121175458.162675-6-abologna@redhat.com ; https://listman.redhat.com/archives/libvir-list/2022-January/227662.html (dated 2022-01-21) | confirmed (mailing-list patch, not merged-code read; check libvirt git `src/qemu/qemu_capabilities.c` before citing as merged) |
| Docker Desktop for Mac troubleshooting ("Incompatible CPU detected") | Diagnostic only | "To check if your Mac supports the Hypervisor framework, run the following command in a terminal window." Then `sysctl kern.hv_support`; "If your Mac supports the Hypervisor Framework, the command prints `kern.hv_support: 1`." "If not, the command prints `kern.hv_support: 0`." Page is undated in fetch | https://docs.docker.com/desktop/troubleshoot-and-support/troubleshoot/topics/ | confirmed text (primary docs); date UNVERIFIED |
| Docker Desktop macOS FAQ / Virtual Machine Manager page | No (no sysctl mention) | "Current versions of Docker Desktop use the Apple Virtualization framework by default." "HyperKit is retained here as historical context for older configurations." | https://docs.docker.com/desktop/troubleshoot-and-support/faqs/macfaqs/ ; https://docs.docker.com/desktop/vmm | confirmed (primary) |
| Docker forum "Fatal Error Incompatible CPU detected" | Users act on the sysctl | Forum reports of `kern.hv_support: 0` on VT-x machines (older Mac Pro). Anecdotal | https://forums.docker.com/t/fatal-error-incompatible-cpu-detected/9162 | UNVERIFIED (user reports) |
| UTM (utmapp/UTM) | UNVERIFIED | No code found. Searches for `hv_support` / `isHypervisorSupported` returned nothing. GitHub code search requires sign-in. Raw fetch of a guessed path 404'd. Docs say UTM "can use the Apple hypervisor directly" on Intel and Apple silicon, and QEMU's HVF on Intel is "recommended and fastest" in a third-party 2025 guide | https://github.com/utmapp/UTM ; https://github.com/utmapp/UTM/issues/6700 (nested virt, not Intel detection) | UNVERIFIED. Needs a local grep of the repo (`grep -rn "hv_support\|hvSupport" Platform/ Services/`) |
| Multipass (Canonical) | No primary evidence | Driver docs list QEMU (default), Apple Virtualization framework, VirtualBox (deprecated). HyperKit removed in 1.13. No sysctl mention found | https://documentation.ubuntu.com/multipass/latest/explanation/driver | UNVERIFIED (absence of evidence after one search) |
| minikube hyperkit / qemu drivers | No primary evidence | hyperkit driver is Intel-Mac; moby/hyperkit says it "currently only supports macOS using the Hypervisor.framework" and wants EPT. No `kern.hv_support` in minikube docs found | https://minikube.sigs.k8s.io/docs/drivers/hyperkit/ ; https://minikube.sigs.k8s.io/docs/drivers/qemu/ | UNVERIFIED for sysctl (absence after one search) |
| VirtualBox / VMware Fusion / Parallels / Vagrant | No evidence found | One search. Parallels KB covers nested Hyper-V, not the sysctl. FreeBSD handbook `kern.hz` hits are a different key | https://kb.parallels.com/116239 | UNVERIFIED (not checked in depth; low priority) |

Related key (not the same thing): `kern.hv_vmm_present` is the guest-side "am I in a VM" sysctl. Apple forum says it returns 1 inside VMware Fusion, QEMU and Virtualization.framework guests. Source: https://developer.apple.com/forums/thread/738564?answerId=767186022 (undated in fetch, UNVERIFIED date). Do not confuse it with `kern.hv_support`; a backend that fakes `kern.hv_support` must not touch `kern.hv_vmm_present` semantics.

## Findings relevant to the AMD backend decision

1. The only in-tree hypervisor client found that reads `kern.hv_support` is libvirt's capability probe (gate for offering HVF to QEMU). The QEMU HVF accelerator itself does not read it.
2. Apple's own guidance is "determine at runtime ... passing `kern.hv_support`", which suggests the sysctl is the supported availability signal. Apple does not say `hv_vm_create` fails when it is 0.
3. Apple's Hypervisor requirement for Intel is VT-x with EPT and Unrestricted Mode. That is an Intel hardware statement. Nothing fetched says AMD-V hosts are supported by Apple's Hypervisor.framework.
4. So a shim that flips `kern.hv_support` to 1 would only satisfy probes like libvirt's and users reading `sysctl`. It would not by itself make `hv_vm_create` or `hv_vcpu_run_until` work on AMD. The real test is whether `hv_vm_create` and `hv_vmx_read_capability` succeed, which depends on the Apple kernel side (not found in public source; see below).

## Open questions

- Apple XNU source for `kern.hv_support` (the SYSCTL declaration and its gating function) was not retrieved. Both opensource.apple.com and raw GitHub paths returned 404. Next step: find `osfmk/kern/hv_support.c` in apple-oss-distributions/xnu (main or a tagged release) and read the SYSCTL and gate. Until then, who sets the value (kernel vs. kext) is UNVERIFIED.
- UTM's actual hypervisor-detection code: needs local clone grep.
- QEMU remaining `target/i386/hvf/*.c` files (where `hv_vcpu_run_until` / fpstate calls might live) were not individually fetched. The hvf.c summary is the only source for those calls.
- Whether an AMD host can get `hv_vm_create` to succeed at all under Apple's Hypervisor.framework: not addressed by any source here. This is the real go/no-go for the backend, not the sysctl value.
- Apple's `hv_vm_create` reference page was not fetched directly (only the Intel-based Mac index). The "returns 0 if sysctl is 0" behaviour is UNVERIFIED.

## Source list

- https://developer.apple.com/documentation/hypervisor (Apple, 2026 page copyright)
- https://developer.apple.com/documentation/hypervisor/intel-based-mac (Apple, 2026 page copyright)
- https://developer.apple.com/documentation/virtualization/vzvirtualmachine/issupported (Apple, availability macOS 11.0+)
- https://raw.githubusercontent.com/qemu/qemu/master/target/i386/hvf/hvf.c (QEMU master, fetched 2026-12-07, summary)
- https://raw.githubusercontent.com/qemu/qemu/master/accel/hvf/hvf-accel-ops.c (QEMU master, fetched 2026-12-07, summary)
- https://raw.githubusercontent.com/qemu/qemu/master/accel/hvf/hvf-all.c (QEMU master, fetched 2026-12-07, summary)
- https://patchew.org/Libvirt/20220121175458.162675-1-abologna@redhat.com/20220121175458.162675-6-abologna@redhat.com (libvirt patch, 2022-01-21)
- https://docs.docker.com/desktop/troubleshoot-and-support/troubleshoot/topics/ (Docker docs, undated)
- https://docs.docker.com/desktop/troubleshoot-and-support/faqs/macfaqs/ (Docker docs, undated)
