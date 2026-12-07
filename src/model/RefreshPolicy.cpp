// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "RefreshPolicy.h"

namespace RyzentoshCPUModel {

uint32_t readRefreshDelayMs(uint64_t lastRefreshNs, uint64_t nowNs) {
	if (lastRefreshNs == 0 || nowNs < lastRefreshNs)
		return kReadRefreshDelayMs;
	uint64_t age = nowNs - lastRefreshNs;
	if (age >= kMinRefreshIntervalNs)
		return kReadRefreshDelayMs;
	uint64_t waitMs = (kMinRefreshIntervalNs - age + 999999) / 1000000;  // round up
	return waitMs > kReadRefreshDelayMs ? static_cast<uint32_t>(waitMs) : kReadRefreshDelayMs;
}

RefreshSequencer::Step RefreshSequencer::afterRefresh(PackagePowerMeter::Outcome outcome) {
	Step step {false, false};
	bool needWindow = outcome == PackagePowerMeter::Outcome::Baseline ||
	                  outcome == PackagePowerMeter::Outcome::Rejected;
	if (needWindow && !followUpPending_) {
		followUpPending_ = true;
		step.armFollowUp = true;
	} else {
		// Either a window was produced, or this was the follow-up itself: never chain a second follow-up.
		followUpPending_ = false;
	}
	if (!submitted_ && !followUpPending_) {
		submitted_ = true;
		step.submitNow = true;
	}
	return step;
}

RefreshSequencer::Step RefreshSequencer::followUpNotArmed() {
	Step step {false, false};
	followUpPending_ = false;
	if (!submitted_) {
		submitted_ = true;
		step.submitNow = true;
	}
	return step;
}

} // namespace RyzentoshCPUModel
