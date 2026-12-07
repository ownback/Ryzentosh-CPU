// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "PackagePower.h"

namespace RyzentoshCPUModel {

namespace {
constexpr uint64_t kNsPerSec = 1000ULL * 1000 * 1000;
}

uint32_t energyStatusUnit(uint64_t raplPowerUnitMsr) {
	return static_cast<uint32_t>((raplPowerUnitMsr >> 8) & 0x1F);
}

bool PackagePowerMeter::configure(uint64_t raplPowerUnitMsr) {
	*this = PackagePowerMeter {};
	uint32_t esu = energyStatusUnit(raplPowerUnitMsr);
	if (esu == 0)
		return false;   // the field is 5 bits wide, so > 31 can't happen
	esu_ = esu;
	// One full counter period is 2^32 / 2^ESU joules. At kMaxPlausibleMilliW it lasts
	// 2^(32 - ESU) * 1000 / kMaxPlausibleMilliW seconds.
	// Written as 2^(32-ESU) * (1e12 / kMaxPlausibleMilliW): at most 2^31 * 1e6, so it can't overflow for any ESU.
	static_assert((kNsPerSec * 1000) % kMaxPlausibleMilliW == 0, "exact ns-per-step scale");
	uint64_t periodNsAtMax = (1ULL << (32 - esu)) * ((kNsPerSec * 1000) / kMaxPlausibleMilliW);
	if (periodNsAtMax < kMinWindowNs) {
		// So fine a unit that the counter could wrap inside the minimum window (ESU > 25): no sample pair could be
		// trusted, so there is no power reading at all rather than a wrong one.
		esu_ = 0;
		return false;
	}
	maxWindowNs_ = periodNsAtMax < kMaxWindowCapNs ? periodNsAtMax : kMaxWindowCapNs;
	return true;
}

PackagePowerMeter::Outcome PackagePowerMeter::sample(uint32_t energyRaw, uint64_t nowNs, uint64_t asleepNs) {
	if (!configured())
		return Outcome::NotConfigured;

	bool slept = haveBaseline_ && (asleepNs > baseAsleepNs_ ? asleepNs - baseAsleepNs_ : baseAsleepNs_ - asleepNs) >
	                              kSleepToleranceNs;
	if (slept) {
		hasValue_ = false;
		milliwatts_ = 0;
	}
	if (!haveBaseline_ || slept || nowNs < baseNs_ || nowNs - baseNs_ > maxWindowNs_) {
		haveBaseline_ = true;
		baseRaw_ = energyRaw;
		baseNs_ = nowNs;
		baseAsleepNs_ = asleepNs;
		return Outcome::Baseline;
	}

	uint64_t windowNs = nowNs - baseNs_;
	if (windowNs < kMinWindowNs)
		return Outcome::TooSoon;

	// Unsigned 32-bit subtraction handles one wrap; the window bound above rules out two.
	uint64_t delta = static_cast<uint32_t>(energyRaw - baseRaw_);
	// delta < 2^32, so delta * 1e9 < 4.3e18 fits in 64 bits. stepsPerSec <= 2^32 * 1e9 / 1e8 = 4.3e10, so
	// stepsPerSec * 1000 fits as well.
	uint64_t stepsPerSec = (delta * kNsPerSec) / windowNs;
	uint64_t mw = (stepsPerSec * 1000 + (1ULL << (esu_ - 1))) >> esu_;

	baseRaw_ = energyRaw;
	baseNs_ = nowNs;
	baseAsleepNs_ = asleepNs;
	if (mw > kMaxPlausibleMilliW)
		return Outcome::Rejected;

	milliwatts_ = mw;
	hasValue_ = true;
	return Outcome::Updated;
}

} // namespace RyzentoshCPUModel
