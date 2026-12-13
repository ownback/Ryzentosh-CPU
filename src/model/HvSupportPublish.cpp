// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M1a STUB (ADR-0004 §3.2, ownback/Ryzentosh#92): the interface only. Every body returns a deliberately wrong value
// and calls no hook, so tests/host/test_hvpublish.cpp compiles and fails until M1b implements it.

#include "HvSupportPublish.h"

namespace RyzentoshCPUModel {

const char *hvPublishReasonString(HvPublishReason) { return "?"; }

bool hvDecodeSupportAddress(const uint8_t *, uint32_t, uint64_t, const HvSupportShapes &, uint64_t *address) {
	if (address != nullptr)
		*address = 0;
	return true;
}

HvWitnessVerdict hvCheckWitnesses(const HvSupportWitness &, int32_t) { return HvWitnessVerdict::Count; }

HvPublishResult hvPublishSupport(const HvPublishPlatform &, const HvSupportShapes &) {
	return {false, false, HvPublishReason::Count, 0, 0};
}

} // namespace RyzentoshCPUModel
