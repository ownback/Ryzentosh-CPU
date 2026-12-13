// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.2, §3.2.2 condition 6, criteria 2, 3 and 9, and T16: RyzentoshCPUHV's start() as a state machine over
// the fake kernel of hvfake.h. Every failure is fail-closed: exactly one fault line, kern.hv_support left 0, and the
// kext unloadable only until the task table is registered. Ruling 5 (PR CPU#14): start() ends at "registered, publish
// scheduled"; the publish is hvDeferredPublish, the thread call's body, driven here directly.

#include <cstring>

#include "check.h"
#include "hvfake.h"
#include "../../src/model/HvStart.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;
using namespace hvfake;

namespace {

World g;
int gDummyVnode;
void *const kVnode = &gDummyVnode;

HvStartResult start() { return hvStart(startPlatform(g)); }

// The thread call that start() scheduled.
HvPublishResult publishLater(const HvSupportShapes &shapes = kHvSupportShapes) {
	return hvDeferredPublish(startPlatform(g), publishPlatform(g), shapes);
}

bool seqIs(const Call *expected, int n) {
	if (g.seqLen != n)
		return false;
	for (int i = 0; i < n; i++)
		if (g.seq[i] != expected[i])
			return false;
	return true;
}

// The start-side calls only, in order (the publish's own hooks dropped except its first).
int startSeq(Call *out, int max) {
	int n = 0;
	for (int i = 0; i < g.seqLen && n < max; i++)
		if (g.seq[i] < PubAddress || g.seq[i] == PubAddress)
			out[n++] = g.seq[i];
	return n;
}

int undoCalls() {
	return g.calls[FreeRegistries] + g.calls[ReleaseCallbacks] + g.calls[FreeCommpage] +
	       g.calls[UnregisterSysctls] + g.calls[RemoveProperties];
}

// T16 and every refused publish: start() returned true, the tables stay, unload refused, nothing written, one fault.
void checkPublishRefused(const HvStartResult &r, const HvPublishResult &p, HvPublishReason reason) {
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::None);
	CHECK(r.trapsRegistered);
	CHECK(!r.taskTrapsDisabled);
	CHECK(r.publishScheduled);
	CHECK(!p.published);
	CHECK(p.reason == reason);
	CHECK(!hvUnloadAllowed(r));
	CHECK_EQ(g.stores, 0);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::PublishRefused);
	CHECK(g.lastFault.publishReason == reason);
	CHECK_EQ(g.publishResults, 1);
	CHECK(!g.lastPublish.published && g.lastPublish.reason == reason);
	CHECK_EQ(g.calls[SchedulePublish], 1);
	CHECK_EQ(g.calls[RegisterService], 1);
	CHECK_EQ(g.calls[SetTaskTraps], 1);
	CHECK_EQ(g.calls[SetThreadTraps], 1);
	CHECK_EQ(undoCalls(), 0);
	CHECK_EQ(g.calls[DisableTaskTraps], 0);
}

} // namespace

TEST(hvstart_success_order_and_publish) {
	reset(g);
	const HvStartResult r = start();
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::None);
	CHECK(r.trapsRegistered);
	CHECK(!r.taskTrapsDisabled);
	CHECK(r.publishScheduled);
	CHECK_EQ(publishCalls(g), 0);   // scheduled, not run: start() itself never publishes
	CHECK_EQ(g.publishResults, 0);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 0);
	CHECK(!hvUnloadAllowed(r));
	static const Call kOrder[] = {AllocRegistries, SetCallbacks, AllocCommpage, RegisterSysctls, SetProperties,
	                              SetTaskTraps, SetThreadTraps, SchedulePublish, RegisterService};
	Call got[32];
	const int n = startSeq(got, 32);
	constexpr int kN = static_cast<int>(sizeof kOrder / sizeof kOrder[0]);
	CHECK_EQ(n, kN);
	bool same = n == kN;
	for (int i = 0; same && i < kN; i++)
		same = got[i] == kOrder[i];
	CHECK(same);
	CHECK_EQ(undoCalls(), 0);
	// Then the thread call.
	const HvPublishResult p = publishLater();
	CHECK(p.published && p.ordered);
	CHECK_EQ(g.var, 1);
	CHECK_EQ(faultCount(g), 0);
	CHECK_EQ(g.publishResults, 1);
	CHECK(g.lastPublish.published);
}

TEST(hvstart_failure_before_the_task_table_unwinds_in_reverse) {
	struct Case {
		Call fails;
		HvStartStep step;
		Call undo[5];
		int undoCount;
	};
	static const Case kCases[] = {
		{AllocRegistries, HvStartStep::Registries, {}, 0},
		{SetCallbacks, HvStartStep::Callbacks, {FreeRegistries}, 1},
		{AllocCommpage, HvStartStep::Commpage, {ReleaseCallbacks, FreeRegistries}, 2},
		{RegisterSysctls, HvStartStep::Sysctls, {FreeCommpage, ReleaseCallbacks, FreeRegistries}, 3},
		{SetProperties, HvStartStep::Properties, {UnregisterSysctls, FreeCommpage, ReleaseCallbacks, FreeRegistries}, 4},
		{SetTaskTraps, HvStartStep::TaskTraps,
		 {RemoveProperties, UnregisterSysctls, FreeCommpage, ReleaseCallbacks, FreeRegistries}, 5},
	};
	for (const Case &k : kCases) {
		reset(g);
		g.fail[k.fails] = true;
		const HvStartResult r = start();
		CHECK(!r.started);
		CHECK(r.failed == k.step);
		CHECK(!r.trapsRegistered);
		CHECK(hvUnloadAllowed(r));
		CHECK_EQ(faultCount(g), 1);
		CHECK(g.lastFault.event == HvLogEvent::StartFailed);
		CHECK(g.lastFault.step == k.step);
		CHECK_EQ(g.stores, 0);
		CHECK_EQ(g.var, 0);
		CHECK_EQ(publishCalls(g), 0);
		CHECK_EQ(g.calls[SetThreadTraps], 0);
		CHECK_EQ(g.calls[RegisterService], 0);
		CHECK_EQ(g.calls[PublishResultCall], 0);
		CHECK_EQ(undoCalls(), k.undoCount);
		// Exactly: every step up to the failed one, in order, then the undo of the earlier steps in reverse.
		static const Call kForward[6] = {AllocRegistries, SetCallbacks, AllocCommpage, RegisterSysctls, SetProperties,
		                                 SetTaskTraps};
		Call expected[16];
		int n = 0;
		for (int i = 0; i < 6; i++) {
			expected[n++] = kForward[i];
			if (kForward[i] == k.fails)
				break;
		}
		for (int i = 0; i < k.undoCount; i++)
			expected[n++] = k.undo[i];
		CHECK(seqIs(expected, n));
	}
}

TEST(hvstart_thread_table_failure_keeps_the_task_table) {
	reset(g);
	g.fail[SetThreadTraps] = true;
	const HvStartResult r = start();
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::ThreadTraps);
	CHECK(r.trapsRegistered);
	CHECK(r.taskTrapsDisabled);
	CHECK(!hvUnloadAllowed(r));
	CHECK_EQ(g.calls[DisableTaskTraps], 1);
	CHECK_EQ(undoCalls(), 0);
	CHECK_EQ(publishCalls(g), 0);
	CHECK(!r.publishScheduled);
	CHECK_EQ(g.stores, 0);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::ThreadTrapsFailed);
	CHECK(g.lastFault.step == HvStartStep::ThreadTraps);
	// And the task traps then answer HV_ERROR (HvTraps.h).
	const HvTrapVerdict v = hvCheckTrap(HvTrapKind::Task, 0, nullptr, r.taskTrapsDisabled);
	CHECK(!v.proceed && v.result == kHvError);
}

TEST(hvstart_t16a_shape) {
	reset(g);
	uint8_t expected[12];
	std::memcpy(expected, kHvSupportFrameBytes, sizeof expected);
	expected[1] = 0x49;   // the decoder expects one byte of the frame form changed
	const HvSupportShapes changed = {{expected, 12, 6}, kHvSupportShapes.frameless};
	const HvStartResult r = start();
	checkPublishRefused(r, publishLater(changed), HvPublishReason::Shape);
}

TEST(hvstart_t16b_bounds) {
	reset(g);
	g.sectAddr = 0xffffff8000a00000ull;   // __DATA,__data instead of __DATA,__common
	g.sectSize = 0x80000;
	const HvStartResult r = start();
	checkPublishRefused(r, publishLater(), HvPublishReason::Bounds);
}

TEST(hvstart_t16c_root_mounted) {
	reset(g);
	g.roots[0] = kVnode;   // the thread call runs after the root mount
	g.roots[1] = kVnode;
	const HvStartResult r = start();
	checkPublishRefused(r, publishLater(), HvPublishReason::RootMounted);
	CHECK_EQ(g.putCalls, 1);
}

TEST(hvstart_publish_readback_failure_stays_started) {
	reset(g);
	g.oidAddr = kVarAddr + 4;
	const HvStartResult r = start();
	const HvPublishResult p = publishLater();
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::None);
	CHECK(r.trapsRegistered);
	CHECK(!hvUnloadAllowed(r));
	CHECK(p.reason == HvPublishReason::ReadBack);
	CHECK_EQ(g.stores, 2);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK_EQ(g.calls[RegisterService], 1);
	CHECK_EQ(g.publishResults, 1);
}

TEST(hvstart_publish_not_ordered_is_not_a_failure) {
	reset(g);
	g.roots[1] = kVnode;
	const HvStartResult r = start();
	const HvPublishResult p = publishLater();
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::None);
	CHECK(p.published);
	CHECK(!p.ordered);
	CHECK_EQ(g.var, 1);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::NotOrdered);
	CHECK(!hvUnloadAllowed(r));
}

TEST(hvstart_thread_table_failure_publishes_nothing) {
	// Ruling 6: nothing scheduled or published, hv_support stays 0, exactly one fault line, reason "thread-traps".
	reset(g);
	g.fail[SetThreadTraps] = true;
	const HvStartResult r = start();
	CHECK(r.started);
	CHECK(!r.publishScheduled);
	CHECK_EQ(g.calls[SchedulePublish], 0);
	CHECK_EQ(g.publishResults, 0);
	CHECK_EQ(publishCalls(g), 0);
	CHECK_EQ(g.stores, 0);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::ThreadTrapsFailed);
	const char *reason = hvStartStepString(g.lastFault.step);
	CHECK(reason != nullptr && std::strcmp(reason, "thread-traps") == 0);
	CHECK_EQ(g.calls[RegisterService], 1);   // the service keeps the category
}

TEST(hvstart_unload_allowed_only_before_the_tables) {
	const HvStartResult never = {};
	CHECK(hvUnloadAllowed(never));
	reset(g);
	const HvStartResult ok = start();
	CHECK(ok.trapsRegistered);
	CHECK(!hvUnloadAllowed(ok));
}

// F4: the gate the adapter holds. Refused from the moment hv_set_traps(TASK) is called, before it returns.
TEST(hvstart_unload_gate_states) {
	HvTrapsGate gate = HvTrapsGate::Open;   // probe declined, or start() not yet at the tables
	CHECK(hvUnloadAllowed(gate));
	gate = HvTrapsGate::Registering;        // inside hv_set_traps(TASK): a trap may already run
	CHECK(!hvUnloadAllowed(gate));
	CHECK(hvTrapsGateAfter(true) == HvTrapsGate::Registered);
	CHECK(!hvUnloadAllowed(hvTrapsGateAfter(true)));
	CHECK(hvTrapsGateAfter(false) == HvTrapsGate::Open);   // the call failed: start() unwinds, unload allowed
	CHECK(hvUnloadAllowed(hvTrapsGateAfter(false)));
	// The same answer as the result-based gate.
	reset(g);
	const HvStartResult ok = start();
	CHECK(hvUnloadAllowed(hvTrapsGateAfter(ok.trapsRegistered)) == hvUnloadAllowed(ok));
	reset(g);
	g.fail[SetTaskTraps] = true;
	const HvStartResult bad = start();
	CHECK(hvUnloadAllowed(hvTrapsGateAfter(bad.trapsRegistered)) == hvUnloadAllowed(bad));
}

// F7: a start that failed before the tables runs once per boot. A second probe declines and a second start calls no
// hook: one fault line, one set of callbacks, commpage and sysctls, however often IOResources re-registers.
TEST(hvstart_once_per_boot_after_failure) {
	static const Call kFailAt[] = {AllocRegistries, SetCallbacks, AllocCommpage, RegisterSysctls, SetProperties,
	                               SetTaskTraps};
	for (Call at : kFailAt) {
		reset(g);
		g.fail[at] = true;
		uint8_t latch = 0;
		CHECK(hvStartLatchAllowsProbe(&latch));
		const HvStartResult first = hvStartOnce(&latch, startPlatform(g));
		CHECK(!first.started);
		CHECK(!first.skipped);
		CHECK_EQ(faultCount(g), 1);
		const int seqAfterFirst = g.seqLen;
		CHECK(!hvStartLatchAllowsProbe(&latch));
		for (int again = 0; again < 3; again++) {
			const HvStartResult r = hvStartOnce(&latch, startPlatform(g));
			CHECK(!r.started);
			CHECK(r.skipped);
			CHECK(!r.trapsRegistered);
		}
		CHECK_EQ(g.seqLen, seqAfterFirst);   // no hook called again
		CHECK_EQ(faultCount(g), 1);
		CHECK_EQ(g.calls[AllocRegistries], 1);
		CHECK(g.calls[SetCallbacks] <= 1);
		CHECK(g.calls[AllocCommpage] <= 1);
		CHECK(g.calls[RegisterSysctls] <= 1);
	}
}

TEST(hvstart_once_per_boot_after_success) {
	reset(g);
	uint8_t latch = 0;
	const HvStartResult first = hvStartOnce(&latch, startPlatform(g));
	CHECK(first.started);
	CHECK(!first.skipped);
	CHECK(!hvStartLatchAllowsProbe(&latch));   // the category is taken; a second instance never starts
	const int seqAfterFirst = g.seqLen;
	const HvStartResult again = hvStartOnce(&latch, startPlatform(g));
	CHECK(!again.started);
	CHECK(again.skipped);
	CHECK_EQ(g.seqLen, seqAfterFirst);
	CHECK_EQ(g.calls[SetTaskTraps], 1);
}

TEST(hvstart_step_strings) {
	static const char *const kNames[kHvStartStepCount] = {
		"none", "registries", "callbacks", "commpage", "sysctls", "properties", "task-traps", "thread-traps",
		"publish", "register-service",
	};
	for (uint32_t i = 0; i < kHvStartStepCount; i++) {
		const char *s = hvStartStepString(static_cast<HvStartStep>(i));
		CHECK(s != nullptr && std::strcmp(s, kNames[i]) == 0);
	}
}
