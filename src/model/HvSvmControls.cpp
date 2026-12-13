// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The VMCB intercepts from the client's VMX controls, default-deny (HvSvmControls.h).

#include "HvSvmControls.h"

#include "HvVmcb.h"

namespace RyzentoshCPUModel {

namespace {

using namespace vmcb;

// Vector 3 and 4 bits HvVmcb.h doesn't name (AMD APM vol. 2 table 15-7 and 15-8, VMCB offsets 0x00C and 0x010).
constexpr uint32_t kV3IdtrRead = 1u << 6, kV3TrWrite = 1u << 13;   // 6..13: IDTR, GDTR, LDTR, TR reads, then writes
constexpr uint32_t kV3Rdtsc = 1u << 14, kV3Invlpg = 1u << 25;
constexpr uint32_t kV4Rdpru = 1u << 14;
constexpr uint32_t kCrWrite0 = 1u << 16, kCrRead3 = 1u << 3, kCrWrite3 = 1u << 19, kCrWrite4 = 1u << 20;
constexpr uint32_t kCrRead8 = 1u << 8, kCrWrite8 = 1u << 24;
constexpr uint32_t kDrAll = 0x00FF00FFu;   // DR0-7 reads and writes
constexpr uint32_t kExcDb = 1u << 1, kExcUd = 1u << 6, kExcAc = 1u << 17;

} // namespace

HvSvmIntercepts hvSvmInterceptFloor() {
	HvSvmIntercepts f = {};
	f.exc = kExcDb | kExcUd | kExcAc | kExcMc;
	f.vec3 = kV3Intr | kV3Nmi | kV3Smi | kV3Init | kV3Cpuid | kV3Invd | kV3Invlpga | kV3Ioio | kV3Msr | kV3TaskSwitch |
	         kV3Shutdown;
	f.vec4 = kV4Vmrun | kV4Vmmcall | kV4Vmload | kV4Vmsave | kV4Stgi | kV4Clgi | kV4Skinit | kV4Xsetbv | kV4Rdpru;
	return f;
}

HvSvmIntercepts hvSvmIntercepts(const HvSvmControlInputs &in) {
	HvSvmIntercepts r = hvSvmInterceptFloor();
	const uint32_t p = in.proc;
	const uint32_t p2 = (p & kVmxProcSecondary) != 0 ? in.proc2 : 0;
	if ((p & kVmxProcIntrWindow) != 0)
		r.vec3 |= kV3Vintr;
	if ((p & kVmxProcHlt) != 0)
		r.vec3 |= kV3Hlt;
	if ((p & kVmxProcInvlpg) != 0)
		r.vec3 |= kV3Invlpg;
	if ((p & kVmxProcMwait) != 0)
		r.vec4 |= kV4Mwait | kV4MwaitCond;
	if ((p & kVmxProcMonitor) != 0)
		r.vec4 |= kV4Monitor;
	if ((p & kVmxProcRdpmc) != 0)
		r.vec3 |= kV3Rdpmc;
	if ((p & kVmxProcRdtsc) != 0)
		r.vec3 |= kV3Rdtsc;
	if ((p & kVmxProcPause) != 0)
		r.vec3 |= kV3Pause;
	if ((p & kVmxProcCr3Load) != 0)
		r.cr |= kCrWrite3;
	if ((p & kVmxProcCr3Store) != 0)
		r.cr |= kCrRead3;
	if ((p & kVmxProcTprShadow) == 0) {
		if ((p & kVmxProcCr8Load) != 0)
			r.cr |= kCrWrite8;
		if ((p & kVmxProcCr8Store) != 0)
			r.cr |= kCrRead8;
	}
	if ((p & kVmxProcMovDr) != 0 || in.hostDebugState)
		r.dr |= kDrAll;
	if ((p2 & kVmxProc2DescTable) != 0)
		for (uint32_t b = kV3IdtrRead; b <= kV3TrWrite; b <<= 1)
			r.vec3 |= b;
	if ((p2 & kVmxProc2Wbinvd) != 0)
		r.vec4 |= kV4Wbinvd;
	if ((p2 & kVmxProc2Rdtscp) == 0 || (p & kVmxProcRdtsc) != 0)
		r.vec4 |= kV4Rdtscp;
	if ((p2 & kVmxProc2Invpcid) == 0 || (p & kVmxProcInvlpg) != 0)
		r.vec5 |= kSvmV5Invpcid;
	if (in.cr0Mask != 0)
		r.cr |= kCrWrite0;
	if (in.cr4Mask != 0)
		r.cr |= kCrWrite4;
	if (in.tprThreshold)
		r.cr |= kCrWrite8;
	if (in.iretIntercept)
		r.vec3 |= kV3Iret;
	r.exc |= in.exceptionBitmap;
	if (in.stepArmed)
		r.exc = ~0u;
	return r;
}

} // namespace RyzentoshCPUModel
