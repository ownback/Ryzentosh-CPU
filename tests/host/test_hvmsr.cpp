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

// The bench's Zen 4: V_SPEC_CTRL and LBR virtualization.
const HvMsrHw kZen4 = {true, true};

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
	CHECK(hvMsrpmApply(gMap, kMsrLstar, true, false, kZen4));
	uint32_t off = 0, bit = 0;
	CHECK(hvMsrpmBit(kMsrLstar, &off, &bit));
	CHECK(((gMap[off] >> bit) & 1) == 0);        // reads pass through
	CHECK(((gMap[off] >> (bit + 1)) & 1) == 1);  // writes still exit
	CHECK_EQ(countClear(gMap), 1u);
	CHECK(hvMsrpmApply(gMap, kMsrLstar, false, true, kZen4));
	CHECK(((gMap[off] >> bit) & 1) == 1);
	CHECK(((gMap[off] >> (bit + 1)) & 1) == 0);
	CHECK(hvMsrpmApply(gMap, kMsrLstar, false, false, kZen4));
	CHECK_EQ(countClear(gMap), 0u);
	CHECK(!hvMsrpmApply(gMap, 0x40000000u, true, true, kZen4));
}

TEST(hvmsr_vz_native_set_works) {
	// All 11 at once: each read passes through; each write too, except the TSC's (host safety, see HvMsr.h).
	std::memset(gMap, 0xFF, sizeof gMap);
	for (uint32_t msr : kVzNative) {
		CHECK(hvMsrpmApply(gMap, msr, true, true, kZen4));
		const HvMsrPassthrough p = hvMsrPassthrough(msr, true, true, kZen4);
		CHECK(p.readNative);
		CHECK(p.writeNative == (msr != kMsrTsc));
	}
	CHECK_EQ(countClear(gMap), 2u * 11u - 1u);
	const HvMsrPassthrough efer = hvMsrPassthrough(kMsrEfer, true, true, kZen4);
	CHECK(!efer.readNative && !efer.writeNative);
}

// ---- PR-stage RE 2 items 1, 2 and 4 (added in M2b) ------------------------------------------------------------------

namespace {

// An AMD CPU with SPEC_CTRL and PRED_CMD (the bench's Zen 4) and one with every optional MSR.
HvMsrAllIds amdIds(bool all = false) { return hvMsrAllIdsAmd({true, all, true, all}); }

uint64_t access(uint32_t index, uint32_t flags) { return static_cast<uint64_t>(flags) << 32 | index; }

} // namespace

TEST(hvmsr_re2_index_table) {
	static const struct {
		uint32_t index;
		uint32_t msr;
	} kRows[] = {
		{0x07, 0x48},  {0x08, 0xC1},  {0x0F, 0xC8},  {0x10, 0x4C1}, {0x17, 0x4C8}, {0x18, 0x186}, {0x1F, 0x18D},
		{0x20, 0x309}, {0x23, 0x30C}, {0x24, 0x38D}, {0x29, 0x392}, {0x2A, 0x329}, {0x2B, 0x1C8}, {0x2C, 0x1C9},
		{0x2D, 0x1DD}, {0x2E, 0x1DE}, {0x2F, 0x680}, {0x4E, 0x69F}, {0x4F, 0x6C0}, {0x6E, 0x6DF}, {0x6F, 0xDC0},
		{0x8E, 0xDDF}, {0x8F, 0xDA0}, {0x90, kMsrTsc}, {0x91, kMsrSysenterCs}, {0x93, kMsrSysenterEip},
		{0x94, kMsrFsBase}, {0x95, kMsrGsBase}, {0x96, 0x1D9}, {0x97, 0x10A}, {0x98, 0x49}, {0x99, 0x10B},
	};
	for (const auto &row : kRows)
		CHECK_EQ(hvMsrNumber(row.index), row.msr);
	uint32_t mapped = 0;
	for (uint32_t i = 1; i <= kHvMsrIndexMax; i++)
		mapped += hvMsrNumber(i) != 0 ? 1u : 0u;
	CHECK_EQ(mapped, kHvMsrIndexMax);   // every index 1..0x99 names an MSR
}

TEST(hvmsr_re2_index_0_is_refused) {
	uint32_t idx = 999;
	CHECK(hvDecodeManagedMsr(0, &idx) == kHvBadArgument);
	CHECK_EQ(idx, 999u);
	HvMsrAccess a = {};
	CHECK(hvDecodeMsrAccess(access(0, 3), &a) == kHvBadArgument);
	HvMsrState st = {};
	CHECK(hvMsrManage(st, amdIds(), 0, true) == kHvBadArgument);
	CHECK(hvMsrSetAccess(st, amdIds(), access(0, 3)) == kHvBadArgument);
}

TEST(hvmsr_re2_manage_codes) {
	HvMsrState st = {};
	const HvMsrAllIds ids = amdIds();
	CHECK(hvMsrManage(st, ids, kHvMsrIndexMax + 1, true) == kHvBadArgument);
	uint32_t idx = 0;
	CHECK(hvDecodeManagedMsr(kHvMsrIndexMax + 1, &idx) == kHvBadArgument);   // the code RE 2 records
	CHECK(hvDecodeManagedMsr(kMsrLstar, &idx) == kHvBadArgument);             // an MSR number passed by mistake
	CHECK(hvMsrManage(st, ids, 0x18, true) == kHvUnsupported);   // an Intel PMU MSR: not in this CPU's msr_all_ids
	CHECK(hvMsrManage(st, ids, 0x18, false) == kHvUnsupported);
	CHECK(hvMsrManage(st, ids, 0x97, true) == kHvUnsupported);   // no ARCH_CAPABILITIES here
	CHECK(hvMsrManage(st, ids, 1, true) == kHvSuccess);
	CHECK(hvMsrIsManaged(st, 1));
	CHECK(hvMsrManage(st, ids, 1, true) == kHvSuccess);           // again: still one entry
	CHECK_EQ(st.managedCount, 1u);
	// Above 0x8F: successful no-ops.
	CHECK(hvMsrManage(st, ids, 0x90, true) == kHvSuccess);
	CHECK(!hvMsrIsManaged(st, 0x90));
	CHECK(hvMsrManage(st, ids, 0x96, false) == kHvSuccess);
	CHECK(hvMsrManage(st, ids, 1, false) == kHvSuccess);
	CHECK(!hvMsrIsManaged(st, 1));
	CHECK_EQ(st.managedCount, 0u);
}

TEST(hvmsr_re2_pmc_twin_is_busy) {
	HvMsrAllIds ids = amdIds();
	for (uint32_t i = 0x08; i <= 0x17; i++)
		hvMsrAllIdsSet(ids, i);   // a CPU whose msr_all_ids has the counters
	HvMsrState st = {};
	CHECK(hvMsrManage(st, ids, 0x08, true) == kHvSuccess);
	CHECK(hvMsrManage(st, ids, 0x10, true) == kHvBusy);
	CHECK(hvMsrManage(st, ids, 0x17, true) == kHvSuccess);
	CHECK(hvMsrManage(st, ids, 0x0F, true) == kHvBusy);
}

TEST(hvmsr_re2_store_list_full) {
	HvMsrState st = {};
	st.managedCount = kHvMsrStoreMax;   // the store list also holds the backend's own entries
	CHECK(hvMsrManage(st, amdIds(), 2, true) == kHvNoResources);
}

TEST(hvmsr_re2_set_access_rules) {
	HvMsrAllIds ids = amdIds(true);
	for (uint32_t i = 0x18; i <= 0x26; i++)
		hvMsrAllIdsSet(ids, i);
	HvMsrState st = {};
	CHECK(hvMsrSetAccess(st, ids, access(kHvMsrIndexMax + 1, 3)) == kHvBadArgument);
	CHECK(hvMsrSetAccess(st, amdIds(), access(0x30, 1)) == kHvUnsupported);
	CHECK(hvMsrSetAccess(st, ids, access(2, 3)) == kHvBadArgument);   // 1..0x8F must be managed first
	CHECK(hvMsrManage(st, ids, 2, true) == kHvSuccess);
	CHECK(hvMsrSetAccess(st, ids, access(2, 1)) == kHvSuccess);
	CHECK(hvMsrNativeOf(st, 2, kZen4).readNative && !hvMsrNativeOf(st, 2, kZen4).writeNative);
	CHECK(hvMsrSetAccess(st, ids, access(2, 2 | 0x80)) == kHvSuccess);   // unknown flags ignored
	CHECK(!hvMsrNativeOf(st, 2, kZen4).readNative && hvMsrNativeOf(st, 2, kZen4).writeNative);
	// WRITE refused on 0x18-0x1F, 0x24, 0x26 and 0x96, nothing changed.
	static const uint32_t kNoWrite[] = {0x18, 0x1F, 0x24, 0x26};
	for (uint32_t i : kNoWrite) {
		CHECK(hvMsrManage(st, ids, i, true) == kHvSuccess);
		CHECK(hvMsrSetAccess(st, ids, access(i, 1)) == kHvSuccess);
		CHECK(hvMsrSetAccess(st, ids, access(i, 3)) == kHvBadArgument);
		CHECK(((st.nativeRead[i / 64] >> (i % 64)) & 1) != 0);   // the client's bit, unchanged by the refused call
		CHECK(!hvMsrNativeOf(st, i, kZen4).readNative);                // an Intel PMU MSR: never native on the hardware
	}
	CHECK(hvMsrManage(st, ids, 0x25, true) == kHvSuccess);
	CHECK(hvMsrSetAccess(st, ids, access(0x25, 3)) == kHvSuccess);
	CHECK(hvMsrSetAccess(st, ids, access(0x96, 2)) == kHvBadArgument);
	CHECK(hvMsrSetAccess(st, ids, access(0x96, 1)) == kHvSuccess);   // no managed step above 0x8F
	// 0x91-0x99: READ and WRITE independent.
	CHECK(hvMsrSetAccess(st, ids, access(0x97, 2)) == kHvSuccess);
	CHECK(!hvMsrNativeOf(st, 0x97, kZen4).readNative && hvMsrNativeOf(st, 0x97, kZen4).writeNative);
	// Trap 4 drops the native access too.
	CHECK(hvMsrManage(st, ids, 2, false) == kHvSuccess);
	CHECK(!hvMsrNativeOf(st, 2, kZen4).readNative && !hvMsrNativeOf(st, 2, kZen4).writeNative);
}

TEST(hvmsr_re2_tsc_write_never_native) {
	// RE 2 item 4: trap 10 on the TSC (0x90) changes only the read bit; WRITE is ignored and the trap succeeds.
	HvMsrState st = {};
	CHECK(hvMsrSetAccess(st, amdIds(), access(kHvMsrIndexTsc, 3)) == kHvSuccess);
	CHECK(hvMsrNativeOf(st, kHvMsrIndexTsc, kZen4).readNative);
	CHECK(!hvMsrNativeOf(st, kHvMsrIndexTsc, kZen4).writeNative);
	CHECK(hvMsrSetAccess(st, amdIds(), access(kHvMsrIndexTsc, 2)) == kHvSuccess);
	CHECK(!hvMsrNativeOf(st, kHvMsrIndexTsc, kZen4).readNative);
	uint32_t idx = 0;
	CHECK(!hvMsrIndexOf(0x3B, &idx));   // TSC_ADJUST is not managed: guest accesses exit
}

TEST(hvmsr_re2_vz_enable_native_flow) {
	// hv_vcpu_enable_native_msr(msr, true) = trap 3 then trap 10 with flags 3, for each of VZ's 11 (O16, RE 2 item 4).
	HvMsrState st = {};
	const HvMsrAllIds ids = amdIds();
	for (uint32_t msr : kVzNative) {
		uint32_t idx = 0;
		CHECK(hvMsrIndexOf(msr, &idx));
		CHECK(hvMsrManage(st, ids, idx, true) == kHvSuccess);
		CHECK(hvMsrSetAccess(st, ids, access(idx, 3)) == kHvSuccess);
		const HvMsrPassthrough p = hvMsrNativeOf(st, idx, kZen4);
		CHECK(p.readNative);
		CHECK(p.writeNative == (msr != kMsrTsc));
	}
}

TEST(hvmsr_re2_all_ids_amd) {
	const HvMsrAllIds none = hvMsrAllIdsAmd({false, false, false, false});
	for (uint32_t i = 0; i <= 6; i++)
		CHECK(hvMsrAllIdsHas(none, i));
	for (uint32_t i = 0x90; i <= 0x96; i++)
		CHECK(hvMsrAllIdsHas(none, i));
	uint32_t others = 0;
	for (uint32_t i = 7; i < 0x90; i++)
		others += hvMsrAllIdsHas(none, i) ? 1u : 0u;
	CHECK_EQ(others, 0u);
	CHECK(!hvMsrAllIdsHas(none, 0x97) && !hvMsrAllIdsHas(none, 0x98) && !hvMsrAllIdsHas(none, 0x99));
	const HvMsrAllIds all = hvMsrAllIdsAmd({true, true, true, true});
	CHECK(hvMsrAllIdsHas(all, 7) && hvMsrAllIdsHas(all, 0x97) && hvMsrAllIdsHas(all, 0x98) && hvMsrAllIdsHas(all, 0x99));
	CHECK(!hvMsrAllIdsHas(all, kHvMsrIndexMax + 1));
}

// ---- Native MSRs the hardware doesn't switch (Architect, security review of hvMsrPassthrough; added in M2b) ----------

TEST(hvmsr_native_switch_classes) {
	static const uint32_t kVmload[] = {kMsrStar, kMsrLstar, kMsrCstar, kMsrSfmask, kMsrKernelGsBase, kMsrSysenterCs,
	                                   kMsrSysenterEsp, kMsrSysenterEip, kMsrFsBase, kMsrGsBase};
	for (uint32_t msr : kVmload)
		CHECK(hvMsrNativeSwitch(msr, {false, true}) == HvMsrSwitch::Vmload);
	CHECK(hvMsrNativeSwitch(kMsrTscAux, {true, true}) == HvMsrSwitch::Manual);   // VMRUN/VMLOAD don't switch TSC_AUX
	// DEBUGCTL: LBR virtualization makes VMRUN/#VMEXIT switch it from the VMCB; without it a native read would see the
	// host's value and a hand swap would run host code with the guest's BTF/LBR bits, so it stays intercepted.
	CHECK(hvMsrNativeSwitch(kMsrDebugctl, {true, true}) == HvMsrSwitch::Vmcb);
	CHECK(hvMsrNativeSwitch(kMsrDebugctl, {true, false}) == HvMsrSwitch::Intercept);
	CHECK(!hvMsrPassthrough(kMsrDebugctl, true, false, {true, false}).readNative);
	CHECK(hvMsrPassthrough(kMsrDebugctl, true, false, {true, true}).readNative);
	CHECK(hvMsrNativeSwitch(kMsrSpecCtrl, {false, true}) == HvMsrSwitch::Manual);
	CHECK(hvMsrNativeSwitch(kMsrSpecCtrl, {true, true}) == HvMsrSwitch::Vmcb);
	CHECK(hvMsrNativeSwitch(kMsrTsc, {false, true}) == HvMsrSwitch::TscOffset);
	CHECK(hvMsrNativeSwitch(kMsrPredCmd, {false, true}) == HvMsrSwitch::Stateless);
	CHECK(hvMsrNativeSwitch(kMsrFlushCmd, {false, true}) == HvMsrSwitch::Stateless);
	CHECK(hvMsrNativeSwitch(kMsrArchCapabilitiesNum, {false, true}) == HvMsrSwitch::Stateless);
	CHECK(hvMsrNativeSwitch(kMsrEfer, {true, true}) == HvMsrSwitch::Intercept);
	// Every index of the table has a class; the Intel-only ranges 8..0x8F (but SPEC_CTRL, 7) are Intercept.
	bool intelIntercepted = true;
	for (uint32_t i = 8; i <= 0x8F; i++)
		intelIntercepted = intelIntercepted && hvMsrNativeSwitch(hvMsrNumber(i), {true, true}) == HvMsrSwitch::Intercept;
	CHECK(intelIntercepted);
	// Index 6 (TSC_AUX) stays native-capable, as on Apple: its MSRPM bits clear when asked.
	const HvMsrPassthrough aux = hvMsrPassthrough(kMsrTscAux, true, true, kZen4);
	CHECK(aux.readNative && aux.writeNative);
	const HvMsrPassthrough pmu = hvMsrPassthrough(0x186, true, true, kZen4);
	CHECK(!pmu.readNative && !pmu.writeNative);
}

TEST(hvmsr_manual_swap_list) {
	const HvMsrAllIds ids = amdIds();
	HvMsrState st = {};
	uint32_t out[8] = {};
	// TSC_AUX is always swapped by hand: RDTSCP and RDPID read it natively whatever the MSRPM says, and SVM has no RDPID
	// intercept (security review, Architect, PR CPU#14).
	CHECK_EQ(hvMsrManualSwapList(st, kZen4, out, 8), 1u);
	CHECK_EQ(out[0], kMsrTscAux);
	CHECK_EQ(hvMsrManualSwapList(st, {false, false}, out, 8), 1u);
	CHECK_EQ(out[0], kMsrTscAux);
	// TSC_AUX made native (trap 3 then 10 on index 6): still exactly once.
	CHECK(hvMsrManage(st, ids, 6, true) == kHvSuccess);
	CHECK(hvMsrSetAccess(st, ids, access(6, 3)) == kHvSuccess);
	CHECK_EQ(hvMsrManualSwapList(st, kZen4, out, 8), 1u);
	CHECK_EQ(out[0], kMsrTscAux);
	// SPEC_CTRL managed: by hand without V_SPEC_CTRL, by the VMCB with it.
	CHECK(hvMsrManage(st, ids, 7, true) == kHvSuccess);
	CHECK_EQ(hvMsrManualSwapList(st, {false, true}, out, 8), 2u);
	CHECK_EQ(out[1], kMsrSpecCtrl);
	CHECK_EQ(hvMsrManualSwapList(st, kZen4, out, 8), 1u);
	// DEBUGCTL read-native (0x96 needs no managed step): never by hand (VMCB with LBRV, intercepted without).
	CHECK(hvMsrSetAccess(st, ids, access(0x96, 1)) == kHvSuccess);
	CHECK_EQ(hvMsrManualSwapList(st, kZen4, out, 8), 1u);
	CHECK_EQ(hvMsrManualSwapList(st, {false, false}, out, 8), 2u);
	CHECK_EQ(hvMsrManualSwapList(st, {false, false}, out, 1), 1u);   // never more than max
}
