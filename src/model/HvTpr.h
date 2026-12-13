// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The TPR (ADR-0004 §4.8; A1 RE note Q4; A0 Q5, Q7; criterion 4). Pure logic, host-testable, kernel-safe.
//
// Facts:
//  - VZ needs TPR-shadow semantics (proc bit 21, TPR threshold 0) but never supplies a virtual-APIC page: AppleHV keeps
//    it kernel-private and copies the TPR register (RW slot) into it on entry. So the backend owns the TPR.
//  - On SVM that is the VMCB's V_TPR (bits 3:0 = CR8 = TPR[7:4]) with V_INTR_MASKING on and CR8 reads and writes
//    not intercepted: the guest's MOV CR8 never exits (AMD APM vol. 2 §15.21.4).
//  - The TPR register (hv_x86_reg_t TPR) is the APIC TPR byte. V_TPR holds its priority class only, so the byte the
//    client wrote survives a run in which the guest didn't change the class; a class the guest changed reads back as
//    class << 4.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

// The V_TPR to load before VMRUN.
uint8_t hvVTprForEntry(uint64_t tpr);
// The TPR register after the exit.
uint64_t hvTprAfterExit(uint64_t tprAtEntry, uint8_t vTprAtExit);

// VMX's TPR-threshold rule with the TPR shadow on (Intel SDM vol. 3 §30.1.2; ADR-0004 §4.8): exit 43 when the TPR's
// priority class VTPR[7:4] is below the threshold's bits 3:0, checked right after VM entry and after a guest MOV to
// CR8 (trap-like: RIP past the instruction). On SVM a non-zero threshold intercepts CR8 writes (HvSvmControls.h).
bool hvTprBelowThreshold(uint64_t tpr, uint64_t threshold);
// The TPR byte a guest MOV to CR8 leaves: CR8[3:0] is TPR[7:4], TPR[3:0] reads as 0.
uint64_t hvTprFromCr8(uint64_t cr8);

struct HvTprControls {
	bool interceptCr8Read;
	bool interceptCr8Write;
	bool vIntrMasking;
};
HvTprControls hvTprControls();

} // namespace RyzentoshCPUModel
