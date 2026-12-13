// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The VMCB intercepts from the client's VMX controls, default-deny (ADR-0004 §4.8, §4.9; M2b item 2d, slice 1).
// Pure logic, host-testable, kernel-safe.
//
// The control area is rebuilt on every run from this function, never copied from client state. The client's controls
// can only add intercepts on top of the always-on set, never remove one:
//  - INTR, NMI, SMI, INIT (a physical event always leaves the guest; PR-stage RE item 4), SHUTDOWN (a guest triple
//    fault never resets the host CPU; exit 2), task switch (exit 9), CPUID (exit 10) and INVD (exit 13), which VMX
//    exits on unconditionally, XSETBV (exit 55, emulated with the §4.9 rules), IOIO (every port: the all-ones I/O
//    permission map) and MSR (the kernel's permission map);
//  - the SVM instructions VMRUN, VMMCALL, VMLOAD, VMSAVE, STGI, CLGI, SKINIT, INVLPGA and RDPRU (they raise #UD as on
//    Intel, ruling 3 on the M2b checkpoint);
//  - the exceptions #DB (1) and #AC (17) (the endless-delivery class, CVE-2015-5307/8104), #UD (6: VMCALL is decoded
//    from it, ruling 3) and #MC (18: re-raised on the host).
// From the client (Intel SDM vol. 3 §25.6; AMD APM vol. 2 §15.9-§15.13), each VMX control mapped to the SVM intercept
// that exits on the same instructions:
//  - pin: nothing (external-interrupt and NMI exiting are forced; the preemption timer is the run loop's, §4.8);
//  - proc: interrupt-window -> VINTR; HLT; INVLPG; MWAIT -> MWAIT and MWAIT_CONDITIONAL; RDPMC; RDTSC; CR3-load ->
//    CR3 write, CR3-store -> CR3 read; CR8-load/store -> CR8 write/read only without the TPR shadow (V_TPR
//    virtualizes CR8 as the shadow does); MOV-DR -> DR0-7 reads and writes; MONITOR; PAUSE;
//  - proc2 (only with "activate secondary controls"): descriptor-table exiting -> the eight GDTR/IDTR/LDTR/TR read and
//    write intercepts; WBINVD; RDTSCP is intercepted unless "enable RDTSCP" is set and RDTSC exiting is clear (VMX
//    raises #UD without the enable, and exits 51 with both); INVPCID is intercepted unless "enable INVPCID" is set
//    and INVLPG exiting is clear (VMX raises #UD without the enable, and exits 58 with both; the run loop answers SVM
//    exit 0xA2 accordingly, since proc2 bit 12 is advertised);
//  - the exception bitmap -> the exception intercepts;
//  - a non-zero CR0 or CR4 guest/host mask -> CR0 or CR4 write intercepts (the run loop answers a write that changes
//    no owned bit itself, as VMX doesn't exit on it).
// The kernel's own: host debug state (volatile_state) forces the MOV-DR intercepts (§4.10); a TPR threshold forces the
// CR8 write intercept (exit 43, §4.8); the NMI-window step intercepts IRET, and while its single step is armed every
// exception vector (§4.8).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

// VMX control bits (Intel SDM vol. 3 tables 25-5, 25-6, 25-7).
constexpr uint32_t kVmxProcIntrWindow = 1u << 2, kVmxProcHlt = 1u << 7, kVmxProcInvlpg = 1u << 9;
constexpr uint32_t kVmxProcMwait = 1u << 10, kVmxProcRdpmc = 1u << 11, kVmxProcRdtsc = 1u << 12;
constexpr uint32_t kVmxProcCr3Load = 1u << 15, kVmxProcCr3Store = 1u << 16, kVmxProcCr8Load = 1u << 19;
constexpr uint32_t kVmxProcCr8Store = 1u << 20, kVmxProcTprShadow = 1u << 21, kVmxProcNmiWindow = 1u << 22;
constexpr uint32_t kVmxProcMovDr = 1u << 23, kVmxProcMonitor = 1u << 29, kVmxProcPause = 1u << 30;
constexpr uint32_t kVmxProcSecondary = 1u << 31;
constexpr uint32_t kVmxProc2DescTable = 1u << 2, kVmxProc2Rdtscp = 1u << 3, kVmxProc2Wbinvd = 1u << 6;
constexpr uint32_t kVmxProc2Invpcid = 1u << 12;
// Intercept vector 5 (VMCB 0x014, AMD APM vol. 2 table B-1): bit 2 INVPCID; its exit code is 0xA2.
constexpr uint32_t kSvmV5Invpcid = 1u << 2;
constexpr uint64_t kSvmExitInvpcid = 0xA2;

struct HvSvmControlInputs {
	uint32_t proc;            // VMCS 0x4002
	uint32_t proc2;           // VMCS 0x401e (ignored without kVmxProcSecondary)
	uint32_t exceptionBitmap; // VMCS 0x4004
	uint64_t cr0Mask;         // VMCS 0x6000
	uint64_t cr4Mask;         // VMCS 0x6002
	bool hostDebugState;      // the vCPU thread has host debug state
	bool tprThreshold;        // the client's TPR threshold is non-zero
	bool iretIntercept;       // NMI-window emulation waits for an IRET
	bool stepArmed;           // NMI-window emulation single-steps the IRET
};

struct HvSvmIntercepts {
	uint32_t cr;    // VMCB 0x000: reads 15:0, writes 31:16
	uint32_t dr;    // 0x004
	uint32_t exc;   // 0x008
	uint32_t vec3;  // 0x00C
	uint32_t vec4;  // 0x010
	uint32_t vec5;  // 0x014
};

// The always-on set (the floor every result contains).
HvSvmIntercepts hvSvmInterceptFloor();
HvSvmIntercepts hvSvmIntercepts(const HvSvmControlInputs &in);

} // namespace RyzentoshCPUModel
