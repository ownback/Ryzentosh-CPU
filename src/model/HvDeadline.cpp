// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// Run stops for time (HvDeadline.h; amdhv policy/RunDeadline.hpp @ 627b9f1, PROVENANCE.md).

#include "HvDeadline.h"

#include "HvVcpuIf.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint64_t kNsPerSec = 1000000000ull;

// a * b / c without 128-bit arithmetic, saturating at ~0. b, c <= 2^40 (frequencies and kNsPerSec).
uint64_t mulDiv(uint64_t a, uint64_t b, uint64_t c) {
	const uint64_t q = a / c, r = a % c;   // a = q*c + r: a*b/c = q*b + r*b/c, r*b < 2^80 is split again
	if (q != 0 && b > ~0ull / q)
		return ~0ull;
	uint64_t hi = q * b;
	// r < c <= 2^40 and b <= 2^40: r*b may exceed 2^64; split b into 2^20 halves.
	const uint64_t bHi = b >> 20, bLo = b & 0xFFFFF;
	const uint64_t t1 = r * bHi;              // < 2^60
	const uint64_t t1q = t1 / c, t1r = t1 % c;
	const uint64_t t2 = (t1r << 20) + r * bLo;   // < 2^61 + 2^60
	const uint64_t lo = (t1q << 20) + t2 / c;
	if (lo > ~0ull - hi)
		return ~0ull;
	return hi + lo;
}

uint64_t addSat(uint64_t a, uint64_t b) { return b > ~0ull - a ? ~0ull : a + b; }

} // namespace

uint64_t hvTimerTicksToNs(uint64_t ticks, uint64_t tscHz) {
	if (tscHz == 0)
		return kHvDeadlineForever;
	if (ticks > (~0ull >> kHvPreemptionTimerRate))
		return kHvDeadlineForever;
	return mulDiv(ticks << kHvPreemptionTimerRate, kNsPerSec, tscHz);
}

uint64_t hvNsToTimerTicks(uint64_t ns, uint64_t tscHz) {
	if (tscHz == 0)
		return 0;
	return mulDiv(ns, tscHz, kNsPerSec) >> kHvPreemptionTimerRate;
}

HvRunStop hvRunStopPlan(bool until, uint64_t deadline, uint32_t pin, uint64_t timerValue, uint64_t now,
                        uint64_t tscHz) {
	HvRunStop s = {kHvDeadlineForever, kHvDeadlineForever};
	if (until)
		s.deadline = deadline;
	if ((pin & kVmxPinPreemptionTimer) != 0)
		s.timerAt = addSat(now, hvTimerTicksToNs(timerValue & 0xFFFFFFFFull, tscHz));
	return s;
}

uint64_t hvRunStopArmAt(const HvRunStop &s) { return s.timerAt < s.deadline ? s.timerAt : s.deadline; }

HvStopVerdict hvRunStopCheck(const HvRunStop &s, uint64_t now) {
	if (s.timerAt != kHvDeadlineForever && now >= s.timerAt)
		return HvStopVerdict::TimerExpired;
	if (s.deadline != kHvDeadlineForever && now >= s.deadline)
		return HvStopVerdict::DeadlineExpired;
	return HvStopVerdict::Run;
}

uint64_t hvRunStopTimerLeft(const HvRunStop &s, uint64_t now, uint64_t tscHz) {
	if (s.timerAt == kHvDeadlineForever || now >= s.timerAt)
		return 0;
	const uint64_t left = hvNsToTimerTicks(s.timerAt - now, tscHz);
	return left > 0xFFFFFFFFull ? 0xFFFFFFFFull : left;
}

} // namespace RyzentoshCPUModel
