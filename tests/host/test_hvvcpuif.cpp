// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The vCPU interface (ADR-0004 §4.5, §4.8; A0 Q5, A0b B9; ruling 5 on the M2b checkpoint): the regions' layout, the
// 0x118-byte info block, the capability words AppleHV advertises restricted to what the backend implements, the slot
// table re-derived from AppleHV 3D8ED9BA, and thread traps 7 and 12. Written before HvVcpuIf.cpp (tests first).

#include "check.h"
#include "../../src/model/HvTraps.h"
#include "../../src/model/HvVcpuIf.h"

using namespace RyzentoshCPUModel;

namespace {

uint32_t lo(uint64_t w) { return static_cast<uint32_t>(w); }
uint32_t hi(uint64_t w) { return static_cast<uint32_t>(w >> 32); }
bool has(uint32_t word, uint32_t bit) { return ((word >> bit) & 1) != 0; }

} // namespace

static_assert(kHvRwSlotsBytes == 0x38600 && kHvRoSlotsBytes == 0x1B600, "A0 Q5 region offsets");
static_assert(kHvRwRegs + kHvRegTpr * 8 == 0xe08 && kHvRwRegs + kHvRegXcr0 * 8 == 0xe10, "TPR and XCR0 (O14)");
static_assert(kHvRwRegs + kHvRegCount * 8 <= kHvRwSlotBytes, "the registers fit the RW slot");
static_assert(kHvRoCapValid + 16 <= kHvRoSlotBytes, "cap_valid fits the RO slot");
static_assert(kHvInfoWords == 35, "0x118 bytes");

TEST(hvvcpuif_layout_matches_a0) {
	HvVcpuIfLayout l = hvVcpuIfLayout(false, 0x988);
	CHECK_EQ(l.fpSize, 0x200u);   // FXSAVE only
	l = hvVcpuIfLayout(true, 0x340);
	CHECK_EQ(l.fpSize, 0x340u);
	CHECK(l.rwBytes == 0x46000);         // page_round(0x38600 + 64 * 0x340)
	CHECK(l.roPagesOffset == 0x29000);   // page_round(0x1b600 + 64 * 0x340)
	CHECK(l.roBytes == 0x29000 + 64 * 0x1000);
	l = hvVcpuIfLayout(true, 0x988);   // rounded up to 0x40
	CHECK_EQ(l.fpSize, 0x9c0u);
	CHECK(hvRwSlotOffset(3) == 3 * 0xE18);
	CHECK(hvRwFpOffset(l, 3) == 0x38600 + 3 * 0x9c0);
	CHECK(hvRoSlotOffset(63) == 63 * 0x6D8);
	CHECK(hvRoFpOffset(l, 1) == 0x1B600 + 0x9c0);
	CHECK(hvRoPageOffset(l, 2) == l.roPagesOffset + 2 * 0x1000);
	CHECK(hvRoPageOffset(l, 63) + 0x1000 == l.roBytes);
}

TEST(hvvcpuif_slot_table_from_applehv) {
	CHECK_EQ(hvSlotField(0), 0x6d00u);   // Apple's slot 0 (amdhv has 0)
	CHECK_EQ(hvSlotField(1), 0x4000u);   // pin
	CHECK_EQ(hvSlotField(2), 0x4002u);   // proc
	CHECK_EQ(hvSlotField(3), 0x401eu);   // proc2
	CHECK_EQ(hvSlotField(4), 0x4012u);   // entry
	CHECK_EQ(hvSlotField(5), 0x400cu);   // exit
	CHECK_EQ(hvSlotField(75), 0x681cu);  // RSP
	CHECK_EQ(hvSlotField(76), 0x681eu);  // RIP
	CHECK_EQ(hvSlotField(77), 0x6820u);  // RFLAGS
	CHECK_EQ(hvSlotField(81), 0x2400u);  // guest-physical address
	CHECK_EQ(hvSlotField(83), 0x4402u);  // exit reason
	CHECK_EQ(hvSlotField(90), 0x6400u);  // qualification
	CHECK_EQ(hvSlotField(144), 0x0000u);
	CHECK_EQ(hvSlotField(148), 0x6408u);
	CHECK_EQ(hvSlotField(149), 0u);
	CHECK_EQ(hvFieldSlot(0x4402), 83u);
	CHECK_EQ(hvFieldSlot(0x6400), 90u);
	CHECK_EQ(hvFieldSlot(0x681e), 76u);
	CHECK_EQ(hvFieldSlot(0x7777), 0u);
	CHECK(hvSlotClass(0) == HvSlotClass::None);
	CHECK(hvSlotClass(1) == HvSlotClass::Control);
	CHECK(hvSlotClass(14) == HvSlotClass::Control);
	CHECK(hvSlotClass(15) == HvSlotClass::Guest);
	CHECK(hvSlotClass(80) == HvSlotClass::Guest);
	CHECK(hvSlotClass(81) == HvSlotClass::ExitInfo);
	CHECK(hvSlotClass(92) == HvSlotClass::ExitInfo);
	CHECK(hvSlotClass(93) == HvSlotClass::Kernel);
	CHECK(hvSlotClass(148) == HvSlotClass::Kernel);
	CHECK(hvSlotClass(149) == HvSlotClass::None);
}

TEST(hvvcpuif_control_words_are_applehv_restricted) {
	uint64_t c[kHvCapCount];
	hvVmxCapWords(c);
	// Every word: allowed-0 within allowed-1.
	bool sane = true;
	for (uint32_t i = kHvCapPin; i <= kHvCapExit; i++)
		sane = sane && (lo(c[i]) & ~hi(c[i])) == 0;
	CHECK(sane);
	// Pin: forced 0 (external interrupts), 3 (NMI), 5 (virtual NMIs), default-1 1, 2, 4; the preemption timer (6) is
	// configurable and implemented (ruling 5).
	CHECK(c[kHvCapPin] == 0x0000007f0000003full);
	// Proc: AppleHV's forced bits are allowed-0; the monitor trap flag (27) isn't offered; HLT (7), TPR shadow (21),
	// NMI-window (22), MOV-DR (23) and PAUSE (30) are configurable.
	const uint32_t forcedProc = (1u << 3) | (1u << 11) | (1u << 24) | (1u << 28) | (1u << 31);
	CHECK((lo(c[kHvCapProc]) & forcedProc) == forcedProc);
	CHECK(!has(hi(c[kHvCapProc]), 27));
	CHECK(has(hi(c[kHvCapProc]), 7) && !has(lo(c[kHvCapProc]), 7));
	CHECK(has(hi(c[kHvCapProc]), 21) && has(hi(c[kHvCapProc]), 22) && has(hi(c[kHvCapProc]), 23));
	CHECK(has(hi(c[kHvCapProc]), 15) && !has(lo(c[kHvCapProc]), 15));   // CR3-load exiting: configurable
	CHECK(has(lo(c[kHvCapProc]), 1) && has(lo(c[kHvCapProc]), 26));      // default-1 bits not in the constraint
	CHECK(!has(hi(c[kHvCapProc]), 0) && !has(hi(c[kHvCapProc]), 17));   // neither, not default-1: 0
	// Proc2: EPT, VPID, unrestricted guest forced; RDRAND/RDSEED exiting, VMFUNC, MBE, TSC scaling, APIC accesses not
	// offered; RDTSCP (3), WBINVD exiting (6), INVPCID (12), XSAVES (20) offered.
	CHECK(lo(c[kHvCapProc2]) == ((1u << 1) | (1u << 5) | (1u << 7)));
	CHECK((hi(c[kHvCapProc2]) & kHvNotImplProc2) == 0);
	CHECK(has(hi(c[kHvCapProc2]), 3) && has(hi(c[kHvCapProc2]), 6) && has(hi(c[kHvCapProc2]), 12) &&
	      has(hi(c[kHvCapProc2]), 20) && has(hi(c[kHvCapProc2]), 2));
	CHECK(!has(hi(c[kHvCapProc2]), 4));   // neither in the constraint: forced 0 in proc2
	// Exit: save debug (2), host 64-bit (9), load EFER (21) forced; save EFER (20) and save timer (22) configurable;
	// PERF_GLOBAL_CTRL (12) not offered.
	CHECK(has(lo(c[kHvCapExit]), 2) && has(lo(c[kHvCapExit]), 9) && has(lo(c[kHvCapExit]), 21));
	CHECK(has(hi(c[kHvCapExit]), 20) && has(hi(c[kHvCapExit]), 22) && !has(lo(c[kHvCapExit]), 22));
	CHECK(!has(hi(c[kHvCapExit]), 12));
	CHECK((lo(c[kHvCapExit]) & kHvDefault1Exit) == kHvDefault1Exit);
	// Entry: load debug (2), load EFER (15) forced; IA-32e guest (9) configurable; PERF_GLOBAL_CTRL (13) not offered.
	CHECK(has(lo(c[kHvCapEntry]), 2) && has(lo(c[kHvCapEntry]), 15));
	CHECK(has(hi(c[kHvCapEntry]), 9) && !has(lo(c[kHvCapEntry]), 9));
	CHECK(!has(hi(c[kHvCapEntry]), 13));
	// The TRUE words equal the restricted ones (design).
	CHECK(c[kHvCapTruePin] == c[kHvCapPin] && c[kHvCapTrueProc] == c[kHvCapProc]);
	CHECK(c[kHvCapTrueEntry] == c[kHvCapEntry] && c[kHvCapTrueExit] == c[kHvCapExit]);
}

TEST(hvvcpuif_other_words_are_design) {
	uint64_t c[kHvCapCount];
	hvVmxCapWords(c);
	CHECK(c[kHvCapBasic] == 0x0098100000000001ull);   // revision 1, 4 KiB, write-back, TRUE controls
	CHECK((c[kHvCapMisc] & 0x1f) == kHvPreemptionTimerRate);
	CHECK((c[kHvCapMisc] & (7u << 6)) == 0);         // no HLT, shutdown or wait-for-SIPI activity state (2d)
	CHECK(((c[kHvCapMisc] >> 16) & 0x1ff) == 0);     // no CR3-target values
	CHECK(c[kHvCapCr0Fixed0] == 0x20 && c[kHvCapCr0Fixed1] == 0xffffffffull);
	CHECK(c[kHvCapCr4Fixed0] == 0 && (c[kHvCapCr4Fixed1] & (1u << 13)) == 0);
	CHECK(c[kHvCapVmcsEnum] == 0x5c);
	CHECK(c[kHvCapEptVpid] == ((1u << 6) | (1u << 14)));
	CHECK(hvPreemptionTimerHz(4'200'000'000ull) == 4'200'000'000ull >> 5);
}

TEST(hvvcpuif_info_block_layout) {
	uint64_t c[kHvCapCount];
	hvVmxCapWords(c);
	const HvVcpuIfLayout l = hvVcpuIfLayout(true, 0x988);
	uint64_t info[kHvInfoWords];
	for (uint64_t &w : info)
		w = 0xdeadbeef;
	hvInfoBlock(info, l, c, 131250000, 0x7000aaaa0000ull, 0x7000bbbb0000ull, 0x7000cccc0000ull);
	CHECK(info[0x00 / 8] == 0x38600);
	CHECK(info[0x08 / 8] == 0x1B600);
	CHECK(info[0x10 / 8] == 0x9c0);
	CHECK(info[0x18 / 8] == l.roPagesOffset);
	CHECK(info[0x20 / 8] == 0x1000);
	CHECK(info[0x28 / 8] == c[kHvCapPin]);
	CHECK(info[0x30 / 8] == c[kHvCapProc]);
	CHECK(info[0x38 / 8] == c[kHvCapProc2]);
	CHECK(info[0x40 / 8] == c[kHvCapEntry]);   // B9's correction: entry at +0x40, exit at +0x48
	CHECK(info[0x48 / 8] == c[kHvCapExit]);
	CHECK(info[0x50 / 8] == c[kHvCapBasic]);
	CHECK(info[0xa8 / 8] == c[kHvCapEptVpid]);
	CHECK(info[0xb0 / 8] == 131250000);
	bool msrInfoZero = true;
	for (uint32_t off = 0xb8; off < 0x100; off += 8)
		msrInfoZero = msrInfoZero && info[off / 8] == 0;
	CHECK(msrInfoZero);
	CHECK(info[0x100 / 8] == 0x7000aaaa0000ull);
	CHECK(info[0x108 / 8] == 0x7000bbbb0000ull);
	CHECK(info[0x110 / 8] == 0x7000cccc0000ull);
}

TEST(hvvcpuif_thread_traps_7_and_12) {
	uint64_t c[kHvCapCount];
	hvVmxCapWords(c);
	HvCapAnswer a = {};
	CHECK_EQ(hvCapWriteAnswer(0, c, &a), kHvBadArgument);
	CHECK_EQ(hvCapWriteAnswer(93, c, &a), kHvBadArgument);
	CHECK_EQ(hvCapWriteAnswer(1ull << 32 | 1, c, &a), kHvBadArgument);
	CHECK_EQ(hvCapWriteAnswer(1, c, &a), kHvSuccess);
	CHECK(a.allowed0 == lo(c[kHvCapPin]) && a.allowed1 == hi(c[kHvCapPin]));
	CHECK_EQ(hvCapWriteAnswer(4, c, &a), kHvSuccess);   // slot 4 is 0x4012, entry
	CHECK(a.allowed0 == lo(c[kHvCapEntry]) && a.allowed1 == hi(c[kHvCapEntry]));
	CHECK_EQ(hvCapWriteAnswer(5, c, &a), kHvSuccess);   // slot 5 is 0x400c, exit
	CHECK(a.allowed0 == lo(c[kHvCapExit]) && a.allowed1 == hi(c[kHvCapExit]));
	CHECK_EQ(hvCapWriteAnswer(76, c, &a), kHvSuccess);
	CHECK(a.allowed0 == 0 && a.allowed1 == ~0ull);
	CHECK_EQ(hvReadSlotCheck(0), kHvBadArgument);
	CHECK_EQ(hvReadSlotCheck(1), kHvSuccess);
	CHECK_EQ(hvReadSlotCheck(92), kHvSuccess);
	CHECK_EQ(hvReadSlotCheck(93), kHvBadArgument);
	CHECK(hvControlAllowed(c[kHvCapPin], 0x3f));
	CHECK(hvControlAllowed(c[kHvCapPin], 0x7f));
	CHECK(!hvControlAllowed(c[kHvCapPin], 0x3e));    // a forced bit clear
	CHECK(!hvControlAllowed(c[kHvCapPin], 0xbf));    // a bit outside allowed-1
}

// M2b 2e: the MSR value transport and the TSC words. The offsets are A0 Q5's; their meaning is amdhv 627b9f1's
// (evidence M, HvVcpuIf.h). An AppleHV RE correction changes these pins and the constants only.
TEST(hvvcpuif_msr_and_tsc_transport_pins) {
	CHECK_EQ(kHvRwMsrValues, 0x7d0u);
	CHECK_EQ(kHvRwMsrValid, 0xc50u);
	CHECK_EQ(kHvRwMsrValueBytes, 8u);
	CHECK_EQ(kHvRwMsrCacheLast, 0x8Fu);
	CHECK_EQ(kHvRwMsrValidWords, 3u);
	CHECK(kHvPendMsrApply == 0x4);
	CHECK_EQ(kHvRoMsrPos, 0x58u);
	CHECK_EQ(static_cast<uint32_t>(kHvRoMsrPosNone), 0xffu);
	CHECK_EQ(kHvRoStoreEntryBytes, 16u);
	CHECK_EQ(kHvRoStoreEntryMsr, 0u);
	CHECK_EQ(kHvRoStoreEntryValue, 8u);
	CHECK(kHvPendTscRelativeApply == 0x100);
	CHECK_EQ(kHvRwTscRelative, 0xc78u);
	CHECK_EQ(kHvRwTscLastExit, 0xc68u);
	CHECK_EQ(kHvRwTscOffset, 0xc70u);
	// The pieces tile the RW slot: the values of 0..0x8F end where the valid bitmap starts, the bitmap ends where the
	// TSC words start, and the framework's alias for indices 0x97..0x99 lands on RFLAGS, RAX and RCX in the register
	// file (RE 2 item 1's quirk).
	CHECK_EQ(kHvRwMsrValues + (kHvRwMsrCacheLast + 1) * kHvRwMsrValueBytes, kHvRwMsrValid);
	CHECK_EQ(kHvRwMsrValid + kHvRwMsrValidWords * 8, kHvRwTscLastExit);
	CHECK_EQ(kHvRwMsrValues + 0x97u * kHvRwMsrValueBytes, kHvRwRegs + kHvRegRflags * 8);
	CHECK_EQ(kHvRwMsrValues + 0x98u * kHvRwMsrValueBytes, kHvRwRegs + kHvRegRax * 8);
	// One position byte per cache-type index, right below the DRs-synced byte; the store list fits the RO page.
	CHECK_EQ(kHvRoMsrPos + kHvRwMsrCacheLast + 1, kHvRoDrsSynced);
	CHECK(0xFDu * kHvRoStoreEntryBytes <= kHvRoPageBytes);
}
