// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Criterion 4 (ADR-0004 §4.3; PR-stage RE item 3, table a-g; O21): hv_vm_map's checks in AppleHV's order. Size 0 ->
// HV_ERROR, copyin fault -> HV_ERROR, bounds 2^48 / 2^47 inclusive -> HV_BAD_ARGUMENT, UEXEC without MBE ->
// HV_BAD_ARGUMENT, unaligned -> rounded with no alignment error. Steps f-g's remap and protection are test_hvmem.cpp's.
// M2a: written before the code (tests first); they fail against the stub until M2b.

#include "check.h"
#include "../../src/model/HvLimits.h"
#include "../../src/model/HvMap.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

const HvMapFacts kOk = {true, true, kHvSpaceFreeInit, false};

HvMapItem item(uint64_t uva, uint64_t gpa, uint64_t size, uint64_t flags = kHvMemRead | kHvMemWrite | kHvMemExec) {
	return {0, uva, gpa, size, flags};
}

uint32_t plan(const HvMapItem &i, const HvMapFacts &f = kOk) { return hvPlanMap(i, f).result; }

} // namespace

TEST(hvmap_item_is_0x28_bytes) {
	CHECK_EQ(kHvMapItemBytes, 0x28u);
	const HvMapPlan p = hvPlanMap(item(0x10000000, 0x0, 0x200000), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.space == 0);
	CHECK(p.uva == 0x10000000);
	CHECK(p.gpa == 0);
	CHECK(p.size == 0x200000);
	CHECK(p.prot == (kHvMemRead | kHvMemWrite | kHvMemExec));
}

TEST(hvmap_a_no_vm) {
	HvMapFacts f = kOk;
	f.vmActive = false;
	f.copyinOk = false;   // a before b
	CHECK(plan(item(0x1000, 0, 0x1000), f) == kHvNoDevice);
}

TEST(hvmap_b_copyin_fault_is_hv_error) {
	HvMapFacts f = kOk;
	f.copyinOk = false;
	CHECK(plan(item(0x1000, 0, 0x1000), f) == kHvError);   // not HV_FAULT
}

TEST(hvmap_c_space) {
	HvMapItem i = item(0x1000, 0, 0x1000);
	i.space = 64;
	CHECK(plan(i) == kHvBadArgument);
	i.space = 1;   // not created
	CHECK(plan(i) == kHvBadArgument);
	HvMapFacts f = kOk;
	f.spaceFreeMask = kHvSpaceFreeInit & ~(1ull << 1);   // space 1 created
	CHECK(plan(i, f) == kHvSuccess);
	i.space = ~0ull;
	i.size = 0;   // c before f's size-0 answer
	CHECK(plan(i) == kHvBadArgument);
}

TEST(hvmap_d_bounds_inclusive) {
	// gpa + size == 2^48 and uva + size == 2^47 are allowed; one more page is not.
	CHECK(plan(item(0x1000, kHvGpaLimit - 0x2000, 0x2000)) == kHvSuccess);
	CHECK(plan(item(0x1000, kHvGpaLimit - 0x1000, 0x2000)) == kHvBadArgument);
	CHECK(plan(item(kHvUvaLimit - 0x2000, 0, 0x2000)) == kHvSuccess);
	CHECK(plan(item(kHvUvaLimit - 0x1000, 0, 0x2000)) == kHvBadArgument);
	// Wraps.
	CHECK(plan(item(0x1000, ~0ull - 0xfff, 0x2000)) == kHvBadArgument);
	CHECK(plan(item(~0ull - 0xfff, 0, 0x2000)) == kHvBadArgument);
	CHECK(plan(item(0x1000, 0, ~0ull)) == kHvBadArgument);
	// Fixed limits, not the CPU's widths: a gpa above 2^40 but under 2^48 passes.
	CHECK(plan(item(0x1000, 1ull << 44, 0x1000)) == kHvSuccess);
}

TEST(hvmap_e_uexec_needs_mbe) {
	CHECK(plan(item(0x1000, 0, 0x1000, kHvMemRead | kHvMemUexec)) == kHvBadArgument);
	HvMapFacts f = kOk;
	f.mbe = true;
	const HvMapPlan p = hvPlanMap(item(0x1000, 0, 0x1000, kHvMemRead | kHvMemUexec), f);
	CHECK(p.result == kHvSuccess);
	CHECK(p.prot == (kHvMemRead | kHvMemUexec));
	CHECK(plan(item(0x1000, 0, 0, kHvMemUexec)) == kHvBadArgument);   // e before f's size-0 answer
}

TEST(hvmap_f_size_zero_is_hv_error) {
	CHECK(plan(item(0x1000, 0, 0)) == kHvError);
	CHECK(plan(item(0x1001, 0x123, 0)) == kHvError);
}

TEST(hvmap_f_unaligned_is_rounded) {
	// gpa rounded down to its page.
	HvMapPlan p = hvPlanMap(item(0x10000, 0x2345, 0x1000), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.gpa == 0x2000);
	CHECK(p.uva == 0x10000);
	CHECK(p.size == 0x1000);
	// uva rounded down, size rounded up to cover [uva, uva + size).
	p = hvPlanMap(item(0x10010, 0x4000, 0x1000), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.uva == 0x10000);
	CHECK(p.size == 0x2000);
	CHECK(p.gpa == 0x4000);
	p = hvPlanMap(item(0x10000, 0x4000, 1), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.size == 0x1000);
}

TEST(hvmap_unknown_flags_ignored) {
	// HV_MEMORY_MAXPROT's bit isn't recorded (PR-stage RE item 3 g), so only a bit far above any flag is used here.
	const HvMapPlan p = hvPlanMap(item(0x1000, 0, 0x1000, kHvMemRead | (1ull << 40)), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.prot == kHvMemRead);
}
