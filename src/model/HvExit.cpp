// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvexit.cpp fails until M2b implements HvExit.h.

#include "HvExit.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

HvVmxExit hvTranslateExit(const HvSvmExit &) { return {0xffffu, ~0ull, ~0ull}; }
HvExitDecision hvDecideExit(uint32_t, const HvExitContext &) { return {HvExitAction::Error, kHvUnsupported, false}; }
bool hvIrqResume(bool, bool, bool, bool) { return false; }
bool hvEnterForcesExit(bool, bool) { return false; }

} // namespace RyzentoshCPUModel
