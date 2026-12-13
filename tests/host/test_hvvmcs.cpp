// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.8/§4.9 guest state (M2b item 2d): the VMCS slots <-> the VMCB save area, the shadowed bits, event
// injection, the exit-information writeback and the register file (src/model/HvVmcsState.h). Written before the code.

#include "check.h"
#include "../../src/model/HvVmcsState.h"

#include <cstring>

using namespace RyzentoshCPUModel;
using namespace RyzentoshCPUModel::hvslot;

namespace {

// Static: the tests share the kernel's 1 KiB frame limit.
struct Slots {
	uint64_t v[kHvSlotCount];
};
Slots gS, gBack;
vmcb::Save gSave;

// A 64-bit flat guest: CS code L=1 DPL 0, SS data DPL 0, the others data, LDTR unusable, TR busy TSS.
Slots &longMode() {
	Slots &s = gS;
	std::memset(&s, 0, sizeof s);
	const uint32_t code = 0xA09B, data = 0xC093;   // VMX access rights: type, S, DPL, P, (AVL, L, D/B, G)
	const uint32_t ar[8] = {data, code, data, data, data, data, kVmxArUnusable, 0x8B};
	for (uint32_t i = 0; i < 8; i++) {
		s.v[kSelector + i] = i == 1 ? 0x08 : 0x10;
		s.v[kLimit + i] = 0xFFFFFFFF;
		s.v[kAccessRights + i] = ar[i];
		s.v[kBase + i] = 0x1000ull * i;
	}
	s.v[kCr0] = 0x80000031;   // PG, NE, ET, PE
	s.v[kCr4] = 0x20 | kCr4Vmxe;
	s.v[kCr3] = 0x5000;
	s.v[kEfer] = kEferLme | kEferLma;
	s.v[kEntry] = kVmxEntryIa32e;
	s.v[kRip] = 0xFFFF800000001000ull;
	s.v[kRsp] = 0x7000;
	s.v[kRflags] = 0x202;
	s.v[kPat] = kHvPatDefault;
	s.v[kGdtrBase] = 0x9000;
	s.v[kGdtrLimit] = 0x27;
	s.v[kIdtrBase] = 0xA000;
	s.v[kIdtrLimit] = 0xFFF;
	return s;
}

} // namespace

TEST(hvvmcs_named_slots_match_the_table) {
	const struct {
		uint32_t slot;
		uint16_t field;
	} rows[] = {
		{kPin, 0x4000}, {kProc, 0x4002}, {kProc2, 0x401e}, {kEntry, 0x4012}, {kExit, 0x400c}, {kDebugctl, 0x2802},
		{kEfer, 0x2806}, {kActivity, 0x4826}, {kCr0Mask, 0x6000}, {kCr0, 0x6800}, {kCr4Mask, 0x6002}, {kCr4, 0x6804},
		{kExceptionBitmap, 0x4004}, {kSelector, 0x0800}, {kSelector + 7, 0x080e}, {kEntryIntrInfo, 0x4016},
		{kEntryExcError, 0x4018}, {kEntryInstrLen, 0x401a}, {kTprThreshold, 0x401c}, {kLimit, 0x4800},
		{kLimit + 7, 0x480e}, {kGdtrLimit, 0x4810}, {kIdtrLimit, 0x4812}, {kAccessRights, 0x4814},
		{kAccessRights + 7, 0x4822}, {kInterruptibility, 0x4824}, {kSysenterCs, 0x482a}, {kTimerValue, 0x482e},
		{kCr0Shadow, 0x6004}, {kCr4Shadow, 0x6006}, {kCr3, 0x6802}, {kBase, 0x6806}, {kBase + 7, 0x6814},
		{kGdtrBase, 0x6816}, {kIdtrBase, 0x6818}, {kDr7, 0x681a}, {kRsp, 0x681c}, {kRip, 0x681e}, {kRflags, 0x6820},
		{kSysenterEsp, 0x6824}, {kSysenterEip, 0x6826}, {kGpa, 0x2400}, {kInstrError, 0x4400}, {kExitReason, 0x4402},
		{kExitIntrInfo, 0x4404}, {kExitIntrError, 0x4406}, {kIdtInfo, 0x4408}, {kIdtError, 0x440a},
		{kExitInstrLen, 0x440c}, {kExitInstrInfo, 0x440e}, {kQualification, 0x6400}, {kLinear, 0x640a},
		{kTscOffset, 0x2010}, {kPat, 0x2804},
	};
	for (const auto &r : rows)
		CHECK_EQ(hvSlotField(r.slot), r.field);
}

TEST(hvvmcs_segment_attributes_convert_both_ways) {
	CHECK_EQ(hvSegAttrib(0xA09B), 0xA9B);
	CHECK_EQ(hvSegAccessRights(0xA9B), 0xA09Bu);
	CHECK_EQ(hvSegAttrib(kVmxArUnusable | 0x93), 0);   // unusable: not present on SVM
	CHECK((hvSegAccessRights(0) & kVmxArUnusable) != 0);
	CHECK((hvSegAccessRights(0x13) & kVmxArUnusable) != 0);   // P clear
}

TEST(hvvmcs_cpl_follows_vmx) {
	CHECK_EQ(hvIntelCpl(0, 0x2, 3u << 5), 0);                 // real mode
	CHECK_EQ(hvIntelCpl(kCr0Pe, kRflagsVm | 2, 0), 3);       // virtual-8086
	CHECK_EQ(hvIntelCpl(kCr0Pe, 2, 3u << 5 | 0x93), 3);      // SS.DPL
	CHECK_EQ(hvIntelCpl(kCr0Pe, 2, 0x93), 0);
}

TEST(hvvmcs_vmcb_from_slots_hides_what_svm_refuses) {
	Slots &s = longMode();
	s.v[kCr0] |= kCr0Nw;   // NW without CD: VMX accepts it, VMRUN doesn't
	vmcb::Save &save = gSave;
	std::memset(&save, 0xAA, sizeof save);
	hvVmcbFromSlots(save, s.v);
	CHECK((save.cr4 & kCr4Vmxe) == 0);
	CHECK_EQ(save.cr4, 0x20u);
	CHECK((save.cr0 & kCr0Nw) == 0);
	CHECK((save.efer & kEferSvme) != 0);
	CHECK((save.efer & kEferLma) != 0);
	CHECK_EQ(save.cs.attrib, 0xA9B);
	CHECK_EQ(save.ldtr.attrib, 0);
	CHECK_EQ(save.cs.selector, 0x08);
	CHECK_EQ(save.gs.base, 0x5000u);
	CHECK_EQ(save.gdtr.base, 0x9000u);
	CHECK_EQ(save.idtr.limit, 0xFFFu);
	CHECK_EQ(save.rip, 0xFFFF800000001000ull);
	CHECK_EQ(save.rsp, 0x7000u);
	CHECK_EQ(save.gPat, kHvPatDefault);
	CHECK_EQ(save.cpl, 0);
	// CD set: NW goes through as written.
	s.v[kCr0] |= kCr0Cd;
	hvVmcbFromSlots(save, s.v);
	CHECK((save.cr0 & kCr0Nw) != 0);
	// RFLAGS bit 1 is always set.
	s.v[kRflags] = 0;
	hvVmcbFromSlots(save, s.v);
	CHECK_EQ(save.rflags, 2u);
}

TEST(hvvmcs_efer_lma_follows_the_entry_control) {
	Slots &s = longMode();
	s.v[kEntry] = 0;
	vmcb::Save &save = gSave;
	std::memset(&save, 0, sizeof save);
	hvVmcbFromSlots(save, s.v);
	CHECK((save.efer & kEferLma) == 0);
	s.v[kEfer] = 0;
	s.v[kEntry] = kVmxEntryIa32e;
	hvVmcbFromSlots(save, s.v);
	CHECK((save.efer & kEferLma) != 0);
}

TEST(hvvmcs_round_trip_keeps_the_vmx_view) {
	Slots &s = longMode();
	s.v[kCr0] |= kCr0Nw;
	s.v[kInterruptibility] = 0x8 | 0x2;   // NMI blocking (slot only), MOV-SS blocking
	vmcb::Save &save = gSave;
	std::memset(&save, 0, sizeof save);
	hvVmcbFromSlots(save, s.v);
	Slots &back = gBack;
	back = s;
	hvSlotsFromVmcb(back.v, save, hvIntStateFromSlots(s.v));
	for (uint32_t i = 15; i <= 80; i++)
		if (i != kInterruptibility)
			CHECK_EQ(back.v[i], s.v[i]);
	CHECK_EQ(back.v[kCr0], s.v[kCr0]);
	CHECK_EQ(back.v[kCr4], s.v[kCr4]);   // VMXE back
	CHECK_EQ(back.v[kEfer], s.v[kEfer]);   // no SVME
	CHECK_EQ(back.v[kInterruptibility], 0xAu);
	// The shadow went away in the guest: only bits 2+ stay.
	hvSlotsFromVmcb(back.v, save, 0);
	CHECK_EQ(back.v[kInterruptibility], 0x8u);
}

TEST(hvvmcs_ss_dpl_reads_back_as_the_cpl) {
	Slots &s = longMode();
	vmcb::Save &save = gSave;
	std::memset(&save, 0, sizeof save);
	hvVmcbFromSlots(save, s.v);
	save.cpl = 3;   // the guest went to ring 3
	hvSlotsFromVmcb(s.v, save, 0);
	CHECK_EQ((s.v[kAccessRights + 2] >> 5) & 3, 3u);
}

TEST(hvvmcs_activity_must_be_active) {
	Slots &s = longMode();
	CHECK(hvGuestStateEnterable(s.v));
	s.v[kActivity] = 1;   // HLT: not advertised in MISC
	CHECK(!hvGuestStateEnterable(s.v));
}

TEST(hvvmcs_control_writes_stay_inside_the_caps) {
	uint64_t caps[kHvCapCount];
	hvVmxCapWords(caps);
	const uint64_t proc0 = caps[kHvCapProc] & 0xFFFFFFFFull;
	CHECK(hvSlotWriteAllowed(kProc, proc0, caps));
	CHECK(!hvSlotWriteAllowed(kProc, proc0 | kHvNotImplProc, caps));   // monitor trap flag isn't offered
	CHECK(!hvSlotWriteAllowed(kPin, 0, caps));                         // a forced bit cleared
	CHECK(hvSlotWriteAllowed(kCr0, ~0ull, caps));                      // guest state: VMRUN checks it
}

TEST(hvvmcs_event_injection_maps_the_types) {
	Slots &s = gS;
	std::memset(&s, 0, sizeof s);
	s.v[kEntryIntrInfo] = kVmxIntrValid | kVmxIntrTypeHwException << 8 | kVmxIntrErrorCode | 13;   // #GP(0x10)
	s.v[kEntryExcError] = 0x10;
	HvEventInj e = hvEventInjFromSlots(s.v);
	CHECK_EQ(e.eventInj, (1u << 31) | (1u << 11) | (3u << 8) | 13u);
	CHECK_EQ(e.error, 0x10u);
	CHECK(!e.soft);
	s.v[kEntryIntrInfo] = kVmxIntrValid | kVmxIntrTypeSwInterrupt << 8 | 0x80;   // INT 0x80
	s.v[kEntryInstrLen] = 2;
	e = hvEventInjFromSlots(s.v);
	CHECK_EQ(e.eventInj, (1u << 31) | (4u << 8) | 0x80u);
	CHECK(e.soft);
	CHECK_EQ(e.instrLen, 2u);
	s.v[kEntryIntrInfo] = kVmxIntrValid | kVmxIntrTypeSwException << 8 | 3;   // INT3
	s.v[kEntryInstrLen] = 1;
	e = hvEventInjFromSlots(s.v);
	CHECK_EQ(e.eventInj, (1u << 31) | (3u << 8) | 3u);
	CHECK(e.soft);
	s.v[kEntryIntrInfo] = kVmxIntrValid | kVmxIntrTypeNmi << 8 | 2;
	CHECK_EQ(hvEventInjFromSlots(s.v).eventInj, (1u << 31) | (2u << 8) | 2u);
	s.v[kEntryIntrInfo] = kVmxIntrValid | 7u << 8;   // other event: nothing on SVM
	CHECK_EQ(hvEventInjFromSlots(s.v).eventInj, 0u);
	s.v[kEntryIntrInfo] = kVmxIntrTypeExternal << 8 | 0x30;   // not valid
	CHECK_EQ(hvEventInjFromSlots(s.v).eventInj, 0u);
	s.v[kEntryIntrInfo] = kVmxIntrValid | 0x30;
	CHECK_EQ(hvEventInjFromSlots(s.v).eventInj, (1u << 31) | 0x30u);
	hvEventInjConsumed(s.v);
	CHECK_EQ(s.v[kEntryIntrInfo], 0x30u);
}

TEST(hvvmcs_exit_info_writeback_leaves_the_tsc_offset) {
	Slots &s = gS;
	std::memset(&s, 0, sizeof s);
	s.v[kTscOffset] = 0x1234;
	HvVmxExit x = {};
	x.reason = kVmxEptViolation;
	x.qualification = 0x182;
	x.gpa = 0xfee00030;
	x.instrLen = 3;
	hvExitInfoToSlots(s.v, x, (1u << 31) | (3u << 8) | (1u << 11) | 14u, 0x2);
	CHECK_EQ(s.v[kExitReason], uint64_t{kVmxEptViolation});
	CHECK_EQ(s.v[kQualification], 0x182u);
	CHECK_EQ(s.v[kGpa], 0xfee00030u);
	CHECK_EQ(s.v[kExitInstrLen], 3u);
	CHECK_EQ(s.v[kIdtInfo], (1u << 31) | (3u << 8) | (1u << 11) | 14u);
	CHECK_EQ(s.v[kIdtError], 2u);
	CHECK_EQ(s.v[kTscOffset], 0x1234u);
	hvExitInfoToSlots(s.v, x, 0, 0x55);
	CHECK_EQ(s.v[kIdtInfo], 0u);
	CHECK_EQ(s.v[kIdtError], 0u);
}

TEST(hvvmcs_register_file_gprs) {
	static uint64_t regs[kHvRegCount];
	for (uint32_t i = 0; i < kHvRegCount; i++)
		regs[i] = 0x100 + i;
	HvGuestGprs g = {};
	uint64_t rax = 0;
	hvGprsFromRegs(g, &rax, regs);
	CHECK_EQ(rax, 0x102u);
	CHECK_EQ(g.rcx, 0x103u);
	CHECK_EQ(g.rdx, 0x104u);
	CHECK_EQ(g.rbx, 0x105u);
	CHECK_EQ(g.rsi, 0x106u);
	CHECK_EQ(g.rdi, 0x107u);
	CHECK_EQ(g.rbp, 0x109u);   // 8 is RSP: the slot cache's
	CHECK_EQ(g.r8, 0x10au);
	CHECK_EQ(g.r15, 0x111u);
	static uint64_t out[kHvRegCount];
	hvRegsFromGprs(out, g, rax);
	for (uint32_t i = kHvRegRax; i <= kHvRegR15; i++)
		CHECK_EQ(out[i], i == kHvRegRax + 6 ? 0u : regs[i]);
	CHECK_EQ(out[kHvRegRip], 0u);   // nothing outside the GPRs
	CHECK_EQ(out[kHvRegCr2], 0u);
}
