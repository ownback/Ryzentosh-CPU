// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvsvm.cpp fails until M2b implements HvTpr.h.

#include "HvTpr.h"

namespace RyzentoshCPUModel {

uint8_t hvVTprForEntry(uint64_t) { return 0xff; }
uint64_t hvTprAfterExit(uint64_t, uint8_t) { return ~0ull; }
HvTprControls hvTprControls() { return {true, true, false}; }

} // namespace RyzentoshCPUModel
