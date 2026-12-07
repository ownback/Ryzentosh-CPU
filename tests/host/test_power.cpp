// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "check.h"
#include "../../src/model/PackagePower.h"

using namespace RyzentoshCPUModel;

namespace {
constexpr uint64_t kMs = 1000ULL * 1000;
constexpr uint64_t kSec = 1000 * kMs;
// A typical Zen RAPL_PWR_UNIT: ESU = 16 (15.26 µJ), plus time and power units in the other fields.
constexpr uint64_t kPwrUnitEsu16 = 0x000A1003;
// Counter steps for `mj` millijoules at ESU 16.
constexpr uint32_t steps16(uint64_t mj) { return static_cast<uint32_t>((mj << 16) / 1000); }
} // namespace

TEST(esu_field) {
	CHECK_EQ(energyStatusUnit(kPwrUnitEsu16), 16u);
	CHECK_EQ(energyStatusUnit(0x1F00), 31u);
	CHECK_EQ(energyStatusUnit(0x00FF), 0u);
}

TEST(rapl_cpuid_bit) {
	CHECK(cpuidHasRapl(1u << 14));
	CHECK(!cpuidHasRapl(~(1u << 14)));
}

TEST(unconfigured_meter_does_nothing) {
	PackagePowerMeter m;
	CHECK(m.configure(0) == false);
	CHECK(m.sample(123, kSec) == PackagePowerMeter::Outcome::NotConfigured);
	CHECK(!m.hasValue());
}

TEST(wrap_safe_window_at_esu16) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	// 2^16 J per counter period at 1000 W = 65.536 s.
	CHECK_EQ(m.maxWindowNs(), 65536ULL * kMs);
	// ESU 1: the period is so long that the cap applies.
	CHECK(m.configure(0x0100));
	CHECK_EQ(m.maxWindowNs(), PackagePowerMeter::kMaxWindowCapNs);
}

TEST(steady_power) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	uint32_t e = 1000000;
	uint64_t t = 5 * kSec;
	CHECK(m.sample(e, t) == PackagePowerMeter::Outcome::Baseline);
	CHECK(!m.hasValue());
	e += steps16(45000);          // 45 J over 1 s = 45 W
	t += kSec;
	CHECK(m.sample(e, t) == PackagePowerMeter::Outcome::Updated);
	CHECK(m.hasValue());
	CHECK(m.milliwatts() >= 44999 && m.milliwatts() <= 45001);
	e += steps16(80500);          // 161 W over 0.5 s
	t += 500 * kMs;
	CHECK(m.sample(e, t) == PackagePowerMeter::Outcome::Updated);
	CHECK(m.milliwatts() >= 160999 && m.milliwatts() <= 161001);
}

TEST(counter_wrap_is_handled) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	uint32_t e = 0xFFFFFFFFu - steps16(10000);   // 10 J before the wrap
	CHECK(m.sample(e, kSec) == PackagePowerMeter::Outcome::Baseline);
	e += steps16(30000);                         // wraps; 30 J over 2 s = 15 W
	CHECK(m.sample(e, 3 * kSec) == PackagePowerMeter::Outcome::Updated);
	CHECK(m.milliwatts() >= 14999 && m.milliwatts() <= 15001);
}

TEST(too_soon_keeps_baseline) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	CHECK(m.sample(0, kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(1000), kSec + 50 * kMs) == PackagePowerMeter::Outcome::TooSoon);
	// The baseline is still t = 1 s, so this window is 200 ms: 10 J / 0.2 s = 50 W.
	CHECK(m.sample(steps16(10000), kSec + 200 * kMs) == PackagePowerMeter::Outcome::Updated);
	CHECK(m.milliwatts() >= 49999 && m.milliwatts() <= 50001);
}

TEST(long_gap_rebaselines_and_keeps_old_value) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	CHECK(m.sample(0, kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(20000), 2 * kSec) == PackagePowerMeter::Outcome::Updated);   // 20 W
	// 100 s later: longer than the wrap-safe 65.5 s window, the delta can't be trusted.
	CHECK(m.sample(steps16(25000), 102 * kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.hasValue());
	CHECK(m.milliwatts() >= 19999 && m.milliwatts() <= 20001);
	CHECK(m.sample(steps16(25000) + steps16(30000), 103 * kSec) == PackagePowerMeter::Outcome::Updated);
	CHECK(m.milliwatts() >= 29999 && m.milliwatts() <= 30001);
}

TEST(counter_reset_is_rejected) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	CHECK(m.sample(steps16(500000), kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(540000), 2 * kSec) == PackagePowerMeter::Outcome::Updated);  // 40 W
	// The counter went back to near zero (e.g. reset across sleep): the unsigned delta is ~2^32 steps in 1 s.
	CHECK(m.sample(steps16(100), 3 * kSec) == PackagePowerMeter::Outcome::Rejected);
	CHECK(m.milliwatts() >= 39999 && m.milliwatts() <= 40001);
	// Re-baselined at the reset value, so the next sample is good again.
	CHECK(m.sample(steps16(100) + steps16(35000), 4 * kSec) == PackagePowerMeter::Outcome::Updated);
	CHECK(m.milliwatts() >= 34999 && m.milliwatts() <= 35001);
}

TEST(sleep_inside_window_rebaselines) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	uint64_t asleep = 7 * kSec;    // the system already slept 7 s before this baseline
	CHECK(m.sample(steps16(1000), kSec, asleep) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(31000), 2 * kSec, asleep + 2 * kMs) == PackagePowerMeter::Outcome::Updated);  // 30 W; jitter ok
	// The system sleeps 1 h. The absolute clock doesn't move, the asleep total does. The counter came back above the
	// baseline: 9 J over 0.2 s would be a plausible but wrong 45 W. It is a fresh baseline instead, the old value gone.
	asleep += 3600 * kSec;
	CHECK(m.sample(steps16(40000), 2 * kSec + 200 * kMs, asleep) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.configured());
	CHECK(!m.hasValue());
	CHECK(m.sample(steps16(60000), 3 * kSec + 200 * kMs, asleep) == PackagePowerMeter::Outcome::Updated);  // 20 W
	CHECK(m.milliwatts() >= 19999 && m.milliwatts() <= 20001);
}

TEST(sleep_is_detected_before_too_soon) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	CHECK(m.sample(0, kSec, 0) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(20000), 2 * kSec, 0) == PackagePowerMeter::Outcome::Updated);
	// 10 ms of absolute time, but a sleep in between: not "too soon", a re-baseline.
	CHECK(m.sample(steps16(20000), 2 * kSec + 10 * kMs, 30 * kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(!m.hasValue());
}

TEST(drop_after_failed_read) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	CHECK(m.sample(0, kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(25000), 2 * kSec) == PackagePowerMeter::Outcome::Updated);   // 25 W
	m.drop();                                   // the MSR read failed
	CHECK(m.configured());
	CHECK(!m.hasValue());
	CHECK(m.sample(steps16(30000), 3 * kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(70000), 4 * kSec) == PackagePowerMeter::Outcome::Updated);   // 40 W
	CHECK(m.milliwatts() >= 39999 && m.milliwatts() <= 40001);
}

TEST(clock_going_backwards_rebaselines) {
	PackagePowerMeter m;
	CHECK(m.configure(kPwrUnitEsu16));
	CHECK(m.sample(0, 10 * kSec) == PackagePowerMeter::Outcome::Baseline);
	CHECK(m.sample(steps16(1000), 9 * kSec) == PackagePowerMeter::Outcome::Baseline);
}

TEST(units_too_fine_are_refused) {
	PackagePowerMeter m;
	// ESU 26..31: one counter period is <= 64 J, which 1000 W burns in < 100 ms.
	CHECK(!m.configure(0x1A00));
	CHECK(!m.configure(0x1F00));
	CHECK(!m.configured());
	// ESU 25: 128 J per period = 128 ms at 1000 W, just above the minimum window.
	CHECK(m.configure(0x1900));
	CHECK_EQ(m.maxWindowNs(), 128ULL * kMs);
}

TEST(max_delta_does_not_overflow) {
	PackagePowerMeter m;
	CHECK(m.configure(0x1900));     // ESU 25: the finest accepted unit
	CHECK(m.sample(0, kSec) == PackagePowerMeter::Outcome::Baseline);
	// Full 32-bit delta in the minimum window: the largest intermediate product the arithmetic sees.
	// 2^32 / 2^25 J = 128 J over 0.1 s = 1280 W: implausible, rejected, not wrapped into a small number.
	CHECK(m.sample(0xFFFFFFFFu, kSec + PackagePowerMeter::kMinWindowNs) == PackagePowerMeter::Outcome::Rejected);
	CHECK(!m.hasValue());
	// 50 J (2^25 * 50 steps) in 0.1 s = 500 W: accepted.
	CHECK(m.sample(0xFFFFFFFFu + (50u << 25), kSec + 2 * PackagePowerMeter::kMinWindowNs) ==
	      PackagePowerMeter::Outcome::Updated);
	CHECK(m.milliwatts() >= 499999 && m.milliwatts() <= 500001);
}
