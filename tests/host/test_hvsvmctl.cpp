// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.9 default-deny control area (M2b item 2d, slice 1): whatever the client's controls say, the always-on
// intercepts stay; each VMX control maps to the SVM intercept that exits on the same instructions.

#include "check.h"
#include "../../src/model/HvSvmControls.h"
#include "../../src/model/HvVmcb.h"

using namespace RyzentoshCPUModel;

namespace {

bool contains(const HvSvmIntercepts &r, const HvSvmIntercepts &f) {
	return (r.cr & f.cr) == f.cr && (r.dr & f.dr) == f.dr && (r.exc & f.exc) == f.exc && (r.vec3 & f.vec3) == f.vec3 &&
	       (r.vec4 & f.vec4) == f.vec4 && (r.vec5 & f.vec5) == f.vec5;
}

uint64_t gSeed = 0x9e3779b97f4a7c15ull;
uint64_t next() {
	gSeed ^= gSeed << 13;
	gSeed ^= gSeed >> 7;
	gSeed ^= gSeed << 17;
	return gSeed;
}

} // namespace

TEST(hvsvmctl_floor_is_the_adr_list) {
	const HvSvmIntercepts f = hvSvmInterceptFloor();
	// Vector 3 (APM table 15-7): INTR 0, NMI 1, SMI 2, INIT 3, CPUID 18, INVD 22, INVLPGA 26, IOIO 27, MSR 28, task
	// switch 29, SHUTDOWN 31.
	CHECK(f.vec3 == ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 18) | (1u << 22) | (1u << 26) | (1u << 27) |
	                 (1u << 28) | (1u << 29) | (1u << 31)));
	// Vector 4 (table 15-8): VMRUN 0, VMMCALL 1, VMLOAD 2, VMSAVE 3, STGI 4, CLGI 5, SKINIT 6, XSETBV 13, RDPRU 14.
	CHECK(f.vec4 == ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 13) |
	                 (1u << 14)));
	CHECK(f.exc == ((1u << 1) | (1u << 6) | (1u << 17) | (1u << 18)));   // #DB, #UD, #AC, #MC
	CHECK(f.cr == 0 && f.dr == 0);
}

TEST(hvsvmctl_client_controls_never_remove_the_floor) {
	const HvSvmIntercepts f = hvSvmInterceptFloor();
	HvSvmControlInputs zero = {};
	CHECK(contains(hvSvmIntercepts(zero), f));
	HvSvmControlInputs ones = {~0u, ~0u, ~0u, ~0ull, ~0ull, true, true, true, true};
	CHECK(contains(hvSvmIntercepts(ones), f));
	bool all = true;
	for (int i = 0; i < 5000 && all; i++) {
		const uint64_t a = next(), b = next();
		HvSvmControlInputs in = {static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), static_cast<uint32_t>(b),
		                         next() & 3, next() & 1, (b >> 32 & 1) != 0, (b >> 33 & 1) != 0, (b >> 34 & 1) != 0,
		                         (b >> 35 & 1) != 0};
		all = contains(hvSvmIntercepts(in), f);
	}
	CHECK(all);
}

TEST(hvsvmctl_proc_controls_map) {
	HvSvmControlInputs in = {};
	const HvSvmIntercepts none = hvSvmIntercepts(in);
	CHECK((none.vec3 & vmcb::kV3Hlt) == 0);
	CHECK((none.vec4 & vmcb::kV4Rdtscp) != 0);   // no "enable RDTSCP": #UD as on VMX
	CHECK(none.dr == 0 && none.cr == 0);
	in.proc = kVmxProcHlt | kVmxProcMwait | kVmxProcMonitor | kVmxProcPause | kVmxProcIntrWindow | kVmxProcRdpmc;
	HvSvmIntercepts r = hvSvmIntercepts(in);
	CHECK((r.vec3 & vmcb::kV3Hlt) != 0 && (r.vec3 & vmcb::kV3Pause) != 0 && (r.vec3 & vmcb::kV3Vintr) != 0);
	CHECK((r.vec3 & vmcb::kV3Rdpmc) != 0);
	CHECK((r.vec4 & (vmcb::kV4Mwait | vmcb::kV4MwaitCond | vmcb::kV4Monitor)) ==
	      (vmcb::kV4Mwait | vmcb::kV4MwaitCond | vmcb::kV4Monitor));
	in.proc = kVmxProcCr3Load | kVmxProcCr3Store | kVmxProcCr8Load | kVmxProcCr8Store | kVmxProcMovDr;
	r = hvSvmIntercepts(in);
	CHECK(r.cr == ((1u << 19) | (1u << 3) | (1u << 24) | (1u << 8)));
	CHECK(r.dr == 0x00FF00FFu);
	in.proc |= kVmxProcTprShadow;   // V_TPR virtualizes CR8 as the TPR shadow does
	r = hvSvmIntercepts(in);
	CHECK(r.cr == ((1u << 19) | (1u << 3)));
	in.tprThreshold = true;         // exit 43 needs the CR8 writes
	r = hvSvmIntercepts(in);
	CHECK((r.cr & (1u << 24)) != 0 && (r.cr & (1u << 8)) == 0);
}

TEST(hvsvmctl_rdtscp_follows_vmx) {
	HvSvmControlInputs in = {};
	in.proc = kVmxProcSecondary;
	in.proc2 = kVmxProc2Rdtscp;
	CHECK((hvSvmIntercepts(in).vec4 & vmcb::kV4Rdtscp) == 0);   // enabled, RDTSC not exiting: native
	in.proc |= kVmxProcRdtsc;
	CHECK((hvSvmIntercepts(in).vec4 & vmcb::kV4Rdtscp) != 0);   // exit 51
	in.proc = 0;                                                  // proc2 ignored without the secondary controls
	CHECK((hvSvmIntercepts(in).vec4 & vmcb::kV4Rdtscp) != 0);
}

TEST(hvsvmctl_invpcid_follows_vmx) {
	HvSvmControlInputs in = {};
	CHECK((hvSvmIntercepts(in).vec5 & kSvmV5Invpcid) != 0);   // no "enable INVPCID": #UD as on VMX
	in.proc = kVmxProcSecondary;
	in.proc2 = kVmxProc2Invpcid;
	CHECK((hvSvmIntercepts(in).vec5 & kSvmV5Invpcid) == 0);   // enabled, INVLPG not exiting: native
	in.proc |= kVmxProcInvlpg;
	CHECK((hvSvmIntercepts(in).vec5 & kSvmV5Invpcid) != 0);   // exit 58
}

TEST(hvsvmctl_proc2_needs_the_secondary_controls) {
	HvSvmControlInputs in = {};
	in.proc2 = kVmxProc2DescTable | kVmxProc2Wbinvd;
	HvSvmIntercepts r = hvSvmIntercepts(in);
	CHECK((r.vec3 & 0x3FC0u) == 0 && (r.vec4 & vmcb::kV4Wbinvd) == 0);
	in.proc = kVmxProcSecondary;
	r = hvSvmIntercepts(in);
	CHECK((r.vec3 & 0x3FC0u) == 0x3FC0u);   // GDTR/IDTR/LDTR/TR reads and writes
	CHECK((r.vec4 & vmcb::kV4Wbinvd) != 0);
}

TEST(hvsvmctl_kernel_inputs) {
	HvSvmControlInputs in = {};
	in.hostDebugState = true;
	CHECK(hvSvmIntercepts(in).dr == 0x00FF00FFu);
	in = {};
	in.cr0Mask = 1;
	in.cr4Mask = 0x2000;
	CHECK(hvSvmIntercepts(in).cr == ((1u << 16) | (1u << 20)));
	in = {};
	in.exceptionBitmap = 1u << 14;
	CHECK((hvSvmIntercepts(in).exc & (1u << 14)) != 0);
	in.iretIntercept = true;
	CHECK((hvSvmIntercepts(in).vec3 & vmcb::kV3Iret) != 0);
	in.stepArmed = true;
	CHECK(hvSvmIntercepts(in).exc == ~0u);
}
