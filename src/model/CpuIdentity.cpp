// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "CpuIdentity.h"
#include "ZenThermal.h"

namespace RyzentoshCPUModel {

namespace {
// "AuthenticAMD" as CPUID(0) returns it: EBX "Auth", EDX "enti", ECX "cAMD" (little-endian).
constexpr uint32_t kAmdEbx = 0x68747541;
constexpr uint32_t kAmdEdx = 0x69746E65;
constexpr uint32_t kAmdEcx = 0x444D4163;
} // namespace

CpuIdentity decodeCpuIdentity(uint32_t leaf0Ebx, uint32_t leaf0Ecx, uint32_t leaf0Edx, uint32_t leaf1Eax) {
	CpuIdentity id {};
	id.amd = leaf0Ebx == kAmdEbx && leaf0Edx == kAmdEdx && leaf0Ecx == kAmdEcx;
	uint32_t baseFamily = (leaf1Eax >> 8) & 0xF;
	uint32_t extFamily = (leaf1Eax >> 20) & 0xFF;
	uint32_t baseModel = (leaf1Eax >> 4) & 0xF;
	uint32_t extModel = (leaf1Eax >> 16) & 0xF;
	id.stepping = leaf1Eax & 0xF;
	id.family = baseFamily == 0xF ? baseFamily + extFamily : baseFamily;
	id.model = baseFamily == 0xF ? (extModel << 4) | baseModel : baseModel;
	return id;
}

uint32_t ccdTempOffset(const CpuIdentity &id) {
	if (id.amd && id.family == 0x19 && id.model >= 0x60 && id.model <= 0x7F)
		return kSmnCcdOffsetZen4;
	return 0;
}

} // namespace RyzentoshCPUModel
