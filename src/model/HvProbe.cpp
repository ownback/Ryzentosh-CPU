// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M1a STUB (ADR-0004 §4.2, ownback/Ryzentosh#92): the interface only. Every body returns a deliberately wrong value
// so tests/host/test_hvprobe.cpp compiles and fails until M1b implements it.

#include "HvProbe.h"

namespace RyzentoshCPUModel {

const char *hvProbeReasonString(HvProbeReason) { return "?"; }

HvProbeReason hvProbe(const HvCpuInfo &) { return HvProbeReason::Count; }

} // namespace RyzentoshCPUModel
