// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// When SVM is on (ADR-0004 §4.6; A1 RE note Q3; Architect decision 2 at M0; criterion 5). Pure logic, host-testable,
// kernel-safe. M2a (PR CPU#14): declarations and deliberately wrong stubs; the host tests (test_hvsvm.cpp) fail until
// M2b.
//
// Facts and rules:
//  - AppleHV turns VMX on in hv_vmx_vm_t::init and off in deinit: a global refcount over VM lifetime, not lazy per
//    run or per CPU. The backend does the same with EFER.SVME: on (every CPU, §4.6's rendezvous) when the first VM is
//    created, off on every CPU after the last is destroyed. While no VM exists EFER.SVME is 0 on every CPU (pcheck).
//  - No kernel hook sets EFER.SVME on a CPU that comes online, so before every VMRUN the backend ensures EFER.SVME
//    and VM_HSAVE_PA on the CPU it runs on: each is read, and written only if it differs.
//  - EFER.SVME is bit 12 (MSR C000_0080); VM_HSAVE_PA is MSR C001_0117 (AMD APM vol. 2 §15.4, §15.30.4).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint64_t kHvEferSvme = 1ull << 12;
constexpr uint32_t kMsrVmHsavePa = 0xC0010117u;

// Zero-initialized: no VM.
struct HvSvmRefcount {
	uint32_t vms;
};

enum class HvSvmChange : uint8_t { None, EnableAll, DisableAll };

// A VM was created (before its first vCPU): EnableAll for the first.
HvSvmChange hvSvmVmCreated(HvSvmRefcount &refcount);
// A VM was destroyed: DisableAll after the last. A destroy with no VM counted changes nothing.
HvSvmChange hvSvmVmDestroyed(HvSvmRefcount &refcount);

struct HvSvmEnsure {
	bool writeEfer;
	uint64_t efer;    // the value to write when writeEfer
	bool writeHsave;
	uint64_t hsave;   // the value to write when writeHsave
};
// Before VMRUN on this CPU: eferNow and hsaveNow as read, hsaveWant this CPU's host save area.
HvSvmEnsure hvSvmEnsure(uint64_t eferNow, uint64_t hsaveNow, uint64_t hsaveWant);

// What DisableAll leaves in EFER on each CPU.
uint64_t hvSvmDisabledEfer(uint64_t efer);

} // namespace RyzentoshCPUModel
