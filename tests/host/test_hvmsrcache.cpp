// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The MSR value transport between Hypervisor.framework and the kernel (M2b 2e; HvMsrCache.h): the RW cache and its
// valid bits, pending 0x4, the RO positions and the store list, thread traps 3 and 4 with their bookkeeping, and the
// values WRMSR/VMLOAD would refuse. The layout's meaning is amdhv 627b9f1's (evidence M, HvVcpuIf.h). Written before
// HvMsrCache.cpp (tests first).

#include <cstring>

#include "check.h"
#include "../../src/model/HvMsr.h"
#include "../../src/model/HvMsrCache.h"
#include "../../src/model/HvTraps.h"
#include "../../src/model/HvVcpuIf.h"

using namespace RyzentoshCPUModel;

namespace {

struct Slots {
	uint8_t rw[kHvRwSlotBytes];
	uint8_t ro[kHvRoSlotBytes];
	uint8_t page[kHvRoPageBytes];
};

Slots gS;   // static, not on the stack

uint64_t rd64(const uint8_t *p) {
	uint64_t v;
	std::memcpy(&v, p, 8);
	return v;
}
uint32_t rd32(const uint8_t *p) {
	uint32_t v;
	std::memcpy(&v, p, 4);
	return v;
}
void wr64(uint8_t *p, uint64_t v) { std::memcpy(p, &v, 8); }

uint64_t cacheValue(uint32_t idx) { return rd64(gS.rw + kHvRwMsrValues + idx * kHvRwMsrValueBytes); }
bool cacheValid(uint32_t idx) { return ((rd64(gS.rw + kHvRwMsrValid + (idx / 64) * 8) >> (idx % 64)) & 1) != 0; }
// What hv_vcpu_write_msr does (amdhv, M): the value, its valid bit, pending 0x4.
void clientWrite(uint32_t idx, uint64_t v) {
	wr64(gS.rw + kHvRwMsrValues + idx * kHvRwMsrValueBytes, v);
	uint8_t *w = gS.rw + kHvRwMsrValid + (idx / 64) * 8;
	wr64(w, rd64(w) | 1ull << (idx % 64));
	wr64(gS.rw + kHvRwFlags, rd64(gS.rw + kHvRwFlags) | kHvPendMsrApply);
}
uint8_t pos(uint32_t idx) { return gS.ro[kHvRoMsrPos + idx]; }
uint64_t listValue(uint8_t p) { return rd64(gS.page + p * kHvRoStoreEntryBytes + kHvRoStoreEntryValue); }
uint32_t listMsr(uint8_t p) { return rd32(gS.page + p * kHvRoStoreEntryBytes + kHvRoStoreEntryMsr); }

const HvMsrAllIds kIds = hvMsrAllIdsAmd({true, false, true, false});   // the bench: SPEC_CTRL, PRED_CMD
const HvMsrLoadRules kRules = {48, 0x87};                               // IBRS, STIBP, SSBD, PSFD

void fresh(HvMsrHeld &held) {
	std::memset(&gS, 0x5A, sizeof gS);   // garbage: init must set every byte it relies on
	held = {};
	hvMsrCacheInit(gS.rw, gS.ro, gS.page, kIds, held);
}

} // namespace

TEST(hvmsrcache_init_makes_every_held_index_readable) {
	// No managed MSR, and every index the kernel holds has a valid cache value (so hv_vcpu_read_msr never misses:
	// thread trap 7's MSR-miss argument is not recorded, OPEN).
	HvMsrHeld held;
	fresh(held);
	for (uint32_t i = 0; i <= kHvRwMsrCacheLast; i++)
		CHECK(pos(i) == kHvRoMsrPosNone);
	for (uint32_t i = kHvMsrHeldFirst; i <= kHvMsrHeldLast; i++) {
		CHECK(cacheValid(i));
		CHECK(cacheValue(i) == 0);
	}
	CHECK(!cacheValid(0));
	CHECK(!cacheValid(8));   // an Intel PMU index: not in msr_all_ids on AMD, never claimed valid
}

TEST(hvmsrcache_client_write_reaches_the_held_value) {
	// LSTAR, STAR, CSTAR, SFMASK and KERNEL_GS_BASE written by the client reach the kernel (and so the VMCB).
	HvMsrHeld held;
	fresh(held);
	clientWrite(1, 0x0023001000000000ull);   // STAR
	clientWrite(2, 0xffffff8000100000ull);   // LSTAR
	clientWrite(3, 0xffffff8000200000ull);   // CSTAR
	clientWrite(4, 0x47700);                 // SFMASK
	clientWrite(5, 0xffff888000000000ull);   // KERNEL_GS_BASE
	CHECK_EQ(hvMsrCacheTake(gS.rw, kIds, kRules, held), 0u);
	CHECK(held.value[1] == 0x0023001000000000ull);
	CHECK(held.value[2] == 0xffffff8000100000ull);
	CHECK(held.value[3] == 0xffffff8000200000ull);
	CHECK(held.value[4] == 0x47700);
	CHECK(held.value[5] == 0xffff888000000000ull);
	// The guest changes LSTAR natively; publish makes it readable again.
	held.value[2] = 0xffffff8000300000ull;
	hvMsrCachePublish(gS.rw, gS.ro, gS.page, kIds, held);
	CHECK(cacheValid(2) && cacheValue(2) == 0xffffff8000300000ull);
	// A take with nothing written changes nothing (publish's own values are valid and equal).
	CHECK_EQ(hvMsrCacheTake(gS.rw, kIds, kRules, held), 0u);
	CHECK(held.value[2] == 0xffffff8000300000ull);
}

TEST(hvmsrcache_values_outside_the_held_set_are_ignored) {
	HvMsrHeld held;
	fresh(held);
	clientWrite(8, 0x1234);   // an Intel PMU index
	clientWrite(0, 0x99);     // the sentinel
	CHECK_EQ(hvMsrCacheTake(gS.rw, kIds, kRules, held), 0u);
	for (uint32_t i = 0; i <= kHvMsrHeldLast; i++)
		CHECK(held.value[i] == 0);
	// SPEC_CTRL on a CPU without it isn't held either.
	const HvMsrAllIds noSpec = hvMsrAllIdsAmd({false, false, false, false});
	clientWrite(7, 1);
	CHECK_EQ(hvMsrCacheTake(gS.rw, noSpec, kRules, held), 0u);
	CHECK(held.value[7] == 0);
}

TEST(hvmsrcache_unloadable_value_fails_entry_at_its_index) {
	// A value WRMSR or VMLOAD would #GP on (a host panic with GIF clear) is refused: the first one in index order is
	// returned, the values before it are taken (VMX's MSR-load list, exit 0x80000022; design).
	HvMsrHeld held;
	fresh(held);
	clientWrite(1, 0x1111);
	clientWrite(2, 0x0000800000000000ull);   // LSTAR non-canonical at 48 bits
	clientWrite(6, 0x7);
	CHECK_EQ(hvMsrCacheTake(gS.rw, kIds, kRules, held), 2u);
	CHECK(held.value[1] == 0x1111);
	CHECK(held.value[2] == 0);
	CHECK(held.value[6] == 0);
	CHECK(hvMsrValueLoadable(kMsrLstar, 0x00ff800000000000ull, {57, 0}));    // canonical at 57 bits (LA57)
	CHECK(!hvMsrValueLoadable(kMsrLstar, 0x00ff800000000000ull, {48, 0}));
	CHECK(!hvMsrValueLoadable(kMsrCstar, 0x0100000000000000ull, {57, 0}));
	CHECK(!hvMsrValueLoadable(kMsrKernelGsBase, 0x8000000000000000ull, {48, 0}));
	CHECK(hvMsrValueLoadable(kMsrKernelGsBase, 0xffff800000000000ull, {48, 0}));
	CHECK(!hvMsrValueLoadable(kMsrTscAux, 1ull << 32, kRules));   // TSC_AUX bits 63:32 are reserved
	CHECK(hvMsrValueLoadable(kMsrTscAux, 0xffffffffull, kRules));
	CHECK(!hvMsrValueLoadable(kMsrSfmask, 1ull << 32, kRules));
	CHECK(hvMsrValueLoadable(kMsrStar, ~0ull, kRules));
	CHECK(hvMsrValueLoadable(kMsrSpecCtrl, 0x87, kRules));
	CHECK(!hvMsrValueLoadable(kMsrSpecCtrl, 0x08, kRules));        // a bit the CPU doesn't enumerate
}

TEST(hvmsrcache_trap_3_moves_the_value_to_the_store_list) {
	HvMsrHeld held;
	fresh(held);
	HvMsrState st = {};
	held.value[2] = 0xffffff8000100000ull;
	hvMsrCachePublish(gS.rw, gS.ro, gS.page, kIds, held);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 2, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK(pos(2) == 0);
	CHECK_EQ(listMsr(0), kMsrLstar);
	CHECK(listValue(0) == 0xffffff8000100000ull);
	CHECK(!cacheValid(2));   // a read goes to the list
	CHECK_EQ(hvMsrManageSlots(st, kIds, 5, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK(pos(5) == 1);
	CHECK_EQ(listMsr(1), kMsrKernelGsBase);
	// A second trap 3 is a successful no-op; the position stays.
	CHECK_EQ(hvMsrManageSlots(st, kIds, 2, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK(pos(2) == 0);
	// After a run the list holds the guest's value, and the valid bit stays clear.
	held.value[2] = 0xffffff8000400000ull;
	hvMsrCachePublish(gS.rw, gS.ro, gS.page, kIds, held);
	CHECK(listValue(0) == 0xffffff8000400000ull);
	CHECK(!cacheValid(2));
	// A client write to a managed MSR still goes through the cache and pending 0x4.
	clientWrite(2, 0xffffff8000500000ull);
	CHECK_EQ(hvMsrCacheTake(gS.rw, kIds, kRules, held), 0u);
	CHECK(held.value[2] == 0xffffff8000500000ull);
	hvMsrCachePublish(gS.rw, gS.ro, gS.page, kIds, held);
	CHECK(listValue(0) == 0xffffff8000500000ull && !cacheValid(2));
}

TEST(hvmsrcache_trap_4_returns_the_value_to_the_cache) {
	HvMsrHeld held;
	fresh(held);
	HvMsrState st = {};
	held.value[2] = 0x4242;
	CHECK_EQ(hvMsrManageSlots(st, kIds, 2, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 2, false, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK(pos(2) == kHvRoMsrPosNone);
	CHECK(cacheValid(2) && cacheValue(2) == 0x4242);   // the last value stays readable from the cache
	CHECK_EQ(hvMsrManageSlots(st, kIds, 2, false, gS.rw, gS.ro, gS.page, held), kHvSuccess);   // not managed: no-op
	CHECK(cacheValid(2) && cacheValue(2) == 0x4242);
}

TEST(hvmsrcache_positions_are_reused_lowest_first) {
	// amdhv never reuses a position (its counter only grows); with trap 4 lowering the managed count, repeated
	// manage/unmanage would walk past 0xFD. The lowest free position is taken (AppleHV's compaction: OPEN).
	HvMsrHeld held;
	fresh(held);
	HvMsrState st = {};
	for (int round = 0; round < 600; round++) {
		CHECK_EQ(hvMsrManageSlots(st, kIds, 3, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
		CHECK_EQ(hvMsrManageSlots(st, kIds, 3, false, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	}
	CHECK_EQ(hvMsrManageSlots(st, kIds, 1, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 4, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 6, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK(pos(1) == 0 && pos(4) == 1 && pos(6) == 2);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 4, false, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 7, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);
	CHECK(pos(7) == 1);
	CHECK_EQ(listMsr(1), kMsrSpecCtrl);
}

TEST(hvmsrcache_trap_codes_are_the_model_s) {
	HvMsrHeld held;
	fresh(held);
	HvMsrState st = {};
	CHECK_EQ(hvMsrManageSlots(st, kIds, 0, true, gS.rw, gS.ro, gS.page, held), kHvBadArgument);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 0x9A, true, gS.rw, gS.ro, gS.page, held), kHvBadArgument);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 8, true, gS.rw, gS.ro, gS.page, held), kHvUnsupported);
	CHECK_EQ(hvMsrManageSlots(st, kIds, 0x91, true, gS.rw, gS.ro, gS.page, held), kHvSuccess);   // no-op above 0x8F
	for (uint32_t i = 0; i <= kHvRwMsrCacheLast; i++)
		CHECK(pos(i) == kHvRoMsrPosNone);
}

TEST(hvmsrcache_cpu_facts_from_cpuid) {
	// The bench's Zen 4: 8000_0008 EBX IBPB 12, IBRS 14, STIBP 15, SSBD 24, PSFD 28; 7.0 EDX without the Intel bits.
	const uint32_t ebx8 = 1u << 12 | 1u << 14 | 1u << 15 | 1u << 24 | 1u << 28;
	CHECK(hvSpecCtrlMask(ebx8, 0) == 0x87);
	CHECK(hvSpecCtrlMask(0, 0) == 0);
	CHECK(hvSpecCtrlMask(0, 1u << 26 | 1u << 27 | 1u << 31) == 0x7);
	const HvMsrCpuFacts f = hvMsrCpuFactsAmd(0, ebx8);
	CHECK(f.specCtrl && f.predCmd && !f.archCapabilities && !f.flushCmd);
	const HvMsrCpuFacts g = hvMsrCpuFactsAmd(1u << 28 | 1u << 29, 0);
	CHECK(!g.specCtrl && !g.predCmd && g.archCapabilities && g.flushCmd);
	CHECK_EQ(hvVirtualAddressBits(0), 48u);
	CHECK_EQ(hvVirtualAddressBits(1u << 16), 57u);
}
