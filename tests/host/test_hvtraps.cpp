// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.2, §4.3 and criterion 4: the trap tables' shape (14 task and 14 thread entries, none NULL) and the
// check every trap makes on its target. Only the NULL-target answers the RE records are pinned (task traps 1, 4, 12,
// A0; thread trap 13, RE addendum O13: HV_NO_DEVICE); the others must refuse without pinning a code (ADR-0004 O25).

#include "check.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

uint32_t dummyTrap(void *, uint64_t) { return kHvSuccess; }

int gVm;
void *const kTarget = &gVm;

} // namespace

TEST(hvtraps_table_of_14_is_ok) {
	CHECK_EQ(kHvTrapCount, 14u);   // AppleHV's count per table (A0 Q1)
	HvTrapFn table[kHvTrapCount];
	for (HvTrapFn &f : table)
		f = dummyTrap;
	uint32_t bad = 99;
	CHECK(hvCheckTrapTable(table, kHvTrapCount, &bad) == HvTrapTableCheck::Ok);
	CHECK_EQ(bad, 0u);
}

TEST(hvtraps_table_wrong_count) {
	HvTrapFn table[16];
	for (HvTrapFn &f : table)
		f = dummyTrap;
	static const uint32_t kCounts[] = {0, 1, 13, 15, 16};   // 16: amdhv's tables
	for (uint32_t n : kCounts) {
		uint32_t bad = 99;
		CHECK(hvCheckTrapTable(table, n, &bad) == HvTrapTableCheck::WrongCount);
		CHECK_EQ(bad, 0u);
	}
}

TEST(hvtraps_table_null_entry) {
	for (uint32_t i = 0; i < kHvTrapCount; i++) {
		HvTrapFn table[kHvTrapCount];
		for (HvTrapFn &f : table)
			f = dummyTrap;
		table[i] = nullptr;
		uint32_t bad = 99;
		CHECK(hvCheckTrapTable(table, kHvTrapCount, &bad) == HvTrapTableCheck::NullEntry);
		CHECK_EQ(bad, i);
	}
	uint32_t bad = 99;
	CHECK(hvCheckTrapTable(nullptr, kHvTrapCount, &bad) == HvTrapTableCheck::NullEntry);
	CHECK_EQ(bad, 0u);
}

TEST(hvtraps_vm_create_runs_without_a_target) {
	const HvTrapVerdict v = hvCheckTrap(HvTrapKind::Task, 0, nullptr, false);
	CHECK(v.proceed);
	// With a VM already there, vm_create itself decides (policy first, then HV_ERROR, §4.12).
	CHECK(hvCheckTrap(HvTrapKind::Task, 0, kTarget, false).proceed);
}

TEST(hvtraps_null_target_recorded_answers) {
	static const uint32_t kNoDevice[] = {1, 4, 12};   // vm_destroy, vm_map (step a), vcpu_create (A0 Q1)
	for (uint32_t i : kNoDevice) {
		const HvTrapVerdict v = hvCheckTrap(HvTrapKind::Task, i, nullptr, false);
		CHECK(!v.proceed);
		CHECK(v.result == kHvNoDevice);
	}
	// Thread trap 13 (vcpu_request) answers HV_NO_DEVICE before any copyin on a non-APIC vCPU (O13), so with none.
	const HvTrapVerdict t = hvCheckTrap(HvTrapKind::Thread, 13, nullptr, false);
	CHECK(!t.proceed);
	CHECK(t.result == kHvNoDevice);
}

TEST(hvtraps_null_target_never_proceeds) {
	for (uint32_t i = 1; i < kHvTrapCount; i++) {
		const HvTrapVerdict v = hvCheckTrap(HvTrapKind::Task, i, nullptr, false);
		CHECK(!v.proceed);
		CHECK(v.result != kHvSuccess);
	}
	for (uint32_t i = 0; i < kHvTrapCount; i++) {
		const HvTrapVerdict v = hvCheckTrap(HvTrapKind::Thread, i, nullptr, false);
		CHECK(!v.proceed);
		CHECK(v.result != kHvSuccess);
	}
}

TEST(hvtraps_re2_null_thread_target_msr_traps_no_device) {
	// RE 2 item 2: a NULL thread target in traps 3, 4 or 10 answers HV_NO_DEVICE (part of O25).
	static const uint32_t kMsrTraps[] = {3, 4, 10};
	for (uint32_t i : kMsrTraps) {
		const HvTrapVerdict v = hvCheckTrap(HvTrapKind::Thread, i, nullptr, false);
		CHECK(!v.proceed);
		CHECK_EQ(v.result, kHvNoDevice);
	}
}

TEST(hvtraps_target_proceeds) {
	for (uint32_t i = 0; i < kHvTrapCount; i++) {
		CHECK(hvCheckTrap(HvTrapKind::Task, i, kTarget, false).proceed);
		CHECK(hvCheckTrap(HvTrapKind::Thread, i, kTarget, false).proceed);
	}
}

TEST(hvtraps_disabled_backend_task_traps_return_hv_error) {
	// §4.2: the thread table failed after the task table; every task trap returns HV_ERROR from then on.
	for (uint32_t i = 0; i < kHvTrapCount; i++) {
		const HvTrapVerdict a = hvCheckTrap(HvTrapKind::Task, i, nullptr, true);
		CHECK(!a.proceed);
		CHECK(a.result == kHvError);
		const HvTrapVerdict b = hvCheckTrap(HvTrapKind::Task, i, kTarget, true);
		CHECK(!b.proceed);
		CHECK(b.result == kHvError);
	}
}
