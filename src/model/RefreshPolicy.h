// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// When RyzentoshCPU reads the hardware, and when it submits its keys to VirtualSMC. Pure logic, host-testable.
//
// Nothing is polled: a key read arms one refresh (no sooner than kMinRefreshIntervalNs after the last one). After a
// power baseline (first sample, gap, reset, sleep) exactly one follow-up refresh is scheduled, so a power window
// exists. The keys are submitted to VirtualSMC only once that first window has been tried, so PCPT never shows a
// placeholder at boot.

#pragma once

#include <stdint.h>

#include "PackagePower.h"

namespace RyzentoshCPUModel {

constexpr uint32_t kReadRefreshDelayMs   = 10;
constexpr uint64_t kMinRefreshIntervalNs = 100ULL * 1000 * 1000;
constexpr uint32_t kFollowUpDelayMs      = 500;

// Delay for the refresh a key read arms. lastRefreshNs == 0 means "never refreshed".
uint32_t readRefreshDelayMs(uint64_t lastRefreshNs, uint64_t nowNs);

class RefreshSequencer {
public:
	struct Step {
		bool armFollowUp;  // schedule one refresh kFollowUpDelayMs from now
		bool submitNow;    // submit the keys to VirtualSMC now (happens once)
	};

	// Call after every refresh with the power meter's outcome (NotConfigured when there is no power key).
	Step afterRefresh(PackagePowerMeter::Outcome outcome);

	// Call when an armFollowUp step couldn't be scheduled (the timer refused): the follow-up is dropped, and the keys
	// are submitted without a first window rather than never.
	Step followUpNotArmed();

	bool submitted() const { return submitted_; }

private:
	bool followUpPending_ {false};
	bool submitted_ {false};
};

} // namespace RyzentoshCPUModel
