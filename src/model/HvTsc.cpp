// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The guest TSC (HvTsc.h; amdhv kext/Source/svm/TscOffset.hpp @ 627b9f1, PROVENANCE.md).

#include "HvTsc.h"
#include "HvVcpuIf.h"

namespace RyzentoshCPUModel {

uint64_t hvTscClock(uint64_t hostTsc, uint64_t tscBase, uint64_t clockLast) { return hostTsc - tscBase + clockLast; }

uint64_t hvTscOffset(uint64_t tscBase, uint64_t clockLast, uint64_t relative) {
	return (clockLast - tscBase) + relative;
}

uint64_t hvTscGuest(uint64_t hostTsc, uint64_t offset) { return hostTsc + offset; }

uint64_t hvTscSyncRelative(uint64_t tsc, uint64_t hostTsc, uint64_t tscBase, uint64_t clockLast) {
	return tsc - hvTscClock(hostTsc, tscBase, clockLast);
}

uint64_t hvTscZeroRelative(uint64_t clockNow) { return 0 - clockNow; }

bool hvTscRelativeApplies(uint64_t flags) { return (flags & kHvPendTscRelativeApply) != 0; }

bool hvTscRelativeApplies(uint64_t flags, uint64_t genAtEntry, uint64_t genNow) {
	return hvTscRelativeApplies(flags) && genAtEntry == genNow;
}

HvTscChoice hvTscChoose(uint64_t flags, uint64_t genAtEntry, uint64_t genNow, uint64_t appliedGen) {
	if (appliedGen != genNow)
		return HvTscChoice::Sync;
	if (hvTscRelativeApplies(flags, genAtEntry, genNow))
		return HvTscChoice::Relative;
	return HvTscChoice::None;
}

} // namespace RyzentoshCPUModel
