// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The mitigation words (ADR-0004 §4.11, §4.13; A0b B7, B8; O26; PR-stage RE 2 item 6). Pure logic, host-testable,
// kernel-safe.
//
// Facts (AppleHV `init_mitigations` 0x2BD2 and `hv_vmx_vm_t::init`, 25G241, H):
//  - detected: 0x01 if CPUID.7.0:EDX[28] unless ARCH_CAPABILITIES (0x10A) bit 3; 0x02 and 0x08 if EDX[26]; 0x04 if
//    EDX[27]; 0x10 if ARCH_CAPABILITIES bit 1. ARCH_CAPABILITIES is read only when CPUID.7.0:EDX[29] says it exists.
//  - kern.hv.vmx_supported_mitigations = detected | 0x20; kern.hv.vmx_mitigations (the global default) =
//    detected & ~0x08. No-SMT (0x20) is off by default (this corrects ADR §4.13 and A0b B7; the bench reads 1 / 0x21).
//  - vm_create flags: bit 0 clear -> the VM uses the global word; set -> (flags >> 1) & supported & 0x2F. Turning off a
//    bit that is globally on (0x10 excepted) needs com.apple.developer.vm.disable-mitigations with a valid
//    hardened-runtime signature, else vm_create answers HV_ERROR.
// The SVM mechanism behind each bit is the adapter's (ADR-0004 §4.13).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvMitL1dFlush = 0x01, kHvMitIbpbOnExit = 0x02, kHvMitStibp = 0x04, kHvMitIbrs = 0x08;
constexpr uint32_t kHvMitEnhancedIbrs = 0x10, kHvMitNoSmt = 0x20;
constexpr uint32_t kHvMitClientMask = 0x2F;
constexpr uint64_t kHvVmSpecifyMitigations = 1;   // vm_create flags bit 0
constexpr uint32_t kMsrArchCapabilities = 0x10A;

struct HvMitigationInputs {
	uint32_t cpuid7Edx;   // CPUID.(7,0).EDX
	uint64_t archCap;     // MSR 0x10A, 0 when EDX[29] is clear (not read)
};

// Whether MSR 0x10A may be read.
bool hvArchCapabilitiesPresent(uint32_t cpuid7Edx);
uint32_t hvMitigationsDetected(const HvMitigationInputs &in);
uint32_t hvMitigationsSupported(uint32_t detected);
uint32_t hvMitigationsDefault(uint32_t detected);

// The VM's word, or HV_ERROR when it turns off a globally enforced bit without the entitlement.
uint32_t hvVmMitigations(uint64_t vmCreateFlags, uint32_t supported, uint32_t global, bool mayDisable, uint32_t *out);

} // namespace RyzentoshCPUModel
