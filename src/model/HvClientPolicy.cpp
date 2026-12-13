// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvpolicy.cpp fails until M2b implements HvClientPolicy.h.

#include "HvClientPolicy.h"

namespace RyzentoshCPUModel {

const char *hvEntitlementName(HvEntitlement) { return ""; }

uint32_t hvVmCreateCheck(const HvVmCreatePlatform &, HvVmCreateArgs *) { return kHvUnsupported; }

} // namespace RyzentoshCPUModel
