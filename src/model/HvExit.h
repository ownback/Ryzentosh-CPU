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
// code without a VMX twin, -> 0x80000000 | 33; VINTR -> 7 (interrupt window); IRET -> 8 (NMI window); the SVM-only
// instructions (VMRUN 20, VMLOAD 21, VMSAVE 22, STGI/CLGI/SKINIT/INVLPGA 18) -> the nearest VMX instruction exit, which
// clients answer with #UD.

#pragma once

#include <stdint.h>

#include "HvGuestMem.h"

namespace RyzentoshCPUModel {

// VMX basic exit reasons.
constexpr uint32_t kVmxExceptionNmi = 0, kVmxExternalInterrupt = 1, kVmxTripleFault = 2, kVmxInterruptWindow = 7;
constexpr uint32_t kVmxCpuid = 10, kVmxHlt = 12, kVmxInvd = 13, kVmxInvlpg = 14, kVmxRdpmc = 15, kVmxRdtsc = 16;
constexpr uint32_t kVmxVmcall = 18, kVmxCrAccess = 28, kVmxMovDr = 29, kVmxIo = 30, kVmxRdmsr = 31, kVmxWrmsr = 32;
constexpr uint32_t kVmxPause = 40, kVmxEptViolation = 48, kVmxRdtscp = 51, kVmxPreemptionTimer = 52;
constexpr uint32_t kVmxWbinvd = 54, kVmxXsetbv = 55;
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
	uint64_t info1;   // EXITINFO1
	uint64_t info2;   // EXITINFO2
};

struct HvVmxExit {
	uint32_t reason;
	uint64_t qualification;
	uint64_t gpa;
};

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

} // namespace RyzentoshCPUModel
