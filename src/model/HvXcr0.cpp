// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvxcr0.cpp fails until M2b implements HvXcr0.h.

#include "HvXcr0.h"

namespace RyzentoshCPUModel {

uint64_t hvGuestXcr0Mask(bool, bool, uint32_t) { return ~0ull; }
bool hvGuestXcr0Valid(uint64_t, uint64_t) { return false; }
uint64_t hvGuestXcr0Apply(uint64_t, uint64_t, uint64_t) { return 0; }
void hvGuestXsaveHeaderFix(uint64_t *, uint64_t *, uint64_t, uint32_t) {}
HvXcr0Switch hvXcr0OnEntry(uint64_t, uint64_t) { return {0, 0}; }
HvXcr0Switch hvXcr0OnExit(uint64_t, uint64_t) { return {0, 0}; }

} // namespace RyzentoshCPUModel
