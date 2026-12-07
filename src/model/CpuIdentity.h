// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// CPU identification from raw CPUID words. Pure logic, host-testable. The kext feeds it the real CPUID results.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

struct CpuIdentity {
	bool amd;          // vendor string "AuthenticAMD"
	uint32_t family;   // base family + extended family (AMD: extended only counts when base == 0xF)
	uint32_t model;    // (extended model << 4) | base model, for family 0xF and above
	uint32_t stepping;
};

// leaf0Ebx/Ecx/Edx = CPUID(0) EBX, ECX, EDX (the vendor string is EBX, EDX, ECX), leaf1Eax = CPUID(1).EAX.
CpuIdentity decodeCpuIdentity(uint32_t leaf0Ebx, uint32_t leaf0Ecx, uint32_t leaf0Edx, uint32_t leaf1Eax);

// Zen (family 17h and later) has the SMN thermal registers at the address ZenThermal.h uses.
constexpr bool isZen(const CpuIdentity &id) { return id.amd && id.family >= 0x17; }

// What RyzentoshCPU publishes sensors for: family 19h only. Some family 17h parts report Tctl with a +10/+20/+27 °C
// offset (k10temp's tctl_offset_table), so their Tctl isn't an absolute temperature; later families are untested.
// The hardware is locked (one 7900X3D), so only what is tested is accepted.
constexpr bool isSupportedForSensors(const CpuIdentity &id) { return id.amd && id.family == 0x19; }

// The per-CCD temperature register offset for this CPU, or 0 when v0.1 doesn't know it.
// Only family 19h models 60h-7Fh (Raphael and its siblings, offset 0x308 per k10temp) are listed: the one CPU this
// release is tested on. Other Zen parts still get Tctl.
uint32_t ccdTempOffset(const CpuIdentity &id);

} // namespace RyzentoshCPUModel
