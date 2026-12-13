// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Criterion 4 (ADR-0004 §4.8, §4.10; A1 RE note Q3; addendum O4, O17; PR-stage RE item 4, O22): a kick is exit 1
// with HV_SUCCESS; the kernel resolves exactly AppleHV's set (exit 1 under run_until with no AST or kick, RDPMC,
// MOV-DR, a matching PIO notifier, an NPF on a mapped GPA under run_until, the preemption deadline); every other exit
// reaches user space with its VMX reason, qualification and GPA. The translation cases cite AMD APM vol. 2 (exit codes,
// EXITINFO1) and Intel SDM vol. 3 (basic exit reasons, qualifications). M2a: written before the code (tests first);
// they fail against the stubs until M2b.

#include "check.h"
#include "../../src/model/HvExit.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

HvExitContext until() {
	HvExitContext c = {};
	c.runUntil = true;
	c.npf = HvNpfResult::Resolved;
	return c;
}

HvExitContext plain() {
	HvExitContext c = until();
	c.runUntil = false;
	return c;
}

bool resumes(uint32_t reason, const HvExitContext &c) { return hvDecideExit(reason, c).action == HvExitAction::Resume; }

bool toUser(uint32_t reason, const HvExitContext &c) {
	const HvExitDecision d = hvDecideExit(reason, c);
	return d.action == HvExitAction::ToUser && d.result == kHvSuccess && d.clearKick;
}

bool fails(uint32_t reason, const HvExitContext &c) {
	const HvExitDecision d = hvDecideExit(reason, c);
	return d.action == HvExitAction::Error && d.result == kHvError;
}

HvVmxExit tr(uint64_t code, uint64_t info1 = 0, uint64_t info2 = 0) { return hvTranslateExit({code, info1, info2, 0, 0}); }

} // namespace

// ---- What the kernel resolves ------------------------------------------------------------------------------------

TEST(hvexit_kick_is_exit_1_with_hv_success) {
	HvExitContext c = until();
	c.kickPending = true;
	CHECK(toUser(kVmxExternalInterrupt, c));
	c.kickPending = false;
	c.astPending = true;
	CHECK(toUser(kVmxExternalInterrupt, c));
	// The entry with a kick or AST pending exits at once, so hv_vcpus_exit always lands here.
	CHECK(hvEnterForcesExit(false, true));
	CHECK(hvEnterForcesExit(true, false));
	CHECK(!hvEnterForcesExit(false, false));
}

TEST(hvexit_interrupt_resolved_only_under_run_until) {
	CHECK(resumes(kVmxExternalInterrupt, until()));
	CHECK(toUser(kVmxExternalInterrupt, plain()));
}

TEST(hvexit_handle_irq) {
	CHECK(hvIrqResume(false, false, false, false));
	CHECK(!hvIrqResume(true, false, false, false));    // AST
	CHECK(!hvIrqResume(false, true, false, false));    // kick
	CHECK(!hvIrqResume(false, false, true, true));     // guest PMI with a PMU exposed
	CHECK(hvIrqResume(false, false, false, true));     // no PMU exposed: an overflow means nothing
	HvExitContext c = until();
	c.pmuExposed = true;
	c.guestPmi = true;
	CHECK(toUser(kVmxExternalInterrupt, c));
}

TEST(hvexit_rdpmc_and_mov_dr) {
	HvExitContext c = until();
	c.rdpmcAccepted = true;
	CHECK(resumes(kVmxRdpmc, c));
	c.rdpmcAccepted = false;
	CHECK(toUser(kVmxRdpmc, c));
	CHECK(resumes(kVmxMovDr, until()));
	CHECK(resumes(kVmxMovDr, plain()));
}

TEST(hvexit_pio_notifier) {
	HvExitContext c = plain();
	c.pioNotifierFired = true;
	CHECK(resumes(kVmxIo, c));
	c.pioNotifierFired = false;
	CHECK(toUser(kVmxIo, c));   // all of VZ's port I/O
}

TEST(hvexit_npf) {
	// Mapped, page loaded: resolved under run_until; under plain run the page is loaded and the exit still goes up.
	CHECK(resumes(kVmxEptViolation, until()));
	CHECK(toUser(kVmxEptViolation, plain()));
	// Unmapped (MMIO) or a protection failure: user space under both.
	static const HvNpfResult kUp[] = {HvNpfResult::NotMapped, HvNpfResult::Protection};
	for (HvNpfResult r : kUp) {
		HvExitContext u = until();
		u.npf = r;
		CHECK(toUser(kVmxEptViolation, u));
		HvExitContext p = plain();
		p.npf = r;
		CHECK(toUser(kVmxEptViolation, p));
	}
	// Over the cap, or any other failure: the run returns HV_ERROR (criterion 6).
	static const HvNpfResult kErr[] = {HvNpfResult::OverCap, HvNpfResult::Failed};
	for (HvNpfResult r : kErr) {
		HvExitContext u = until();
		u.npf = r;
		CHECK(fails(kVmxEptViolation, u));
		HvExitContext p = plain();
		p.npf = r;
		CHECK(fails(kVmxEptViolation, p));
	}
}

TEST(hvexit_preemption_deadline) {
	HvExitContext c = until();
	c.deadlinePassed = false;
	CHECK(resumes(kVmxPreemptionTimer, c));
	c.deadlinePassed = true;
	CHECK(toUser(kVmxPreemptionTimer, c));
}

TEST(hvexit_every_other_exit_goes_to_user_space) {
	static const uint32_t kResolvable[] = {kVmxExternalInterrupt, kVmxRdpmc, kVmxMovDr, kVmxIo, kVmxEptViolation,
	                                       kVmxPreemptionTimer};
	// The most permissive context: every resolvable exit would resume; nothing else may.
	HvExitContext c = until();
	c.rdpmcAccepted = true;
	c.pioNotifierFired = true;
	bool exact = true;
	for (uint32_t reason = 0; reason < 70; reason++) {
		bool resolvable = false;
		for (uint32_t r : kResolvable)
			resolvable = resolvable || r == reason;
		exact = exact && (resumes(reason, c) == resolvable) && (resolvable || toUser(reason, c));
	}
	CHECK(exact);
	CHECK(toUser(kVmxEntryFailure | 33, c));
	CHECK(toUser(kVmxExceptionNmi, c));
}

// ---- The SVM exit as a VMX exit ----------------------------------------------------------------------------------

TEST(hvexit_translate_simple_reasons) {
	static const struct {
		uint64_t code;
		uint32_t reason;
	} kRows[] = {
		{kSvmExitCpuid, kVmxCpuid},         {kSvmExitHlt, kVmxHlt},           {kSvmExitIntr, kVmxExternalInterrupt},
		{kSvmExitVintr, kVmxInterruptWindow}, {kSvmExitShutdown, kVmxTripleFault}, {kSvmExitVmmcall, kVmxExceptionNmi},
		{kSvmExitRdtsc, kVmxRdtsc},         {kSvmExitRdtscp, kVmxRdtscp},     {kSvmExitRdpmc, kVmxRdpmc},
		{kSvmExitPause, kVmxPause},         {kSvmExitInvlpg, kVmxInvlpg},     {kSvmExitInvd, kVmxInvd},
		{kSvmExitWbinvd, kVmxWbinvd},       {kSvmExitXsetbv, kVmxXsetbv},
		{kSvmExitException + 6, kVmxExceptionNmi},   // #UD
		{kSvmExitNmi, kVmxExceptionNmi},    {kSvmExitDrWrite + 7, kVmxMovDr},
	};
	for (const auto &row : kRows)
		CHECK_EQ(tr(row.code).reason, row.reason);
	const HvVmxExit cpuid = tr(kSvmExitCpuid);
	CHECK(cpuid.qualification == 0);
	CHECK(cpuid.gpa == 0);
	CHECK((tr(kSvmExitInvalid).reason & kVmxEntryFailure) != 0);   // VMRUN refused the state
}

TEST(hvexit_translate_msr) {
	CHECK_EQ(tr(kSvmExitMsr, 0).reason, kVmxRdmsr);
	CHECK_EQ(tr(kSvmExitMsr, 1).reason, kVmxWrmsr);
}

TEST(hvexit_translate_io) {
	// SVM EXITINFO1: bit 0 IN, 2 string, 3 REP, 4-6 operand size 8/16/32, 31:16 port.
	// VMX qualification: 2:0 size - 1, bit 3 IN, 4 string, 5 REP, 31:16 port (bit 6, the operand encoding, isn't
	// checked: SVM doesn't report it).
	const uint64_t kMask = 0xffff003full;
	HvVmxExit e = tr(kSvmExitIoio, (0x3f8ull << 16) | (1u << 4));   // OUT 8-bit to 0x3f8
	CHECK_EQ(e.reason, kVmxIo);
	CHECK((e.qualification & kMask) == (0x3f8ull << 16 | 0));
	e = tr(kSvmExitIoio, (0x60ull << 16) | (1u << 5) | 1u);         // IN 16-bit from 0x60
	CHECK((e.qualification & kMask) == (0x60ull << 16 | 1u << 3 | 1u));
	e = tr(kSvmExitIoio, (0xcfcull << 16) | (1u << 6) | (1u << 3) | (1u << 2));   // REP OUTSD to 0xcfc
	CHECK((e.qualification & kMask) == (0xcfcull << 16 | 1u << 5 | 1u << 4 | 3u));
}

TEST(hvexit_translate_npf) {
	// SVM EXITINFO1: bit 1 write, bit 4 instruction fetch; EXITINFO2 the faulting GPA.
	// VMX qualification: bit 0 read, bit 1 write, bit 2 fetch; the GPA field.
	HvVmxExit e = tr(kSvmExitNpf, 1u << 1, 0xfee00030ull);
	CHECK_EQ(e.reason, kVmxEptViolation);
	CHECK(e.gpa == 0xfee00030ull);
	CHECK((e.qualification & 7) == 2);
	e = tr(kSvmExitNpf, 1u << 4, 0x100000ull);
	CHECK((e.qualification & 7) == 4);
	CHECK(e.gpa == 0x100000ull);
	e = tr(kSvmExitNpf, 0, 0x2400ull);
	CHECK((e.qualification & 7) == 1);
	CHECK(e.gpa == 0x2400ull);
}

TEST(hvexit_translate_cr_access) {
	// With decode assists, EXITINFO1 bit 63 valid and 3:0 the GPR. VMX qualification: 3:0 CR, 5:4 type (0 to CR,
	// 1 from CR), 11:8 GPR.
	HvVmxExit e = tr(kSvmExitCrWrite + 4, (1ull << 63) | 3);   // MOV CR4, RBX
	CHECK_EQ(e.reason, kVmxCrAccess);
	CHECK((e.qualification & 0xfff) == (4u | 0u << 4 | 3u << 8));
	e = tr(kSvmExitCrRead + 3, (1ull << 63) | 5);              // MOV RBP, CR3
	CHECK_EQ(e.reason, kVmxCrAccess);
	CHECK((e.qualification & 0xfff) == (3u | 1u << 4 | 5u << 8));
}

// ---- Ruling 3 on the M2b checkpoint: instructions behave as on an Intel Mac with the same guest --------------------

TEST(hvexit_amd_only_instructions_raise_ud) {
	// VMRUN, VMMCALL, VMLOAD, VMSAVE, STGI, CLGI, SKINIT, INVLPGA and RDPRU raise #UD on Intel: never exits 18-22.
	static const uint64_t kAmdOnly[] = {0x80, kSvmExitVmmcall, 0x82, 0x83, 0x84, 0x85, 0x86, 0x7a, 0x8e};
	bool all = true;
	for (uint64_t code : kAmdOnly) {
		all = all && hvSvmExitIsAmdOnly(code);
		const HvVmxExit e = tr(code);
		all = all && e.reason == kVmxExceptionNmi && e.reason != kVmxVmcall;
		// #UD reaches user space as exit 0 vector 6 only when the client's exception bitmap intercepts #UD.
		all = all && hvUdAction(true, nullptr, 0, true) == HvUdAction::ExceptionExit;
		all = all && hvUdAction(true, nullptr, 0, false) == HvUdAction::InjectUd;
	}
	CHECK(all);
	CHECK(!hvSvmExitIsAmdOnly(kSvmExitCpuid));
	CHECK(!hvSvmExitIsAmdOnly(kSvmExitHlt));
	CHECK(!hvSvmExitIsAmdOnly(kSvmExitException + 6));
	CHECK(!hvSvmExitIsAmdOnly(kSvmExitNpf));
}

TEST(hvexit_vmcall_is_exit_18_through_ud) {
	// VMCALL (0F 01 C1) is #UD on AMD; the #UD intercept decodes it and reports exit 18, whatever the bitmap says.
	const uint8_t vmcall[] = {0x0f, 0x01, 0xc1, 0x90};
	CHECK(hvUdAction(false, vmcall, 4, false) == HvUdAction::Vmcall);
	CHECK(hvUdAction(false, vmcall, 3, true) == HvUdAction::Vmcall);
	CHECK_EQ(kHvVmcallLength, 3u);
	// Fewer bytes than the instruction (the fetch stopped at an unmapped page) is not a VMCALL.
	CHECK(hvUdAction(false, vmcall, 2, false) == HvUdAction::InjectUd);
	CHECK(hvUdAction(false, nullptr, 0, true) == HvUdAction::ExceptionExit);
	// VMMCALL's bytes (0F 01 D9) and UD2 (0F 0B) are a plain #UD.
	const uint8_t vmmcall[] = {0x0f, 0x01, 0xd9};
	const uint8_t ud2[] = {0x0f, 0x0b, 0x90};
	CHECK(hvUdAction(false, vmmcall, 3, false) == HvUdAction::InjectUd);
	CHECK(hvUdAction(false, vmmcall, 3, true) == HvUdAction::ExceptionExit);
	CHECK(hvUdAction(false, ud2, 3, true) == HvUdAction::ExceptionExit);
	// An AMD-only instruction's exit is never decoded as a VMCALL.
	CHECK(hvUdAction(true, vmcall, 3, false) == HvUdAction::InjectUd);
}

TEST(hvexit_exception_interruption_info) {
	// #GP with its error code: VMX type 3 (hardware exception), bit 11, the code from EXITINFO1.
	HvVmxExit e = hvTranslateExit({kSvmExitException + 13, 0x18, 0, 0, 0});
	CHECK_EQ(e.reason, kVmxExceptionNmi);
	CHECK_EQ(e.intrInfo, kVmxIntrValid | kVmxIntrErrorCode | kVmxIntrTypeHwException << 8 | 13u);
	CHECK_EQ(e.intrError, 0x18u);
	// #PF: the address is the qualification and the linear address.
	e = hvTranslateExit({kSvmExitException + 14, 0x2, 0xdead000, 0, 0});
	CHECK_EQ(e.linear, 0xdead000u);
	CHECK_EQ(e.qualification, 0xdead000u);
	// #BP: a software exception, no error code.
	e = hvTranslateExit({kSvmExitException + 3, 0, 0, 0, 0});
	CHECK_EQ(e.intrInfo, kVmxIntrValid | kVmxIntrTypeSwException << 8 | 3u);
	// #UD for an AMD-only instruction (ruling 3).
	e = hvTranslateExit({0x81, 0, 0, 0, 0});
	CHECK_EQ(e.intrInfo, kVmxIntrValid | kVmxIntrTypeHwException << 8 | 6u);
	// NMI.
	e = hvTranslateExit({kSvmExitNmi, 0, 0, 0, 0});
	CHECK_EQ(e.intrInfo, kVmxIntrValid | kVmxIntrTypeNmi << 8 | 2u);
	CHECK(hvVectorHasErrorCode(8) && hvVectorHasErrorCode(17) && !hvVectorHasErrorCode(6) && !hvVectorHasErrorCode(16));
}

TEST(hvexit_instruction_length_from_nrip) {
	CHECK_EQ(hvTranslateExit({kSvmExitCpuid, 0, 0, 0x1000, 0x1002}).instrLen, 2u);
	CHECK_EQ(hvTranslateExit({kSvmExitNpf, 0, 0, 0x1000, 0}).instrLen, 0u);      // NRIP not saved
	CHECK_EQ(hvTranslateExit({kSvmExitHlt, 0, 0, 0x1000, 0x1100}).instrLen, 0u);   // not an instruction length
}
