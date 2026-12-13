// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The TPR (HvTpr.h).

#include "HvTpr.h"

namespace RyzentoshCPUModel {

uint8_t hvVTprForEntry(uint64_t tpr) { return static_cast<uint8_t>((tpr >> 4) & 0xF); }

uint64_t hvTprAfterExit(uint64_t tprAtEntry, uint8_t vTprAtExit) {
	const uint8_t v = static_cast<uint8_t>(vTprAtExit & 0xF);
	if (hvVTprForEntry(tprAtEntry) == v)
		return tprAtEntry & 0xFF;
	return static_cast<uint64_t>(v) << 4;
}

HvTprControls hvTprControls() { return {false, false, true}; }

bool hvTprBelowThreshold(uint64_t tpr, uint64_t threshold) { return ((tpr >> 4) & 0xF) < (threshold & 0xF); }

uint64_t hvTprFromCr8(uint64_t cr8) { return (cr8 & 0xF) << 4; }

} // namespace RyzentoshCPUModel
