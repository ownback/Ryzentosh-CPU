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
	// A bit far above any flag (HV_MEMORY_MAXPROT, 0x10, is RE 2's: hvmap_re2_maxprot).
	const HvMapPlan p = hvPlanMap(item(0x1000, 0, 0x1000, kHvMemRead | (1ull << 40)), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.prot == kHvMemRead);
}

// ---- PR-stage RE 2 item 2 (added in M2b) ---------------------------------------------------------------------------

TEST(hvmap_re2_maxprot) {
	HvMaxProt m = hvMaxProtOf(kHvMemRead | kHvMemWrite);
	CHECK(!m.set);
	m = hvMaxProtOf(kHvMemRead | kHvMemMaxprot | (kHvMemRead << 5));
	CHECK(m.set);
	CHECK(m.prot == kHvMemRead);
	m = hvMaxProtOf(kHvMemMaxprot | (0x1Full << 5));   // not validated: (flags >> 5) & 0xF
	CHECK(m.set);
	CHECK(m.prot == 0xF);
	// The plan's current protection is the low four bits only.
	const HvMapPlan p = hvPlanMap(item(0x1000, 0, 0x1000, kHvMemRead | kHvMemMaxprot | (7ull << 5)), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.prot == kHvMemRead);
}

TEST(hvmap_re2_protect_order) {
	// a-c as map; then UEXEC without MBE, gpa + size > 2^48, size > 2^47, wrap: each HV_BAD_ARGUMENT.
	HvMapFacts f = kOk;
	f.vmActive = false;
	CHECK(hvPlanProtect(item(0, 0, 0x1000), f).result == kHvNoDevice);
	f = kOk;
	f.copyinOk = false;
	CHECK(hvPlanProtect(item(0, 0, 0x1000), f).result == kHvError);
	HvMapItem bad = item(0, 0, 0x1000);
	bad.space = 5;
	CHECK(hvPlanProtect(bad, kOk).result == kHvBadArgument);
	CHECK(hvPlanProtect(item(0, 0, 0x1000, kHvMemUexec), kOk).result == kHvBadArgument);
	f = kOk;
	f.mbe = true;
	CHECK(hvPlanProtect(item(0, 0, 0x1000, kHvMemUexec), f).result == kHvSuccess);
}

TEST(hvmap_re2_protect_bounds) {
	CHECK(hvPlanProtect(item(0, kHvGpaLimit - 0x1000, 0x1000), kOk).result == kHvSuccess);   // == 2^48 allowed
	CHECK(hvPlanProtect(item(0, kHvGpaLimit - 0x1000, 0x2000), kOk).result == kHvBadArgument);
	CHECK(hvPlanProtect(item(0, 0, kHvUvaLimit), kOk).result == kHvSuccess);                // size == 2^47 allowed
	CHECK(hvPlanProtect(item(0, 0, kHvUvaLimit + 0x1000), kOk).result == kHvBadArgument);   // size > 2^47
	CHECK(hvPlanProtect(item(0, ~0ull - 0xfff, 0x2000), kOk).result == kHvBadArgument);   // wraps
	// The uva of the item is not used.
	const HvMapPlan p = hvPlanProtect(item(~0ull, 0x2345, 0x1000, kHvMemRead), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.gpa == 0x2000);
	CHECK(p.size == 0x2000);
	CHECK(p.prot == kHvMemRead);
}

TEST(hvmap_re2_unmap_plan) {
	HvMapFacts f = kOk;
	f.vmActive = false;
	CHECK(hvPlanUnmap(item(0, 0, 0x1000), f).result == kHvNoDevice);
	f = kOk;
	f.copyinOk = false;
	CHECK(hvPlanUnmap(item(0, 0, 0x1000), f).result == kHvError);
	const HvMapPlan p = hvPlanUnmap(item(0, 0x1800, 0x1000), kOk);
	CHECK(p.result == kHvSuccess);
	CHECK(p.gpa == 0x1000);
	CHECK(p.size == 0x2000);
	CHECK(hvPlanUnmap(item(0, ~0ull - 0xfff, 0x2000), kOk).result == kHvSuccess);
}
