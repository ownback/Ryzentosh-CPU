// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Exit translation and the kernel-resolved set (HvExit.h).

#include "HvExit.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint32_t kVmxInit = 3, kVmxSmi = 6, kVmxNmiWindow = 8, kVmxTaskSwitch = 9, kVmxRsm = 17;
constexpr uint32_t kVmxMwait = 36, kVmxMonitor = 39;
constexpr uint32_t kVmxGdtrIdtr = 46, kVmxLdtrTr = 47, kVmxInvpcid = 58;
constexpr uint32_t kVmxEntryInvalidState = kVmxEntryFailure | 33;

// SVM codes not named in the header.
constexpr uint64_t kSvmExitSmi = 0x62, kSvmExitInit = 0x63, kSvmExitCr0SelWrite = 0x65;
constexpr uint64_t kSvmExitIdtrRead = 0x66, kSvmExitTrWrite = 0x6d, kSvmExitIret = 0x74, kSvmExitRsm = 0x73;
constexpr uint64_t kSvmExitTaskSwitch = 0x7d, kSvmExitVmrun = 0x80, kSvmExitVmload = 0x82, kSvmExitVmsave = 0x83;
constexpr uint64_t kSvmExitStgi = 0x84, kSvmExitClgi = 0x85, kSvmExitSkinit = 0x86, kSvmExitIcebp = 0x88;
constexpr uint64_t kSvmExitInvlpga = 0x7a, kSvmExitMonitor = 0x8a, kSvmExitMwait = 0x8b, kSvmExitMwaitCond = 0x8c;
constexpr uint64_t kSvmExitRdpru = 0x8e, kSvmExitInvpcid = 0xa2;

HvVmxExit mk(uint32_t reason, uint64_t q, uint64_t gpa) { return {reason, q, gpa, 0, 0, 0, 0}; }

HvVmxExit simple(uint32_t reason) { return mk(reason, 0, 0); }

// VMX CR-access qualification: 3:0 CR, 5:4 type (0 MOV to CR, 1 MOV from CR), 11:8 GPR (when decode assists gave it).
HvVmxExit crAccess(uint32_t cr, bool toCr, uint64_t info1) {
	const uint64_t gpr = ((info1 >> 63) & 1) != 0 ? (info1 & 0xF) : 0;
	return mk(kVmxCrAccess, cr | (toCr ? 0u : 1u) << 4 | gpr << 8, 0);
}

// VMX MOV-DR qualification: 2:0 DR, bit 4 direction (0 MOV to DR, 1 MOV from DR), 11:8 GPR.
HvVmxExit drAccess(uint32_t dr, bool toDr, uint64_t info1) {
	const uint64_t gpr = ((info1 >> 63) & 1) != 0 ? (info1 & 0xF) : 0;
	return mk(kVmxMovDr, (dr & 7u) | (toDr ? 0u : 1u) << 4 | gpr << 8, 0);
}

HvVmxExit io(uint64_t info1) {
	// SVM: bit 0 IN, 2 string, 3 REP, 4/5/6 size 8/16/32, 31:16 port. VMX: 2:0 size - 1, 3 IN, 4 string, 5 REP,
	// 31:16 port.
	uint64_t size = 0;
	if ((info1 & (1u << 6)) != 0)
		size = 3;
	else if ((info1 & (1u << 5)) != 0)
		size = 1;
	const uint64_t q = size | (info1 & 1) << 3 | ((info1 >> 2) & 1) << 4 | ((info1 >> 3) & 1) << 5 |
	                   (info1 & 0xFFFF0000ull);
	return mk(kVmxIo, q, 0);
}

HvVmxExit npf(uint64_t info1, uint64_t gpa) {
	// SVM EXITINFO1: 0 present, 1 write, 2 user, 3 reserved bit, 4 fetch, 32 final translation, 33 table walk.
	// VMX: 0 read, 1 write, 2 fetch, 3-5 the entry's R/W/X (when present), 7 linear valid, 8 final translation.
	uint64_t q = 0;
	if ((info1 & (1u << 4)) != 0)
		q |= 4;
	else if ((info1 & (1u << 1)) != 0)
		q |= 2;
	else
		q |= 1;
	if ((info1 & 1) != 0)
		q |= 1u << 3;   // present: readable (the NPT never maps a page without read)
	if (((info1 >> 32) & 3) != 0) {
		q |= 1u << 7;
		if (((info1 >> 32) & 1) != 0)
			q |= 1u << 8;
	}
	return mk(kVmxEptViolation, q, gpa);
}

HvVmxExit translateCore(const HvSvmExit &e) {
	const uint64_t c = e.code;
	if (c <= kSvmExitCrRead + 0xF)
		return crAccess(static_cast<uint32_t>(c - kSvmExitCrRead), false, e.info1);
	if (c >= kSvmExitCrWrite && c <= kSvmExitCrWrite + 0xF)
		return crAccess(static_cast<uint32_t>(c - kSvmExitCrWrite), true, e.info1);
	if (c >= kSvmExitDrRead && c <= kSvmExitDrRead + 0xF)
		return drAccess(static_cast<uint32_t>(c - kSvmExitDrRead), false, e.info1);
	if (c >= kSvmExitDrWrite && c <= kSvmExitDrWrite + 0xF)
		return drAccess(static_cast<uint32_t>(c - kSvmExitDrWrite), true, e.info1);
	if (c >= kSvmExitException && c <= kSvmExitException + 0x1F) {
		// Exception or NMI; the vector goes to the exit-interruption-info slot. #PF: the qualification is the address.
		const uint64_t vector = c - kSvmExitException;
		return mk(kVmxExceptionNmi, vector == 14 ? e.info2 : 0, 0);
	}
	if (c >= kSvmExitIdtrRead && c <= kSvmExitTrWrite) {
		// IDTR, GDTR, LDTR, TR reads 0x66-0x69 and writes 0x6a-0x6d.
		const uint64_t which = (c - kSvmExitIdtrRead) % 4;
		return simple(which < 2 ? kVmxGdtrIdtr : kVmxLdtrTr);
	}
	switch (c) {
	case kSvmExitIntr:
		return simple(kVmxExternalInterrupt);
	case kSvmExitNmi:
		return simple(kVmxExceptionNmi);
	case kSvmExitSmi:
		return simple(kVmxSmi);
	case kSvmExitInit:
		return simple(kVmxInit);
	case kSvmExitVintr:
		return simple(kVmxInterruptWindow);
	case kSvmExitCr0SelWrite:
		return crAccess(0, true, e.info1);
	case kSvmExitRdtsc:
		return simple(kVmxRdtsc);
	case kSvmExitRdpmc:
		return simple(kVmxRdpmc);
	case kSvmExitCpuid:
		return simple(kVmxCpuid);
	case kSvmExitRsm:
		return simple(kVmxRsm);
	case kSvmExitIret:
		return simple(kVmxNmiWindow);
	case kSvmExitInvd:
		return simple(kVmxInvd);
	case kSvmExitPause:
		return simple(kVmxPause);
	case kSvmExitHlt:
		return simple(kVmxHlt);
	case kSvmExitInvlpg:
		return mk(kVmxInvlpg, e.info1, 0);
	case kSvmExitIoio:
		return io(e.info1);
	case kSvmExitMsr:
		return simple((e.info1 & 1) != 0 ? kVmxWrmsr : kVmxRdmsr);
	case kSvmExitTaskSwitch:
		return mk(kVmxTaskSwitch, e.info1 & 0xFFFF, 0);
	case kSvmExitShutdown:
		return simple(kVmxTripleFault);
	case kSvmExitVmrun:
	case kSvmExitVmmcall:
	case kSvmExitVmload:
	case kSvmExitVmsave:
	case kSvmExitStgi:
	case kSvmExitClgi:
	case kSvmExitSkinit:
	case kSvmExitInvlpga:
	case kSvmExitRdpru:
		return simple(kVmxExceptionNmi);   // #UD, as on Intel (ruling 3): hvUdAction decides inject or exit 0
	case kSvmExitIcebp:
		return simple(kVmxExceptionNmi);
	case kSvmExitRdtscp:
		return simple(kVmxRdtscp);
	case kSvmExitWbinvd:
		return simple(kVmxWbinvd);
	case kSvmExitMonitor:
		return simple(kVmxMonitor);
	case kSvmExitMwait:
	case kSvmExitMwaitCond:
		return simple(kVmxMwait);
	case kSvmExitXsetbv:
		return simple(kVmxXsetbv);
	case kSvmExitInvpcid:
		return simple(kVmxInvpcid);
	case kSvmExitNpf:
		return npf(e.info1, e.info2);
	default:
		break;
	}
	// VMEXIT_INVALID (VMRUN refused the state), VMEXIT_BUSY and any code without a VMX twin (design).
	return simple(kVmxEntryInvalidState);
}

} // namespace

bool hvVectorHasErrorCode(uint32_t v) { return v == 8 || (v >= 10 && v <= 14) || v == 17 || v == 21; }

// The instruction length, the interruption information and the #PF linear address (amdhv memory/VmxMap.hpp
// translateExit @ 627b9f1, PROVENANCE.md).
HvVmxExit hvTranslateExit(const HvSvmExit &e) {
	HvVmxExit x = translateCore(e);
	if (e.nextRip > e.rip && e.nextRip - e.rip <= 15)
		x.instrLen = static_cast<uint32_t>(e.nextRip - e.rip);
	const uint64_t c = e.code;
	if (c >= kSvmExitException && c <= kSvmExitException + 0x1F) {
		const uint32_t vector = static_cast<uint32_t>(c - kSvmExitException);
		const uint32_t type = vector == 3 || vector == 4 ? kVmxIntrTypeSwException : kVmxIntrTypeHwException;
		x.intrInfo = kVmxIntrValid | type << 8 | vector;
		if (hvVectorHasErrorCode(vector)) {
			x.intrInfo |= kVmxIntrErrorCode;
			x.intrError = static_cast<uint32_t>(e.info1);
		}
		if (vector == 14)
			x.linear = e.info2;
	} else if (c == kSvmExitNmi) {
		x.intrInfo = kVmxIntrValid | kVmxIntrTypeNmi << 8 | 2;
	} else if (hvSvmExitIsAmdOnly(c)) {
		x.intrInfo = kVmxIntrValid | kVmxIntrTypeHwException << 8 | 6;   // #UD (ruling 3)
	}
	return x;
}

bool hvIrqResume(bool astPending, bool kickPending, bool pmuExposed, bool guestPmi) {
	return !astPending && !kickPending && !(pmuExposed && guestPmi);
}

bool hvEnterForcesExit(bool astPending, bool kickPending) { return astPending || kickPending; }

bool hvSvmExitIsAmdOnly(uint64_t c) {
	switch (c) {
	case kSvmExitVmrun:
	case kSvmExitVmmcall:
	case kSvmExitVmload:
	case kSvmExitVmsave:
	case kSvmExitStgi:
	case kSvmExitClgi:
	case kSvmExitSkinit:
	case kSvmExitInvlpga:
	case kSvmExitRdpru:
		return true;
	default:
		return false;
	}
}

HvUdAction hvUdAction(bool amdOnly, const uint8_t *fetched, uint32_t length, bool clientInterceptsUd) {
	if (!amdOnly && fetched != nullptr && length >= kHvVmcallLength && fetched[0] == 0x0f && fetched[1] == 0x01 &&
	    fetched[2] == 0xc1)
		return HvUdAction::Vmcall;
	return clientInterceptsUd ? HvUdAction::ExceptionExit : HvUdAction::InjectUd;
}

HvExitDecision hvDecideExit(uint32_t vmxReason, const HvExitContext &c) {
	const HvExitDecision resume = {HvExitAction::Resume, kHvSuccess, false};
	const HvExitDecision toUser = {HvExitAction::ToUser, kHvSuccess, true};
	switch (vmxReason) {
	case kVmxExternalInterrupt:
		return c.runUntil && hvIrqResume(c.astPending, c.kickPending, c.pmuExposed, c.guestPmi) ? resume : toUser;
	case kVmxRdpmc:
		return c.rdpmcAccepted ? resume : toUser;
	case kVmxMovDr:
		return resume;
	case kVmxIo:
		return c.pioNotifierFired ? resume : toUser;
	case kVmxEptViolation:
		switch (c.npf) {
		case HvNpfResult::Resolved:
			return c.runUntil ? resume : toUser;
		case HvNpfResult::NotMapped:
		case HvNpfResult::Protection:
			return toUser;
		case HvNpfResult::OverCap:
		case HvNpfResult::Failed:
			return {HvExitAction::Error, kHvError, true};
		}
		return {HvExitAction::Error, kHvError, true};
	case kVmxPreemptionTimer:
		return c.deadlinePassed ? toUser : resume;
	default:
		return toUser;
	}
}

} // namespace RyzentoshCPUModel
