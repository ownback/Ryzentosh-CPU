// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M1a STUB (ADR-0004 §4.2, §3.2.2, ownback/Ryzentosh#92): the interface only. Every body returns a deliberately wrong
// value and calls no hook, so tests/host/test_hvstart.cpp compiles and fails until M1b implements it.

#include "HvStart.h"

namespace RyzentoshCPUModel {

const char *hvStartStepString(HvStartStep) { return "?"; }

HvStartResult hvStart(const HvStartPlatform &, const HvPublishPlatform &, const HvSupportShapes &) {
	HvStartResult r = {};
	r.failed = HvStartStep::Count;
	r.publish.reason = HvPublishReason::Count;
	return r;
}

bool hvUnloadAllowed(const HvStartResult &) { return true; }

} // namespace RyzentoshCPUModel
