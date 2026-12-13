// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M1a STUB (ADR-0004 §4.2, §4.3, ownback/Ryzentosh#92): the interface only. Every body returns a deliberately wrong
// value so tests/host/test_hvtraps.cpp compiles and fails until M1b implements it.

#include "HvTraps.h"

namespace RyzentoshCPUModel {

HvTrapTableCheck hvCheckTrapTable(const HvTrapFn *, uint32_t, uint32_t *badIndex) {
	if (badIndex != nullptr)
		*badIndex = 0xffffffffu;
	return HvTrapTableCheck::Count;
}

HvTrapVerdict hvCheckTrap(HvTrapKind, uint32_t, const void *, bool) { return {false, kHvSuccess}; }

} // namespace RyzentoshCPUModel
