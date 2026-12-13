// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The MSR traps and the MSR permission map (ADR-0004 §4.3, §4.10; A0 Q1, Q5; A1 RE note Q4; addendum O16; PR-stage
// RE 2 items 1, 2 and 4; criterion 4). Pure logic, host-testable, kernel-safe.
//
// Facts (AppleHV 3D8ED9BA, PR-stage RE 2):
//  - Thread traps 3 and 4 (managed MSR on/off) take the framework's MSR index, not the MSR number. Thread trap 10
//    (set_msr_access) takes (flags << 32) | index, with READ (1) and WRITE (2) separate bits; unknown flags are
//    ignored. hv_vcpu_enable_native_msr(msr, true) is thread trap 3, then thread trap 10 with flags 3; false is
//    thread trap 4 (RE note Q4).
//  - The index -> MSR table is AppleHV's msr_rlut (154 entries; numbers only, PROVENANCE.md). Index 0 is a sentinel
//    and is refused.
//  - Traps 3/4: index 0 or above 0x99 -> HV_BAD_ARGUMENT; not in msr_all_ids -> HV_UNSUPPORTED; above 0x8F a
//    successful no-op; trap 3 with the PMC twin (index +- 8 within 8..0x17) managed -> HV_BUSY; more than 0xFD stored
//    entries -> HV_NO_RESOURCES. The order of the msr_all_ids check and the no-op above 0x8F is not recorded (M).
//  - Trap 10: index 0 or above 0x99 -> HV_BAD_ARGUMENT; not in msr_all_ids -> HV_UNSUPPORTED; 1..0x8F must be
//    managed, else HV_BAD_ARGUMENT; WRITE on 0x18-0x1F, 0x24, 0x26 or 0x96 -> HV_BAD_ARGUMENT, nothing changed;
//    0x90 (TSC): only the read bit changes, WRITE ignored, success; 0x91-0x99: READ and WRITE independent.
//  - msr_all_ids: indices 0-6 and 0x90-0x96 always; the others depend on CPUID. AppleHV's rules are Intel's; on AMD
//    the backend offers only the MSRs this CPU has (design): SPEC_CTRL (7), ARCH_CAPABILITIES (0x97), PRED_CMD
//    (0x98), FLUSH_CMD (0x99) when enumerated, and none of the Intel PMU/LBR/uncore ranges (8..0x8F otherwise).
//  - VZ makes exactly these native (O16): 0xc0000081-84, 0xc0000100-102, 0x174-176 and 0x10. A guest TSC write is
//    never native: it always exits to user space (RE 2 item 4), and SVM applies TSC_OFFSET to reads only.
//  - MSRPM (AMD APM vol. 2 §15.11): 8 KiB, two bits per MSR (read intercept, then write intercept) in three 2 KiB
//    ranges: 0000_0000-0000_1FFF at 0x000, C000_0000-C000_1FFF at 0x800, C001_0000-C001_1FFF at 0x1000. EFER is
//    always intercepted (the VMCB holds the guest's).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvMsrIndexMax = 0x99;
constexpr uint32_t kHvMsrAccessRead = 1;
constexpr uint32_t kHvMsrAccessWrite = 2;
constexpr uint32_t kHvMsrpmBytes = 0x2000;
constexpr uint32_t kHvMsrIndexManagedMax = 0x8F;   // traps 3/4 are no-ops above it
constexpr uint32_t kHvMsrIndexTsc = 0x90;
constexpr uint32_t kHvMsrIndexDebugctl = 0x96;
constexpr uint32_t kHvMsrStoreMax = 0xFD;
constexpr uint32_t kHvMsrWords = (kHvMsrIndexMax + 64) / 64;   // one bit per index 0..0x99

constexpr uint32_t kMsrTsc = 0x10;
constexpr uint32_t kMsrSysenterCs = 0x174, kMsrSysenterEsp = 0x175, kMsrSysenterEip = 0x176;
constexpr uint32_t kMsrEfer = 0xC0000080u;
constexpr uint32_t kMsrStar = 0xC0000081u, kMsrLstar = 0xC0000082u, kMsrCstar = 0xC0000083u;
constexpr uint32_t kMsrSfmask = 0xC0000084u;
constexpr uint32_t kMsrFsBase = 0xC0000100u, kMsrGsBase = 0xC0000101u, kMsrKernelGsBase = 0xC0000102u;
constexpr uint32_t kMsrTscAux = 0xC0000103u;
constexpr uint32_t kMsrSpecCtrl = 0x48, kMsrPredCmd = 0x49, kMsrArchCapabilitiesNum = 0x10A, kMsrFlushCmd = 0x10B;
constexpr uint32_t kMsrDebugctl = 0x1D9;

// The framework's index -> MSR number; 0 for an index without one or above kHvMsrIndexMax.
uint32_t hvMsrNumber(uint32_t index);
// MSR number -> the framework's index; false if it has none.
bool hvMsrIndexOf(uint32_t msr, uint32_t *index);

// Thread traps 3 and 4's argument: kHvSuccess and *index, or HV_BAD_ARGUMENT for index 0 or above 0x99.
uint32_t hvDecodeManagedMsr(uint64_t arg, uint32_t *index);

// What the backend applies for a client's pass-through request (host safety above).
struct HvMsrPassthrough {
	bool readNative;
	bool writeNative;
};

struct HvMsrAccess {
	uint32_t index;
	bool read;    // READ: guest RDMSR passes through
	bool write;   // WRITE: guest WRMSR passes through
};
// Thread trap 10's argument: HV_BAD_ARGUMENT for index 0 or above 0x99.
uint32_t hvDecodeMsrAccess(uint64_t arg, HvMsrAccess *out);

// msr_all_ids: one bit per index.
struct HvMsrAllIds {
	uint64_t bits[kHvMsrWords];
};
bool hvMsrAllIdsHas(const HvMsrAllIds &ids, uint32_t index);
void hvMsrAllIdsSet(HvMsrAllIds &ids, uint32_t index);
// What this AMD CPU has (the adapter reads CPUID: SPEC_CTRL from 8000_0008.EBX IBRS/SSBD or 7.0.EDX[26],
// ARCH_CAPABILITIES from 7.0.EDX[29], PRED_CMD from 8000_0008.EBX[12] or 7.0.EDX[26], FLUSH_CMD from 7.0.EDX[28]).
struct HvMsrCpuFacts {
	bool specCtrl;
	bool archCapabilities;
	bool predCmd;
	bool flushCmd;
};
HvMsrAllIds hvMsrAllIdsAmd(const HvMsrCpuFacts &facts);
// Those facts from CPUID 7.0 EDX and 8000_0008 EBX (design: AMD enumerates IBRS 14, STIBP 15, SSBD 24, PSFD 28 and
// IBPB 12 in 8000_0008 EBX; the Intel bits 7.0 EDX 26/27/31 count too).
HvMsrCpuFacts hvMsrCpuFactsAmd(uint32_t edx7, uint32_t ebx80000008);
// The SPEC_CTRL bits this CPU has: IBRS (0), STIBP (1), SSBD (2), PSFD (7). Any other bit #GPs on WRMSR.
uint64_t hvSpecCtrlMask(uint32_t ebx80000008, uint32_t edx7);
// The linear-address width the canonical checks use: 57 with LA57 (CPUID 7.0 ECX[16]), else 48.
uint32_t hvVirtualAddressBits(uint32_t ecx7);

// The SVM features that decide how a native MSR is switched: V_SPEC_CTRL (CPUID 8000_000A EDX[20]) and LBR
// virtualization (EDX[1], turned on in every VMCB that can have it).
struct HvMsrHw {
	bool vSpecCtrl;
	bool lbrVirt;
};

// One vCPU's managed set and native-access bits, zero-initialized at vcpu_create.
struct HvMsrState {
	uint64_t managed[kHvMsrWords];
	uint64_t nativeRead[kHvMsrWords];
	uint64_t nativeWrite[kHvMsrWords];
	uint32_t managedCount;
};
// Thread trap 3 (enable true) and 4 (enable false). Trap 4 also drops the index's native access.
uint32_t hvMsrManage(HvMsrState &state, const HvMsrAllIds &ids, uint64_t arg, bool enable);
// Thread trap 10.
uint32_t hvMsrSetAccess(HvMsrState &state, const HvMsrAllIds &ids, uint64_t arg);
bool hvMsrIsManaged(const HvMsrState &state, uint32_t index);
// The native access an index has now, after hvMsrPassthrough's host-safety rule.
HvMsrPassthrough hvMsrNativeOf(const HvMsrState &state, uint32_t index, const HvMsrHw &hw);

// The MSRPM byte and the read-intercept bit of `msr` (the write-intercept bit is *bit + 1); false outside the ranges.
bool hvMsrpmBit(uint32_t msr, uint32_t *byteOffset, uint32_t *bit);

// The access applied for a client's request: Intercept-class MSRs never pass through, the TSC's write never does.
HvMsrPassthrough hvMsrPassthrough(uint32_t msr, bool wantRead, bool wantWrite, const HvMsrHw &hw);

// How a guest value of `msr` reaches the hardware while the guest runs with the MSR native (security review of
// hvMsrPassthrough, Architect, PR CPU#14). VMRUN/#VMEXIT switch only the VMCB save area; VMLOAD/VMSAVE (HvSvmRun.S)
// switch FS/GS/TR/LDTR (bases included), KERNEL_GS_BASE, STAR/LSTAR/CSTAR/SFMASK and SYSENTER_CS/ESP/EIP. Everything
// else keeps the host's value unless the run loop swaps it, so:
//  - Vmload: the eight MSRs above plus FS/GS base: native-capable as they are.
//  - Vmcb: SPEC_CTRL (0x48) when the CPU has V_SPEC_CTRL (CPUID 8000_000A EDX[20]): the VMCB's SPEC_CTRL field;
//    DEBUGCTL (0x1D9) under LBR virtualization (VMRUN/#VMEXIT switch the VMCB's DBGCTL; its WRITE is never native,
//    trap 10 refuses it). Without LBR virtualization DEBUGCTL is Intercept: a hand swap would run host code with the
//    guest's BTF/LBR bits.
//  - Manual: the run loop saves the host value, loads the guest's before VMRUN and restores the host's right after
//    #VMEXIT, with interrupts still off and before any host code that could read it: TSC_AUX (0xC0000103; index 6
//    stays native-capable, as on Apple) and SPEC_CTRL without V_SPEC_CTRL.
//  - TscOffset: the TSC (0x10): reads native through TSC_OFFSET, writes always intercepted (exit to user space).
//  - Stateless: PRED_CMD (0x49) and FLUSH_CMD (0x10B) are write-only commands with no state to leak or corrupt;
//    ARCH_CAPABILITIES (0x10A) is read-only (a native read gives the hardware's value, as on a Mac; a write #GPs).
//  - Intercept: every other MSR, EFER included: never native, whatever the client asks (on AMD the Intel PMU, LBR and
//    uncore ranges 8..0x8F are refused earlier, not in msr_all_ids).
enum class HvMsrSwitch : uint8_t { Vmload, Vmcb, Manual, TscOffset, Stateless, Intercept };
HvMsrSwitch hvMsrNativeSwitch(uint32_t msr, const HvMsrHw &hw);

// The MSRs the run loop must swap by hand for this vCPU: TSC_AUX always (RDTSCP and RDPID read it natively whatever
// its MSRPM bits, and SVM has no RDPID intercept), then every other Manual MSR the vCPU manages or has native. Returns
// the count written to out (at most `max`).
uint32_t hvMsrManualSwapList(const HvMsrState &state, const HvMsrHw &hw, uint32_t *out, uint32_t max);

// Applies hvMsrPassthrough to an MSRPM (a set bit intercepts). False if the MSR is outside the map.
bool hvMsrpmApply(uint8_t *msrpm, uint32_t msr, bool wantRead, bool wantWrite, const HvMsrHw &hw);

} // namespace RyzentoshCPUModel
