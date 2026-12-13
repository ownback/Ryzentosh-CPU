// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Nested paging and TLB coherence (M2b item 2c): NPT entry encoding, when a change needs a flush, and the per-CPU ASID
// policy before VMRUN. Written before HvNpt.cpp (tests first).

#include "check.h"
#include "../../src/model/HvMap.h"
#include "../../src/model/HvNpt.h"
#include "../../src/model/HvVmcb.h"

using namespace RyzentoshCPUModel;

TEST(hvnpt_index_and_entries) {
	const uint64_t gpa = (3ull << 39) | (5ull << 30) | (7ull << 21) | (9ull << 12) | 0x123;
	CHECK_EQ(hvNptIndex(gpa, 4), 3u);
	CHECK_EQ(hvNptIndex(gpa, 3), 5u);
	CHECK_EQ(hvNptIndex(gpa, 2), 7u);
	CHECK_EQ(hvNptIndex(gpa, 1), 9u);
	CHECK_EQ(hvNptTableEntry(0x1234000ull | 0xFFF), 0x1234007ull);
	CHECK_EQ(hvNptLeaf(0xABC000, kHvMemRead | kHvMemWrite | kHvMemExec), 0xABC007ull);
	CHECK_EQ(hvNptLeaf(0xABC000, kHvMemRead), 0xABC005ull | kNptNx);
	CHECK_EQ(hvNptLeaf(0xABC000, kHvMemRead | kHvMemExec), 0xABC005ull);
	CHECK_EQ(hvNptLeaf(0xABC000, kHvMemWrite), 0xABC007ull | kNptNx);   // NPT can't express write-only
}

TEST(hvnpt_flush_only_when_a_translation_or_right_goes) {
	const uint64_t rwx = hvNptLeaf(0x5000, kHvMemRead | kHvMemWrite | kHvMemExec);
	const uint64_t r = hvNptLeaf(0x5000, kHvMemRead);
	CHECK(!hvNptNeedsFlush(0, rwx));          // a new leaf: the old miss isn't cached by NPT walks
	CHECK(!hvNptNeedsFlush(r, rwx));          // more rights: the next access faults or walks again
	CHECK(hvNptNeedsFlush(rwx, 0));           // removed
	CHECK(hvNptNeedsFlush(rwx, r));           // write and exec lost
	CHECK(hvNptNeedsFlush(r, hvNptLeaf(0x6000, kHvMemRead)));   // another page
	CHECK(!hvNptNeedsFlush(r, r));
}

TEST(hvnpt_asid_first_entry_starts_a_generation_with_a_full_flush) {
	HvAsidCpu c = {0, 0};
	HvAsidVcpu v = {-1, 0, 0, 0};
	HvAsidEntry e = hvAsidOnEntry(c, 2, 16, true, v, 0, false);
	CHECK_EQ(e.asid, 1u);
	CHECK_EQ(e.tlbControl, vmcb::kTlbFlushAll);
	e = hvAsidOnEntry(c, 2, 16, true, v, 0, false);   // same CPU, nothing changed
	CHECK_EQ(e.asid, 1u);
	CHECK_EQ(e.tlbControl, vmcb::kTlbDoNothing);
}

TEST(hvnpt_asid_npt_change_or_request_flushes_this_asid) {
	HvAsidCpu c = {0, 0};
	HvAsidVcpu v = {-1, 0, 0, 0};
	(void)hvAsidOnEntry(c, 0, 16, true, v, 0, false);
	CHECK_EQ(hvAsidOnEntry(c, 0, 16, true, v, 1, false).tlbControl, vmcb::kTlbFlushAsid);
	CHECK_EQ(hvAsidOnEntry(c, 0, 16, true, v, 1, false).tlbControl, vmcb::kTlbDoNothing);
	CHECK_EQ(hvAsidOnEntry(c, 0, 16, true, v, 1, true).tlbControl, vmcb::kTlbFlushAsid);
	CHECK_EQ(hvAsidOnEntry(c, 0, 16, false, v, 2, false).tlbControl, vmcb::kTlbFlushAll);   // no FlushByAsid
}

TEST(hvnpt_asid_migration_takes_a_fresh_asid_without_flush) {
	HvAsidCpu c0 = {0, 0}, c1 = {0, 0};
	HvAsidVcpu a = {-1, 0, 0, 0}, b = {-1, 0, 0, 0};
	(void)hvAsidOnEntry(c0, 0, 16, true, a, 0, false);
	(void)hvAsidOnEntry(c1, 1, 16, true, b, 0, false);
	HvAsidEntry e = hvAsidOnEntry(c1, 1, 16, true, a, 5, true);   // a moves to CPU 1: a new ASID is clean
	CHECK_EQ(e.asid, 2u);
	CHECK_EQ(e.tlbControl, vmcb::kTlbDoNothing);
	CHECK_EQ(a.nptSeen, 5ull);
	e = hvAsidOnEntry(c0, 0, 16, true, a, 5, false);   // back on CPU 0: its old ASID there is not reused
	CHECK_EQ(e.asid, 2u);
	CHECK_EQ(a.cpu, 0);
}

TEST(hvnpt_asid_wrap_flushes_all_and_invalidates_older_asids) {
	HvAsidCpu c = {0, 0};
	HvAsidVcpu v[4] = {{-1, 0, 0, 0}, {-1, 0, 0, 0}, {-1, 0, 0, 0}, {-1, 0, 0, 0}};
	for (int i = 0; i < 3; i++)
		(void)hvAsidOnEntry(c, 0, 4, true, v[i], 0, false);   // ASIDs 1, 2, 3
	HvAsidEntry e = hvAsidOnEntry(c, 0, 4, true, v[3], 0, false);   // none left: generation 2
	CHECK_EQ(e.asid, 1u);
	CHECK_EQ(e.tlbControl, vmcb::kTlbFlushAll);
	e = hvAsidOnEntry(c, 0, 4, true, v[0], 0, false);   // v[0]'s ASID 1 is v[3]'s now: v[0] takes another
	CHECK_EQ(e.asid, 2u);
	CHECK_EQ(e.tlbControl, vmcb::kTlbDoNothing);
}
