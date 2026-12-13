// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvsvm.cpp fails until M2b implements HvSvmEnable.h.

#include "HvSvmEnable.h"

namespace RyzentoshCPUModel {

HvSvmChange hvSvmVmCreated(HvSvmRefcount &) { return HvSvmChange::None; }
HvSvmChange hvSvmVmDestroyed(HvSvmRefcount &) { return HvSvmChange::None; }
HvSvmEnsure hvSvmEnsure(uint64_t, uint64_t, uint64_t) { return {true, 0, true, 0}; }
uint64_t hvSvmDisabledEfer(uint64_t efer) { return efer | kHvEferSvme; }

} // namespace RyzentoshCPUModel
