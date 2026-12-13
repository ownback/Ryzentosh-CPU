// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvmap.cpp fails until M2b implements HvMap.h.

#include "HvMap.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

HvMapPlan hvPlanMap(const HvMapItem &, const HvMapFacts &) { return {kHvUnsupported, 0, 0, 0, 0, 0}; }

} // namespace RyzentoshCPUModel
