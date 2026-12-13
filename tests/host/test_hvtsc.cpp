// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The guest TSC (M2b 2e; HvTsc.h): the offset arithmetic, the relative/sync decision and the sync cell are amdhv's
// (tests/tsc_offset_test.cpp @ 627b9f1, PROVENANCE.md), rewritten for the house harness over this backend's clock
// commpage (+0x00 tsc_base, +0x08 tsc_clock_last: hv_tsc_clock() = rdtsc - tsc_base + tsc_clock_last). amdhv's
// sleep-loss and flags-after-sync cases are not taken (the commpage already hides sleep; the generation decides a
// sync against a relative request). The resume, vm_sync_tsc and zero-point cases are added. Written before HvTsc.cpp.

#include "check.h"
#include "../../src/model/HvTsc.h"
#include "../../src/model/HvVcpuIf.h"

using namespace RyzentoshCPUModel;

TEST(hvtsc_clock_is_host_tsc_when_both_words_are_equal) {
	// tsc_base == tsc_clock_last: hv_tsc_clock() is rdtsc, and the offset is the relative value alone.
	CHECK(hvTscOffset(0, 0, 0) == 0);
	CHECK(hvTscOffset(0, 0, 0x1234) == 0x1234);
	CHECK(hvTscOffset(500, 500, 0x1234) == 0x1234);
	CHECK(hvTscClock(1000, 0, 0) == 1000);
}

TEST(hvtsc_clock_adjust_is_folded_in) {
	// hv_tsc_clock() = rdtsc + last - base, so the offset carries the same delta.
	CHECK(hvTscOffset(100, 300, 0) == 200);
	CHECK(hvTscOffset(300, 100, 0) == static_cast<uint64_t>(-200));
	CHECK(hvTscOffset(100, 300, 0x50) == 280);
	// Negative relative values are ordinary two's-complement offsets.
	CHECK(hvTscOffset(0, 0, static_cast<uint64_t>(-0x1000)) == static_cast<uint64_t>(-0x1000));
	CHECK(hvTscClock(1000, 100, 300) == 1200);
}

TEST(hvtsc_wraps_like_the_hardware) {
	CHECK(hvTscOffset(1, 0, 0) == static_cast<uint64_t>(-1));
	CHECK(hvTscOffset(UINT64_MAX, 1, 5) == 7);
	CHECK(hvTscGuest(10, static_cast<uint64_t>(-4)) == 6);
}

TEST(hvtsc_relative_is_added_once) {
	for (uint64_t r = 0; r < 8; r++) {
		const uint64_t delta = 0x1000;
		CHECK(hvTscOffset(7, 7 + delta, r) == delta + r);
	}
	CHECK(hvTscRelativeApplies(kHvPendTscRelativeApply));
	CHECK(!hvTscRelativeApplies(kHvPendMsrApply));   // not the MSR-cache flag
	CHECK(hvTscRelativeApplies(kHvPendTscRelativeApply | kHvPendMsrApply | 0x01));
}

TEST(hvtsc_relative_reads_hv_tsc_clock_plus_value) {
	// set_tsc_relative(v): at any host TSC, guest TSC = hv_tsc_clock() + v.
	const uint64_t base = 0x5000, last = 0x200, rel = static_cast<uint64_t>(-0x40);
	const uint64_t off = hvTscOffset(base, last, rel);
	for (uint64_t host = 0x6000; host < 0x6100; host += 0x10)
		CHECK(hvTscGuest(host, off) == hvTscClock(host, base, last) + rel);
}

TEST(hvtsc_sync_between_runs_is_applied_to_an_existing_vcpu) {
	const uint64_t flagsWithRelative = kHvPendTscRelativeApply | 0x01;
	const uint64_t flagsWithout = 0x01;
	// A sync that completed before this run started still has to reach a vCPU created earlier: its applied generation
	// lags the VM's generation even though no change happens during the run.
	CHECK(hvTscChoose(flagsWithout, 1, 1, 0) == HvTscChoice::Sync);
	// A relative request written after a still-unapplied sync waits one run: the sync wins first.
	CHECK(hvTscChoose(flagsWithRelative, 1, 1, 0) == HvTscChoice::Sync);
	// With no sync pending, a relative request is applied once.
	CHECK(hvTscChoose(flagsWithRelative, 1, 1, 1) == HvTscChoice::Relative);
	// A sync landing after the run's snapshot wins over the captured relative request.
	CHECK(hvTscChoose(flagsWithRelative, 1, 2, 1) == HvTscChoice::Sync);
	CHECK(!hvTscRelativeApplies(flagsWithRelative, 7, 8));
	CHECK(hvTscRelativeApplies(flagsWithRelative, 7, 7));
	// Nothing pending: leave the vCPU's relative value as it is.
	CHECK(hvTscChoose(flagsWithout, 1, 1, 1) == HvTscChoice::None);
	CHECK(hvTscChoose(flagsWithout, 0, 0, 0) == HvTscChoice::None);
}

TEST(hvtsc_sync_cell_generations) {
	HvTscSyncCell cell;
	HvTscSync sync = {1, 1};
	CHECK(cell.generation() == 0);
	CHECK(cell.readUnlessPublishing(&sync) && sync.generation == 0 && sync.relative == 0);
	cell.publishSerialised(0x1234);
	cell.publishSerialised(0x5678);
	CHECK(cell.generation() == 2);
	CHECK(cell.readUnlessPublishing(&sync));
	CHECK(sync.relative == 0x5678 && sync.generation == 2);
}

// ---- Added: vm_sync_tsc, the zero point and resume -------------------------------------------------------------------

TEST(hvtsc_vm_sync_tsc_makes_the_guest_read_the_value_now) {
	// Task trap 7 (vm_sync_tsc(tsc)): at the host TSC of the trap, every vCPU reads tsc, and then counts with the host.
	const uint64_t base = 0x10000, last = 0x400, host = 0x12345, tsc = 0xABCDEF;
	const uint64_t rel = hvTscSyncRelative(tsc, host, base, last);
	const uint64_t off = hvTscOffset(base, last, rel);
	CHECK(hvTscGuest(host, off) == tsc);
	CHECK(hvTscGuest(host + 1000, off) == tsc + 1000);
	CHECK(hvTscGuest(host, hvTscOffset(base, last, hvTscSyncRelative(0, host, base, last))) == 0);
}

TEST(hvtsc_zero_point_is_the_first_entry) {
	// No sync and no relative request (A0 addendum O10, M/H: the VM's shared snapshot at its first entry, guest TSC =
	// base - snapshot; the initial base is OPEN, taken as 0): the guest TSC is 0 at the VM's first entry.
	const uint64_t base = 0x7000, last = 0x100, host = 0x9000;
	const uint64_t rel = hvTscZeroRelative(hvTscClock(host, base, last));
	CHECK(hvTscGuest(host, hvTscOffset(base, last, rel)) == 0);
	CHECK(hvTscGuest(host + 5, hvTscOffset(base, last, rel)) == 5);
}

TEST(hvtsc_resume_hides_sleep) {
	// The commpage at suspend: last += rdtsc - base; at resume: base = rdtsc (the host TSC restarted low). The offset
	// recomputed from the page at the next entry keeps the guest TSC where it stopped (A0 addendum O10: the guest TSC
	// continues from its suspend value; sleep time is hidden).
	uint64_t base = 0x1000, last = 0;
	const uint64_t rel = 0x77;
	const uint64_t atSuspend = 0x900000;
	const uint64_t guestAtSuspend = hvTscGuest(atSuspend, hvTscOffset(base, last, rel));
	last += atSuspend - base;   // suspend
	const uint64_t atResume = 0x50;
	base = atResume;            // resume
	CHECK(hvTscGuest(atResume, hvTscOffset(base, last, rel)) == guestAtSuspend);
	CHECK(hvTscGuest(atResume + 9, hvTscOffset(base, last, rel)) == guestAtSuspend + 9);
}
