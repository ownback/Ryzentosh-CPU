// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvmem.cpp fails until M2b implements HvGuestMem.h.

#include "HvGuestMem.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

uint32_t hvMemMap(HvGuestMem &, const HvMemPlatform &, const HvMapPlan &) { return kHvUnsupported; }
uint32_t hvMemUnmap(HvGuestMem &, const HvMemPlatform &, uint64_t, uint64_t) { return kHvUnsupported; }
uint32_t hvMemProtect(HvGuestMem &, const HvMemPlatform &, uint64_t, uint64_t, uint64_t) { return kHvUnsupported; }
void hvMemDestroy(HvGuestMem &, const HvMemPlatform &) {}
HvNpfResult hvMemFault(HvGuestMem &, const HvMemPlatform &, uint64_t, uint8_t) { return HvNpfResult::Failed; }

} // namespace RyzentoshCPUModel
