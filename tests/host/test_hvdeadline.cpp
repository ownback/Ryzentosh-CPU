// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.8 run_until deadlines and the VMX-preemption timer, both exit 52 (ruling 5 on the M2b checkpoint; M2b
// item 2d; src/model/HvDeadline.h). Written before the code.

#include "check.h"
#include "../../src/model/HvDeadline.h"
#include "../../src/model/HvVcpuIf.h"

using namespace RyzentoshCPUModel;

namespace {
constexpr uint64_t kTsc = 4200000000ull;   // 4.2 GHz
}

TEST(hvdeadline_timer_ticks_convert) {
	// One tick is 32 TSC cycles: 4.2e9 / 32 = 131.25 MHz, so 131250000 ticks are one second.
	CHECK_EQ(hvTimerTicksToNs(131250000ull, kTsc), 1000000000ull);
	CHECK_EQ(hvNsToTimerTicks(1000000000ull, kTsc), 131250000ull);
	CHECK_EQ(hvTimerTicksToNs(0, kTsc), 0u);
	CHECK_EQ(hvTimerTicksToNs(0xFFFFFFFFull, kTsc), 32723560342ull);   // the largest value, ~32.7 s
	CHECK_EQ(hvTimerTicksToNs(5, 0), kHvDeadlineForever);
	CHECK_EQ(hvNsToTimerTicks(5, 0), 0u);
	CHECK_EQ(hvTimerTicksToNs(~0ull, kTsc), kHvDeadlineForever);   // saturates
	CHECK_EQ(hvNsToTimerTicks(~0ull, 1ull << 40), ~0ull >> kHvPreemptionTimerRate);
}

TEST(hvdeadline_plan_run_has_no_deadline) {
	const HvRunStop s = hvRunStopPlan(false, 12345, 0, 0, 1000, kTsc);
	CHECK_EQ(s.deadline, kHvDeadlineForever);
	CHECK_EQ(s.timerAt, kHvDeadlineForever);
	CHECK_EQ(hvRunStopArmAt(s), kHvDeadlineForever);
	CHECK(hvRunStopCheck(s, ~0ull - 1) == HvStopVerdict::Run);
}

TEST(hvdeadline_plan_run_until_forever_arms_nothing) {
	const HvRunStop s = hvRunStopPlan(true, kHvDeadlineForever, 0, 0, 1000, kTsc);
	CHECK_EQ(hvRunStopArmAt(s), kHvDeadlineForever);
}

TEST(hvdeadline_deadline_exit_52_only_once_passed) {
	const HvRunStop s = hvRunStopPlan(true, 5000, 0, 0, 1000, kTsc);
	CHECK_EQ(hvRunStopArmAt(s), 5000u);
	CHECK(hvRunStopCheck(s, 4999) == HvStopVerdict::Run);   // a stale callout doesn't end the run
	CHECK(hvRunStopCheck(s, 5000) == HvStopVerdict::DeadlineExpired);
}

TEST(hvdeadline_timer_zero_stops_before_the_guest_runs) {
	const HvRunStop s = hvRunStopPlan(false, 0, kVmxPinPreemptionTimer, 0, 1000, kTsc);
	CHECK_EQ(s.timerAt, 1000u);
	CHECK(hvRunStopCheck(s, 1000) == HvStopVerdict::TimerExpired);
}

TEST(hvdeadline_timer_only_with_the_pin_control) {
	CHECK_EQ(hvRunStopPlan(false, 0, 0, 100, 1000, kTsc).timerAt, kHvDeadlineForever);
	const HvRunStop s = hvRunStopPlan(false, 0, kVmxPinPreemptionTimer, 131250, 1000, kTsc);   // 1 ms
	CHECK_EQ(s.timerAt, 1001000u);
	CHECK_EQ(hvRunStopArmAt(s), 1001000u);
}

TEST(hvdeadline_earlier_stop_wins_and_timer_reported_first) {
	const HvRunStop s = hvRunStopPlan(true, 2000, kVmxPinPreemptionTimer, 131250, 1000, kTsc);
	CHECK_EQ(hvRunStopArmAt(s), 2000u);
	CHECK(hvRunStopCheck(s, 2000) == HvStopVerdict::DeadlineExpired);
	CHECK(hvRunStopCheck(s, 1001000) == HvStopVerdict::TimerExpired);
}

TEST(hvdeadline_timer_left_for_the_save_control) {
	const HvRunStop s = hvRunStopPlan(false, 0, kVmxPinPreemptionTimer, 131250, 1000, kTsc);
	CHECK_EQ(hvRunStopTimerLeft(s, 1000, kTsc), 131250u);
	CHECK_EQ(hvRunStopTimerLeft(s, 501000, kTsc), 65625u);
	CHECK_EQ(hvRunStopTimerLeft(s, 1001000, kTsc), 0u);
	CHECK_EQ(hvRunStopTimerLeft(hvRunStopPlan(false, 0, 0, 5, 0, kTsc), 0, kTsc), 0u);
}
