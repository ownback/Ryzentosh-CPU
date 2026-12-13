// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// Criterion 4 (ADR-0004 §4.3, §4.10; A0 Q1, Q5; A1 RE note Q4; addendum O16): thread traps 3, 4 and 10 take the
// framework's MSR index (<= 0x99) with READ and WRITE separate, and VZ's 11 native MSRs work. The MSRPM layout cases
// are amdhv's (tests/msr_map_test.cpp @ 627b9f1, checked against AMD APM vol. 2 §15.11); the index facts are numbers
// only (A0 Q5). M2a: written before the code (tests first); they fail against the stubs until M2b.

#include <cstring>

#include "check.h"
#include "../../src/model/HvMsr.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

// VZ's hv_vcpu_enable_native_msr(…, true) calls (O16).
const uint32_t kVzNative[] = {kMsrStar, kMsrLstar, kMsrCstar, kMsrSfmask, kMsrFsBase, kMsrGsBase, kMsrKernelGsBase,
                              kMsrSysenterCs, kMsrSysenterEsp, kMsrSysenterEip, kMsrTsc};

uint32_t countClear(const uint8_t *map) {
	uint32_t n = 0;
	for (uint32_t b = 0; b < kHvMsrpmBytes; b++)
		for (int k = 0; k < 8; k++)
			if (((map[b] >> k) & 1) == 0)
				n++;
	return n;
}

uint8_t gMap[kHvMsrpmBytes];   // 8 KiB: static, not on the stack

} // namespace

TEST(hvmsr_index_table_anchors) {
	// A0 Q5's msr_rlut, agreeing with amdhv's re-derived table: indices 1..6.
	CHECK_EQ(hvMsrNumber(1), kMsrStar);
	CHECK_EQ(hvMsrNumber(2), kMsrLstar);
	CHECK_EQ(hvMsrNumber(3), kMsrCstar);
	CHECK_EQ(hvMsrNumber(4), kMsrSfmask);
	CHECK_EQ(hvMsrNumber(5), kMsrKernelGsBase);
	CHECK_EQ(hvMsrNumber(6), kMsrTscAux);
	CHECK_EQ(hvMsrNumber(0), 0u);
	CHECK_EQ(hvMsrNumber(kHvMsrIndexMax + 1), 0u);
	CHECK(hvMsrNumber(kHvMsrIndexMax) != 0u);   // 0x99 is the last index AppleHV accepts, and it names an MSR
}

TEST(hvmsr_index_round_trip) {
	uint32_t mapped = 0;
	bool roundTrip = true;
	for (uint32_t i = 1; i <= kHvMsrIndexMax; i++) {
		const uint32_t msr = hvMsrNumber(i);
		if (msr == 0)
			continue;
		mapped++;
		uint32_t back = 0;
		roundTrip = roundTrip && hvMsrIndexOf(msr, &back) && back == i;
	}
	CHECK(roundTrip);
	CHECK(mapped > 140u);
	uint32_t idx = 0;
	CHECK(!hvMsrIndexOf(kMsrEfer, &idx));   // not a framework MSR
	CHECK(!hvMsrIndexOf(0x1b, &idx));       // APIC_BASE: the client emulates it
}

TEST(hvmsr_vz_native_msrs_have_indices) {
	for (uint32_t msr : kVzNative) {
		uint32_t idx = 0;
		CHECK(hvMsrIndexOf(msr, &idx));
		CHECK(idx >= 1 && idx <= kHvMsrIndexMax);
		CHECK_EQ(hvMsrNumber(idx), msr);
	}
	uint32_t idx = 0;
	CHECK(hvMsrIndexOf(0x49, &idx));   // PRED_CMD has an index; VZ doesn't make it native (O16)
}

TEST(hvmsr_managed_msr_takes_the_index) {
	uint32_t idx = 999;
	CHECK(hvDecodeManagedMsr(1, &idx) == kHvSuccess);
	CHECK_EQ(idx, 1u);
	CHECK(hvDecodeManagedMsr(kHvMsrIndexMax, &idx) == kHvSuccess);
	CHECK_EQ(idx, kHvMsrIndexMax);
	// Above 0x99 refuses (the code isn't recorded); so does an MSR number passed by mistake (amdhv's old model).
	CHECK(hvDecodeManagedMsr(kHvMsrIndexMax + 1, &idx) != kHvSuccess);
	CHECK(hvDecodeManagedMsr(kMsrLstar, &idx) != kHvSuccess);
	CHECK(hvDecodeManagedMsr(kMsrTsc, &idx) == kHvSuccess);   // 0x10 is index 16 here, not the TSC
	CHECK_EQ(idx, 0x10u);
}

TEST(hvmsr_access_read_and_write_are_separate) {
	uint32_t lstar = 0;
	CHECK(hvMsrIndexOf(kMsrLstar, &lstar));
	HvMsrAccess a = {};
	CHECK(hvDecodeMsrAccess(static_cast<uint64_t>(kHvMsrAccessRead) << 32 | lstar, &a) == kHvSuccess);
	CHECK(a.index == lstar && a.read && !a.write);
	CHECK(hvDecodeMsrAccess(static_cast<uint64_t>(kHvMsrAccessWrite) << 32 | lstar, &a) == kHvSuccess);
	CHECK(a.index == lstar && !a.read && a.write);
	CHECK(hvDecodeMsrAccess(3ull << 32 | lstar, &a) == kHvSuccess);   // enable_native_msr(true): flags 3
	CHECK(a.read && a.write);
	CHECK(hvDecodeMsrAccess(0ull << 32 | lstar, &a) == kHvSuccess);
	CHECK(!a.read && !a.write);
	CHECK(hvDecodeMsrAccess(3ull << 32 | (kHvMsrIndexMax + 1), &a) != kHvSuccess);
}

TEST(hvmsr_msrpm_layout) {
	uint32_t off = 0, bit = 0;
	CHECK(hvMsrpmBit(0x00000000u, &off, &bit) && off == 0x0000 && bit == 0);
	CHECK(hvMsrpmBit(0x00000001u, &off, &bit) && off == 0x0000 && bit == 2);
	CHECK(hvMsrpmBit(0x00000004u, &off, &bit) && off == 0x0001 && bit == 0);
	CHECK(hvMsrpmBit(0x00001FFFu, &off, &bit) && off == 0x07FF && bit == 6);
	CHECK(hvMsrpmBit(0xC0000000u, &off, &bit) && off == 0x0800 && bit == 0);
	CHECK(hvMsrpmBit(kMsrEfer, &off, &bit) && off == 0x0800 + 0x20 && bit == 0);
	CHECK(hvMsrpmBit(kMsrStar, &off, &bit) && off == 0x0800 + 0x20 && bit == 2);
	CHECK(hvMsrpmBit(kMsrLstar, &off, &bit) && off == 0x0800 + 0x20 && bit == 4);
	CHECK(hvMsrpmBit(kMsrKernelGsBase, &off, &bit) && off == 0x0800 + 0x40 && bit == 4);
	CHECK(hvMsrpmBit(kMsrTscAux, &off, &bit) && off == 0x0800 + 0x40 && bit == 6);
	CHECK(hvMsrpmBit(0xC0010000u, &off, &bit) && off == 0x1000 && bit == 0);
	CHECK(hvMsrpmBit(0xC0011FFFu, &off, &bit) && off == 0x17FF && bit == 6);
	CHECK(!hvMsrpmBit(0x2000u, &off, &bit));
	CHECK(!hvMsrpmBit(0xBFFFFFFFu, &off, &bit));
	CHECK(!hvMsrpmBit(0xC0002000u, &off, &bit));
	CHECK(!hvMsrpmBit(0xC0012000u, &off, &bit));
	CHECK(!hvMsrpmBit(0xFFFFFFFFu, &off, &bit));
}

TEST(hvmsr_passthrough_read_and_write_bits) {
	std::memset(gMap, 0xFF, sizeof gMap);
	CHECK(hvMsrpmApply(gMap, kMsrLstar, true, false));
	uint32_t off = 0, bit = 0;
	CHECK(hvMsrpmBit(kMsrLstar, &off, &bit));
	CHECK(((gMap[off] >> bit) & 1) == 0);        // reads pass through
	CHECK(((gMap[off] >> (bit + 1)) & 1) == 1);  // writes still exit
	CHECK_EQ(countClear(gMap), 1u);
	CHECK(hvMsrpmApply(gMap, kMsrLstar, false, true));
	CHECK(((gMap[off] >> bit) & 1) == 1);
	CHECK(((gMap[off] >> (bit + 1)) & 1) == 0);
	CHECK(hvMsrpmApply(gMap, kMsrLstar, false, false));
	CHECK_EQ(countClear(gMap), 0u);
	CHECK(!hvMsrpmApply(gMap, 0x40000000u, true, true));
}

TEST(hvmsr_vz_native_set_works) {
	// All 11 at once: each read passes through; each write too, except the TSC's (host safety, see HvMsr.h).
	std::memset(gMap, 0xFF, sizeof gMap);
	for (uint32_t msr : kVzNative) {
		CHECK(hvMsrpmApply(gMap, msr, true, true));
		const HvMsrPassthrough p = hvMsrPassthrough(msr, true, true);
		CHECK(p.readNative);
		CHECK(p.writeNative == (msr != kMsrTsc));
	}
	CHECK_EQ(countClear(gMap), 2u * 11u - 1u);
	const HvMsrPassthrough efer = hvMsrPassthrough(kMsrEfer, true, true);
	CHECK(!efer.readNative && !efer.writeNative);
}
