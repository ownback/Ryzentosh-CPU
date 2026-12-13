// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.2, §3.2.2 condition 6, criteria 2, 3 and 9, and T16: RyzentoshCPUHV's start() as a state machine over
// the fake kernel of hvfake.h. Every failure is fail-closed: exactly one fault line, kern.hv_support left 0, and the
// kext unloadable only until the task table is registered.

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

HvStartResult start(const HvSupportShapes &shapes = kHvSupportShapes) {
	return hvStart(startPlatform(g), publishPlatform(g), shapes);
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

// T16 and every refused publish: start() returns true, the tables stay, unload refused, nothing written, one fault.
void checkPublishRefused(const HvStartResult &r, HvPublishReason reason) {
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::Publish);
	CHECK(r.trapsRegistered);
	CHECK(!r.taskTrapsDisabled);
	CHECK(!r.publish.published);
	CHECK(r.publish.reason == reason);
	CHECK(!hvUnloadAllowed(r));
	CHECK_EQ(g.stores, 0);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::PublishRefused);
	CHECK(g.lastFault.publishReason == reason);
	CHECK_EQ(g.publishResults, 1);
	CHECK(!g.lastPublish.published && g.lastPublish.reason == reason);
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
	CHECK(r.publish.published && r.publish.ordered);
	CHECK_EQ(g.var, 1);
	CHECK_EQ(faultCount(g), 0);
	CHECK(!hvUnloadAllowed(r));
	static const Call kOrder[] = {AllocRegistries, SetCallbacks, AllocCommpage, RegisterSysctls, SetProperties,
	                              SetTaskTraps, SetThreadTraps, PubAddress, PublishResultCall, RegisterService};
	Call got[32];
	const int n = startSeq(got, 32);
	constexpr int kN = static_cast<int>(sizeof kOrder / sizeof kOrder[0]);
	CHECK_EQ(n, kN);
	bool same = n == kN;
	for (int i = 0; same && i < kN; i++)
		same = got[i] == kOrder[i];
	CHECK(same);
	CHECK_EQ(undoCalls(), 0);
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
	CHECK(!r.publish.published);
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
	checkPublishRefused(start(changed), HvPublishReason::Shape);
}

TEST(hvstart_t16b_bounds) {
	reset(g);
	g.sectAddr = 0xffffff8000a00000ull;   // __DATA,__data instead of __DATA,__common
	g.sectSize = 0x80000;
	checkPublishRefused(start(), HvPublishReason::Bounds);
}

TEST(hvstart_t16c_root_mounted) {
	reset(g);
	g.roots[0] = kVnode;   // the publish runs after the root mount
	g.roots[1] = kVnode;
	checkPublishRefused(start(), HvPublishReason::RootMounted);
	CHECK_EQ(g.putCalls, 1);
}

TEST(hvstart_publish_readback_failure_stays_started) {
	reset(g);
	g.oidAddr = kVarAddr + 4;
	const HvStartResult r = start();
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::Publish);
	CHECK(r.trapsRegistered);
	CHECK(!hvUnloadAllowed(r));
	CHECK(r.publish.reason == HvPublishReason::ReadBack);
	CHECK_EQ(g.stores, 2);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK_EQ(g.calls[RegisterService], 1);
}

TEST(hvstart_publish_not_ordered_is_not_a_failure) {
	reset(g);
	g.roots[1] = kVnode;
	const HvStartResult r = start();
	CHECK(r.started);
	CHECK(r.failed == HvStartStep::None);
	CHECK(r.publish.published);
	CHECK(!r.publish.ordered);
	CHECK_EQ(g.var, 1);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::NotOrdered);
	CHECK(!hvUnloadAllowed(r));
}

TEST(hvstart_unload_allowed_only_before_the_tables) {
	const HvStartResult never = {};
	CHECK(hvUnloadAllowed(never));
	reset(g);
	const HvStartResult ok = start();
	CHECK(ok.trapsRegistered);
	CHECK(!hvUnloadAllowed(ok));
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
