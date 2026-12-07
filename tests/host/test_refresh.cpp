// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "check.h"
#include "../../src/model/RefreshPolicy.h"

using namespace RyzentoshCPUModel;
using O = PackagePowerMeter::Outcome;

namespace {
constexpr uint64_t kMs = 1000ULL * 1000;
}

TEST(read_delay_throttles_to_min_interval) {
	CHECK_EQ(readRefreshDelayMs(0, 5000 * kMs), kReadRefreshDelayMs);           // never refreshed
	CHECK_EQ(readRefreshDelayMs(1000 * kMs, 1500 * kMs), kReadRefreshDelayMs);  // 500 ms old
	CHECK_EQ(readRefreshDelayMs(1000 * kMs, 1100 * kMs), kReadRefreshDelayMs);  // exactly the interval
	CHECK_EQ(readRefreshDelayMs(1000 * kMs, 1030 * kMs), 70u);                  // 30 ms old: wait 70 ms
	CHECK_EQ(readRefreshDelayMs(1000 * kMs, 1000 * kMs + 99 * kMs + 1), kReadRefreshDelayMs);  // < 1 ms left
	CHECK_EQ(readRefreshDelayMs(2000 * kMs, 1000 * kMs), kReadRefreshDelayMs);  // clock went backwards
}

TEST(boot_with_power_submits_after_the_follow_up) {
	RefreshSequencer s;
	auto st = s.afterRefresh(O::Baseline);        // start(): first sample
	CHECK(st.armFollowUp);
	CHECK(!st.submitNow);
	st = s.afterRefresh(O::Updated);              // the follow-up produced a window
	CHECK(!st.armFollowUp);
	CHECK(st.submitNow);
	CHECK(s.submitted());
	st = s.afterRefresh(O::Updated);              // later reads
	CHECK(!st.armFollowUp);
	CHECK(!st.submitNow);
}

TEST(boot_without_power_submits_at_once) {
	RefreshSequencer s;
	auto st = s.afterRefresh(O::NotConfigured);
	CHECK(!st.armFollowUp);
	CHECK(st.submitNow);
}

TEST(follow_up_never_chains) {
	RefreshSequencer s;
	CHECK(s.afterRefresh(O::Baseline).armFollowUp);
	auto st = s.afterRefresh(O::Rejected);        // the follow-up itself failed: no second follow-up
	CHECK(!st.armFollowUp);
	CHECK(st.submitNow);                           // submit anyway; PCPT reads "not readable" until a window
	CHECK(s.afterRefresh(O::Baseline).armFollowUp);  // a later baseline (e.g. after wake) gets its own follow-up
	CHECK(!s.afterRefresh(O::TooSoon).armFollowUp);
}

TEST(too_soon_follow_up_does_not_rearm) {
	RefreshSequencer s;
	s.afterRefresh(O::NotConfigured);
	CHECK(s.afterRefresh(O::Baseline).armFollowUp);
	CHECK(!s.afterRefresh(O::TooSoon).armFollowUp);
	CHECK(!s.afterRefresh(O::TooSoon).armFollowUp);
}

TEST(baseline_during_follow_up_gets_no_second_follow_up) {
	// A sleep while the follow-up is pending: the follow-up itself becomes a baseline. By the never-chain rule it
	// arms nothing; the next key read produces the window (PCPT reads "not readable" until then). Documented, benign.
	RefreshSequencer s;
	s.afterRefresh(O::NotConfigured);
	CHECK(s.afterRefresh(O::Baseline).armFollowUp);
	CHECK(!s.afterRefresh(O::Baseline).armFollowUp);
	CHECK(!s.afterRefresh(O::Updated).armFollowUp);
}

TEST(unarmed_follow_up_still_submits) {
	RefreshSequencer s;
	CHECK(s.afterRefresh(O::Baseline).armFollowUp);
	auto st = s.followUpNotArmed();               // the timer refused: submit now rather than never
	CHECK(st.submitNow);
	CHECK(!st.armFollowUp);
	CHECK(!s.followUpNotArmed().submitNow);       // once only
	CHECK(s.afterRefresh(O::Baseline).armFollowUp);  // nothing is left pending
}
