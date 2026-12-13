// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The mitigation words (HvMitigations.h).

#include "HvMitigations.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

bool hvArchCapabilitiesPresent(uint32_t cpuid7Edx) { return ((cpuid7Edx >> 29) & 1) != 0; }

uint32_t hvMitigationsDetected(const HvMitigationInputs &in) {
	const uint64_t archCap = hvArchCapabilitiesPresent(in.cpuid7Edx) ? in.archCap : 0;
	uint32_t d = 0;
	if (((in.cpuid7Edx >> 28) & 1) != 0 && ((archCap >> 3) & 1) == 0)
		d |= kHvMitL1dFlush;
	if (((in.cpuid7Edx >> 26) & 1) != 0)
		d |= kHvMitIbpbOnExit | kHvMitIbrs;
	if (((in.cpuid7Edx >> 27) & 1) != 0)
		d |= kHvMitStibp;
	if (((archCap >> 1) & 1) != 0)
		d |= kHvMitEnhancedIbrs;
	return d;
}

uint32_t hvMitigationsSupported(uint32_t detected) { return detected | kHvMitNoSmt; }

uint32_t hvMitigationsDefault(uint32_t detected) { return detected & ~kHvMitIbrs; }

uint32_t hvVmMitigations(uint64_t vmCreateFlags, uint32_t supported, uint32_t global, bool mayDisable, uint32_t *out) {
	if ((vmCreateFlags & kHvVmSpecifyMitigations) == 0) {
		*out = global;
		return kHvSuccess;
	}
	const uint32_t want = static_cast<uint32_t>(vmCreateFlags >> 1) & supported & kHvMitClientMask;
	const uint32_t turnedOff = global & ~want & ~kHvMitEnhancedIbrs;
	if (turnedOff != 0 && !mayDisable)
		return kHvError;
	*out = want;
	return kHvSuccess;
}

} // namespace RyzentoshCPUModel
