// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvpio.cpp fails until M2b implements HvPio.h.

#include "HvPio.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

uint32_t hvDecodePioBlock(const uint8_t *, uint32_t, HvPioNotifier *) { return kHvUnsupported; }

} // namespace RyzentoshCPUModel
