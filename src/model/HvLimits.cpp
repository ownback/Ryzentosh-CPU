// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvpolicy.cpp fails until M2b implements HvLimits.h.

#include "HvLimits.h"

namespace RyzentoshCPUModel {

uint32_t hvVmTableAlloc(HvVmTable &, uint32_t *) { return kHvUnsupported; }
void hvVmTableFree(HvVmTable &, uint32_t) {}
uint32_t hvVmTableCount(const HvVmTable &) { return kHvMaxVms + 1; }

uint32_t hvVcpuSlotAlloc(uint64_t *, const HvVcpuCreateFacts &, uint32_t *) { return kHvUnsupported; }
void hvVcpuSlotFree(uint64_t *, uint32_t) {}

uint32_t hvSpaceCreate(uint64_t *, uint32_t *) { return kHvUnsupported; }
uint32_t hvSpaceDestroy(uint64_t *, uint64_t, bool) { return kHvUnsupported; }
bool hvSpaceValid(uint64_t, uint64_t) { return false; }

HvTrapVerdict hvCheckApicTrap(HvTrapKind, uint32_t, bool) { return {false, kHvUnsupported}; }

} // namespace RyzentoshCPUModel
