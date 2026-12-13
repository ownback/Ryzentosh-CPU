// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Exits: the SVM exit as the VMX exit the framework expects, and which exits the kernel resolves (ADR-0004 §4.8,
// §4.10; A1 RE note Q3; addendum O4 and O17; PR-stage RE item 4 (O22); criterion 4). Pure logic, host-testable,
// kernel-safe.
//
// Resolved in the kernel, and only these (AppleHV `handle_exit`, 25G241); every other exit goes to user space with
// its VMX reason, qualification and GPA, and the run returns HV_SUCCESS:
//  -  1 external interrupt: only under run_until, and only if handle_irq resumes (below);
//  - 15 RDPMC: when the backend's RDPMC handling accepts it;
//  - 29 MOV-DR: always;
//  - 30 I/O: when a registered PIO notifier fired (hv_io_notifier_grp_fire), then RIP advances;
//  - 48 EPT violation: only under run_until, when the GPA is mapped and its page was loaded. Under plain run the page
//    is loaded and the exit still goes to user space; an unmapped GPA or a protection failure goes to user space;
//    any other failure, and (A1) the pin cap, make the run return HV_ERROR (HvGuestMem.h);
//  - 52 preemption timer: while the run_until deadline hasn't passed.
// handle_irq (O22): resume unless an AST is pending, the kick bit is set, or, only when a guest PMU is exposed, the
// guest's counters overflowed. A kick (hv_vcpus_exit) therefore reaches user space as exit 1 with HV_SUCCESS: the
// entry with an AST or kick pending enters anyway and exits at once (hvEnterForcesExit). Going to user space clears
// the kick bit.
//
// The translation (AMD APM vol. 2 appendix C exit codes and §15.7 EXITINFO; Intel SDM vol. 3 appendix C basic exit
// reasons and table 28-x qualifications). Design, not RE (ruling 4 on PR CPU#14): VMRUN refused the state, and any SVM
// code without a VMX twin, -> 0x80000000 | 33; VINTR -> 7 (interrupt window); IRET -> 8 (NMI window).
// Instructions behave as on an Intel Mac with the same guest (ruling 3 on the M2b checkpoint, PR CPU#14): the AMD-only
// ones (VMRUN, VMMCALL, VMLOAD, VMSAVE, STGI, CLGI, SKINIT, INVLPGA, RDPRU) are intercepted and raise #UD, which goes to
// user space as exit 0 with vector 6 only when the client's exception bitmap intercepts #UD and is injected otherwise;
// no exit 20, 21 or 22 is invented. VMCALL (0F 01 C1) is #UD on AMD: #UD is always intercepted, and the backend decodes
// the bytes at the guest's RIP and reports exit 18 (VMCALL exits unconditionally on Intel).

#pragma once

#include <stdint.h>

#include "HvGuestMem.h"

namespace RyzentoshCPUModel {

// VMX basic exit reasons.
constexpr uint32_t kVmxExceptionNmi = 0, kVmxExternalInterrupt = 1, kVmxTripleFault = 2, kVmxInterruptWindow = 7;
constexpr uint32_t kVmxCpuid = 10, kVmxHlt = 12, kVmxInvd = 13, kVmxInvlpg = 14, kVmxRdpmc = 15, kVmxRdtsc = 16;
constexpr uint32_t kVmxVmcall = 18, kVmxCrAccess = 28, kVmxMovDr = 29, kVmxIo = 30, kVmxRdmsr = 31, kVmxWrmsr = 32;
constexpr uint32_t kVmxPause = 40, kVmxEptViolation = 48, kVmxRdtscp = 51, kVmxPreemptionTimer = 52;
constexpr uint32_t kVmxTprBelowThreshold = 43, kVmxWbinvd = 54, kVmxXsetbv = 55;
constexpr uint32_t kVmxEntryFailure = 0x80000000u;

// SVM exit codes.
constexpr uint64_t kSvmExitCrRead = 0x00, kSvmExitCrWrite = 0x10, kSvmExitDrRead = 0x20, kSvmExitDrWrite = 0x30;
constexpr uint64_t kSvmExitException = 0x40, kSvmExitIntr = 0x60, kSvmExitNmi = 0x61, kSvmExitVintr = 0x64;
constexpr uint64_t kSvmExitRdtsc = 0x6e, kSvmExitRdpmc = 0x6f, kSvmExitCpuid = 0x72, kSvmExitInvd = 0x76;
constexpr uint64_t kSvmExitPause = 0x77, kSvmExitHlt = 0x78, kSvmExitInvlpg = 0x79, kSvmExitIoio = 0x7b;
constexpr uint64_t kSvmExitMsr = 0x7c, kSvmExitShutdown = 0x7f, kSvmExitVmmcall = 0x81, kSvmExitRdtscp = 0x87;
constexpr uint64_t kSvmExitWbinvd = 0x89, kSvmExitXsetbv = 0x8d, kSvmExitNpf = 0x400;
constexpr uint64_t kSvmExitInvalid = ~0ull;

struct HvSvmExit {
	uint64_t code;
	uint64_t info1;     // EXITINFO1
	uint64_t info2;     // EXITINFO2
	uint64_t rip;       // the guest RIP the exit saved
	uint64_t nextRip;   // NRIP (0: not saved for this exit)
};

// The exit as the VMCS's exit-information slots (81..91) report it.
struct HvVmxExit {
	uint32_t reason;
	uint64_t qualification;
	uint64_t gpa;
	uint32_t intrInfo;    // exit interruption information (exceptions, NMI): valid 31, error code 11, type 10:8, vector
	uint32_t intrError;   // its error code
	uint32_t instrLen;    // NRIP - RIP when the exit saved NRIP
	uint64_t linear;      // guest linear address (#PF)
};

// VMX interruption-information bits and types (Intel SDM vol. 3 §25.9.2).
constexpr uint32_t kVmxIntrValid = 1u << 31, kVmxIntrErrorCode = 1u << 11;
constexpr uint32_t kVmxIntrTypeExternal = 0, kVmxIntrTypeNmi = 2, kVmxIntrTypeHwException = 3;
constexpr uint32_t kVmxIntrTypeSwInterrupt = 4, kVmxIntrTypePrivSwException = 5, kVmxIntrTypeSwException = 6;
// Whether exception `vector` pushes an error code (#DF, #TS, #NP, #SS, #GP, #PF, #AC, #CP).
bool hvVectorHasErrorCode(uint32_t vector);

HvVmxExit hvTranslateExit(const HvSvmExit &exit);

struct HvExitContext {
	bool runUntil;           // hv_vcpu_run_until (true) or hv_vcpu_run
	bool astPending;
	bool kickPending;
	bool pmuExposed;
	bool guestPmi;           // the guest's counters overflowed
	bool rdpmcAccepted;      // reason 15
	bool pioNotifierFired;   // reason 30
	HvNpfResult npf;         // reason 48: hvMemFault's answer
	bool deadlinePassed;     // reason 52
};

enum class HvExitAction : uint8_t { Resume, ToUser, Error };

struct HvExitDecision {
	HvExitAction action;
	uint32_t result;   // the run's return value when action != Resume: HV_SUCCESS (ToUser) or HV_ERROR (Error)
	bool clearKick;    // going to user space clears the kick bit
};

HvExitDecision hvDecideExit(uint32_t vmxReason, const HvExitContext &context);

// handle_irq's answer for exit 1 under run_until: true resumes the guest.
bool hvIrqResume(bool astPending, bool kickPending, bool pmuExposed, bool guestPmi);

// Before VMRUN: an AST or kick pending makes the guest exit at once (exit 1).
bool hvEnterForcesExit(bool astPending, bool kickPending);

// ---- #UD and the AMD-only instructions (ruling 3) ----------------------------------------------------------------
constexpr uint32_t kHvVmcallLength = 3;   // 0F 01 C1

// VMRUN 0x80, VMMCALL 0x81, VMLOAD 0x82, VMSAVE 0x83, STGI 0x84, CLGI 0x85, SKINIT 0x86, INVLPGA 0x7a, RDPRU 0x8e.
bool hvSvmExitIsAmdOnly(uint64_t code);

enum class HvUdAction : uint8_t {
	Vmcall,          // exit 18 to user space (RIP unchanged; the instruction length is kHvVmcallLength)
	ExceptionExit,   // exit 0 to user space with vector 6 (the client's exception bitmap has bit 6)
	InjectUd,        // inject #UD into the guest and resume
};
// A #UD intercept (amdOnly false; `fetched` holds the `length` instruction bytes readable at the guest's RIP) or an
// AMD-only instruction's intercept (amdOnly true; the bytes aren't looked at).
HvUdAction hvUdAction(bool amdOnly, const uint8_t *fetched, uint32_t length, bool clientInterceptsUd);

} // namespace RyzentoshCPUModel
