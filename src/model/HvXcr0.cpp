// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The guest's XCR0 (HvXcr0.h).

#include "HvXcr0.h"

namespace RyzentoshCPUModel {

uint64_t hvGuestXcr0Mask(bool xsave, bool osxsave, uint32_t cpuidD0Eax) {
	if (!xsave || !osxsave)
		return 0;
	return cpuidD0Eax & kHvXcr0CpuidMask;
}

bool hvGuestXcr0Valid(uint64_t value, uint64_t mask) {
	if ((value & kXcr0X87) == 0)
		return false;
	if ((value & kXcr0Avx) != 0 && (value & kXcr0Sse) == 0)
		return false;
	const uint64_t avx512Needs = kXcr0Avx512 | kXcr0Avx;   // 0xe4
	if ((value & kXcr0Avx512) != 0 && (value & avx512Needs) != avx512Needs)
		return false;
	return (value & ~mask) == 0;
}

uint64_t hvGuestXcr0Apply(uint64_t current, uint64_t requested, uint64_t mask) {
	return hvGuestXcr0Valid(requested, mask) ? requested : current;
}

void hvGuestXsaveHeaderFix(uint64_t *xstateBv, uint64_t *xcompBv, uint64_t xcr0, uint32_t areaBytes) {
	if (areaBytes <= kHvFxsaveBytes)
		return;
	*xstateBv &= xcr0 | kXcr0Sse;
	*xcompBv = 0;
}

HvXcr0Switch hvXcr0OnEntry(uint64_t, uint64_t guestXcr0) { return {guestXcr0 | kXcr0Sse, guestXcr0}; }

HvXcr0Switch hvXcr0OnExit(uint64_t hostXcr0, uint64_t guestXcr0) { return {guestXcr0 | kXcr0Sse, hostXcr0}; }

} // namespace RyzentoshCPUModel
