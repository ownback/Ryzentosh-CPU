// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The guest state between the VMCS slots and the VMCB (HvVmcsState.h; amdhv vmcs/VmcsState.hpp and memory/VmxMap.hpp
// @ 627b9f1, PROVENANCE.md). Changes from amdhv: the slot array instead of a field-indexed shadow (the VMCB is rebuilt
// from it on every entry, so no clean-bit tracking), the unusable bit honoured, the activity-state check.

#include "HvVmcsState.h"

namespace RyzentoshCPUModel {

namespace {

using namespace hvslot;

constexpr uint32_t kSegCount = 8;   // ES, CS, SS, DS, FS, GS, LDTR, TR
constexpr uint32_t kSegSs = 2;
constexpr uint32_t kArDplShift = 5, kArDplMask = 3u << kArDplShift;
constexpr uint32_t kVmxIntrTypeOther = 7;
constexpr uint32_t kSvmEventExternal = 0, kSvmEventNmi = 2, kSvmEventException = 3, kSvmEventSoftInt = 4;

vmcb::Seg &segOf(vmcb::Save &s, uint32_t i) {
	vmcb::Seg *const segs[kSegCount] = {&s.es, &s.cs, &s.ss, &s.ds, &s.fs, &s.gs, &s.ldtr, &s.tr};
	return *segs[i];
}

const vmcb::Seg &segOf(const vmcb::Save &s, uint32_t i) { return segOf(const_cast<vmcb::Save &>(s), i); }

} // namespace

bool hvSlotWriteAllowed(uint32_t slot, uint64_t value, const uint64_t caps[kHvCapCount]) {
	switch (slot) {
	case kPin:
		return hvControlAllowed(caps[kHvCapPin], value);
	case kProc:
		return hvControlAllowed(caps[kHvCapProc], value);
	case kProc2:
		return hvControlAllowed(caps[kHvCapProc2], value);
	case kEntry:
		return hvControlAllowed(caps[kHvCapEntry], value);
	case kExit:
		return hvControlAllowed(caps[kHvCapExit], value);
	default:
		return true;
	}
}

bool hvGuestStateEnterable(const uint64_t *vmcs) { return vmcs[kActivity] == 0; }

uint16_t hvSegAttrib(uint32_t ar) {
	if ((ar & kVmxArUnusable) != 0)
		return 0;
	return static_cast<uint16_t>((ar & 0xFFu) | ((ar >> 4) & 0xF00u));
}

uint32_t hvSegAccessRights(uint16_t attrib) {
	const uint32_t ar = (attrib & 0xFFu) | (static_cast<uint32_t>(attrib & 0xF00u) << 4);
	return (attrib & 0x80u) != 0 ? ar : ar | kVmxArUnusable;
}

uint8_t hvIntelCpl(uint64_t cr0, uint64_t rflags, uint32_t ssAr) {
	if ((cr0 & kCr0Pe) == 0)
		return 0;
	if ((rflags & kRflagsVm) != 0)
		return 3;
	return static_cast<uint8_t>((ssAr & kArDplMask) >> kArDplShift);
}

void hvVmcbFromSlots(vmcb::Save &s, const uint64_t *vmcs) {
	for (uint32_t i = 0; i < kSegCount; i++) {
		vmcb::Seg &g = segOf(s, i);
		g.selector = static_cast<uint16_t>(vmcs[kSelector + i]);
		g.limit = static_cast<uint32_t>(vmcs[kLimit + i]);
		g.attrib = hvSegAttrib(static_cast<uint32_t>(vmcs[kAccessRights + i]));
		g.base = vmcs[kBase + i];
	}
	s.gdtr.limit = static_cast<uint32_t>(vmcs[kGdtrLimit]) & 0xFFFFu;
	s.gdtr.base = vmcs[kGdtrBase];
	s.idtr.limit = static_cast<uint32_t>(vmcs[kIdtrLimit]) & 0xFFFFu;
	s.idtr.base = vmcs[kIdtrBase];
	uint64_t cr0 = vmcs[kCr0];
	if ((cr0 & kCr0Cd) == 0)
		cr0 &= ~kCr0Nw;
	s.cr0 = cr0;
	s.cr3 = vmcs[kCr3];
	s.cr4 = vmcs[kCr4] & ~kCr4Vmxe;
	s.dr7 = vmcs[kDr7];
	s.rsp = vmcs[kRsp];
	s.rip = vmcs[kRip];
	s.rflags = vmcs[kRflags] | kRflagsFixed;
	s.sysenterCs = vmcs[kSysenterCs] & 0xFFFFFFFFull;
	s.sysenterEsp = vmcs[kSysenterEsp];
	s.sysenterEip = vmcs[kSysenterEip];
	s.dbgctl = vmcs[kDebugctl];
	uint64_t efer = vmcs[kEfer] | kEferSvme;
	if ((vmcs[kEntry] & kVmxEntryIa32e) != 0)
		efer |= kEferLma;
	else
		efer &= ~kEferLma;
	s.efer = efer;
	s.gPat = vmcs[kPat];
	s.cpl = hvIntelCpl(cr0, s.rflags, static_cast<uint32_t>(vmcs[kAccessRights + kSegSs]));
}

uint32_t hvIntStateFromSlots(const uint64_t *vmcs) { return (vmcs[kInterruptibility] & 3) != 0 ? 1u : 0u; }

void hvSlotsFromVmcb(uint64_t *vmcs, const vmcb::Save &s, uint32_t intState) {
	for (uint32_t i = 0; i < kSegCount; i++) {
		const vmcb::Seg &g = segOf(s, i);
		vmcs[kSelector + i] = g.selector;
		vmcs[kLimit + i] = g.limit;
		vmcs[kAccessRights + i] = hvSegAccessRights(g.attrib);
		vmcs[kBase + i] = g.base;
	}
	uint64_t ssAr = vmcs[kAccessRights + kSegSs];
	ssAr = (ssAr & ~static_cast<uint64_t>(kArDplMask)) | static_cast<uint64_t>(s.cpl & 3u) << kArDplShift;
	vmcs[kAccessRights + kSegSs] = ssAr;
	vmcs[kGdtrLimit] = s.gdtr.limit & 0xFFFFu;
	vmcs[kGdtrBase] = s.gdtr.base;
	vmcs[kIdtrLimit] = s.idtr.limit & 0xFFFFu;
	vmcs[kIdtrBase] = s.idtr.base;
	// CR0.NW: the slot's own NW while CD is set in both (the VMCB then holds NW as written); without CD the VMCB's
	// NW is always 0 and the slot keeps the client's.
	uint64_t cr0 = s.cr0;
	if ((cr0 & kCr0Cd) == 0)
		cr0 |= vmcs[kCr0] & kCr0Nw;
	vmcs[kCr0] = cr0;
	vmcs[kCr3] = s.cr3;
	vmcs[kCr4] = s.cr4 | (vmcs[kCr4] & kCr4Vmxe);
	vmcs[kDr7] = s.dr7;
	vmcs[kRsp] = s.rsp;
	vmcs[kRip] = s.rip;
	vmcs[kRflags] = s.rflags;
	vmcs[kSysenterCs] = s.sysenterCs & 0xFFFFFFFFull;
	vmcs[kSysenterEsp] = s.sysenterEsp;
	vmcs[kSysenterEip] = s.sysenterEip;
	vmcs[kDebugctl] = s.dbgctl;
	vmcs[kEfer] = s.efer & ~kEferSvme;
	vmcs[kPat] = s.gPat;
	uint64_t is = vmcs[kInterruptibility] & ~3ull;
	if ((intState & 1) != 0)
		is |= (vmcs[kInterruptibility] & 2) != 0 ? 2 : 1;
	vmcs[kInterruptibility] = is;
}

HvEventInj hvEventInjFromSlots(const uint64_t *vmcs) {
	HvEventInj r = {0, 0, false, 0};
	const uint32_t info = static_cast<uint32_t>(vmcs[kEntryIntrInfo]);
	if ((info & kVmxIntrValid) == 0)
		return r;
	const uint32_t vector = info & 0xFF, type = (info >> 8) & 7;
	uint32_t svm;
	switch (type) {
	case kVmxIntrTypeExternal:
		svm = kSvmEventExternal;
		break;
	case kVmxIntrTypeNmi:
		svm = kSvmEventNmi;
		break;
	case kVmxIntrTypeHwException:
		svm = kSvmEventException;
		break;
	case kVmxIntrTypeSwInterrupt:
		svm = kSvmEventSoftInt;
		r.soft = true;
		break;
	case kVmxIntrTypePrivSwException:
	case kVmxIntrTypeSwException:
		svm = kSvmEventException;
		r.soft = true;
		break;
	case kVmxIntrTypeOther:
	default:
		return r;
	}
	const bool hasError = (info & kVmxIntrErrorCode) != 0 && svm == kSvmEventException;
	r.eventInj = kVmxIntrValid | (hasError ? kVmxIntrErrorCode : 0u) | svm << 8 | vector;
	r.error = hasError ? static_cast<uint32_t>(vmcs[kEntryExcError]) : 0;
	r.instrLen = r.soft ? static_cast<uint32_t>(vmcs[kEntryInstrLen]) & 0xF : 0;
	return r;
}

void hvEventInjConsumed(uint64_t *vmcs) { vmcs[kEntryIntrInfo] &= ~static_cast<uint64_t>(kVmxIntrValid); }

void hvExitInfoToSlots(uint64_t *vmcs, const HvVmxExit &x, uint32_t exitIntInfo, uint32_t exitIntInfoError) {
	vmcs[kGpa] = x.gpa;
	vmcs[kInstrError] = 0;
	vmcs[kExitReason] = x.reason;
	vmcs[kExitIntrInfo] = x.intrInfo;
	vmcs[kExitIntrError] = x.intrError;
	// EXITINTINFO has VMX's IDT-vectoring layout: valid 31, error code 11, type 10:8 (SVM 0/2/3/4 are VMX's), vector.
	vmcs[kIdtInfo] = exitIntInfo & (kVmxIntrValid | kVmxIntrErrorCode | 0x7FFu);
	vmcs[kIdtError] = (exitIntInfo & kVmxIntrErrorCode) != 0 ? exitIntInfoError : 0;
	vmcs[kExitInstrLen] = x.instrLen;
	vmcs[kExitInstrInfo] = 0;
	vmcs[kQualification] = x.qualification;
	vmcs[kLinear] = x.linear;
}

void hvGprsFromRegs(HvGuestGprs &g, uint64_t *rax, const uint64_t regs[kHvRegCount]) {
	*rax = regs[kHvRegRax];
	g.rcx = regs[kHvRegRax + 1];
	g.rdx = regs[kHvRegRax + 2];
	g.rbx = regs[kHvRegRax + 3];
	g.rsi = regs[kHvRegRax + 4];
	g.rdi = regs[kHvRegRax + 5];
	g.rbp = regs[kHvRegRax + 7];   // +6 is RSP (the slot cache's)
	uint64_t *const hi[8] = {&g.r8, &g.r9, &g.r10, &g.r11, &g.r12, &g.r13, &g.r14, &g.r15};
	for (uint32_t i = 0; i < 8; i++)
		*hi[i] = regs[kHvRegRax + 8 + i];
}

void hvRegsFromGprs(uint64_t regs[kHvRegCount], const HvGuestGprs &g, uint64_t rax) {
	regs[kHvRegRax] = rax;
	regs[kHvRegRax + 1] = g.rcx;
	regs[kHvRegRax + 2] = g.rdx;
	regs[kHvRegRax + 3] = g.rbx;
	regs[kHvRegRax + 4] = g.rsi;
	regs[kHvRegRax + 5] = g.rdi;
	regs[kHvRegRax + 7] = g.rbp;
	const uint64_t hi[8] = {g.r8, g.r9, g.r10, g.r11, g.r12, g.r13, g.r14, g.r15};
	for (uint32_t i = 0; i < 8; i++)
		regs[kHvRegRax + 8 + i] = hi[i];
}

} // namespace RyzentoshCPUModel
