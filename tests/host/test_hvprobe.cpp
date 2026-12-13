// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.2: RyzentoshCPUHV's probe() gates. The bench values are §4.2's (native CPUID on 25G241, read-only
// tools/pcheck/cpuidump, 2026-12-07): leaf 1 EAX 0x00a60f12, Fn8000_000A EBX 32768, EDX 0x1ebfbcff. The extended
// maximum leaf and Fn8000_0001 ECX are synthetic values with the bits the gates read. VM_CR is runtime-only (O8): the
// tests cover enabled-and-locked, enabled-and-unlocked and both disabled forms.

#include <cstring>

#include "check.h"
#include "../../src/model/HvProbe.h"

using namespace RyzentoshCPUModel;

namespace {

constexpr uint32_t kAmdEbx = 0x68747541u, kAmdEdx = 0x69746e65u, kAmdEcx = 0x444d4163u;        // "AuthenticAMD"
constexpr uint32_t kIntelEbx = 0x756e6547u, kIntelEdx = 0x49656e69u, kIntelEcx = 0x6c65746eu;  // "GenuineIntel"
constexpr uint32_t kBenchLeaf1Eax = 0x00a60f12u;   // family 19h, model 0x61, stepping 2 (Raphael)
constexpr uint32_t kZen3Leaf1Eax = 0x00a20f10u;    // family 19h, model 0x21 (Vermeer)
constexpr uint32_t kZen2Leaf1Eax = 0x00870f10u;    // family 17h, model 0x71
constexpr uint32_t kZen5Leaf1Eax = 0x00b40f40u;    // family 1Ah
constexpr uint32_t kBenchSvmEdx = 0x1ebfbcffu;
constexpr uint32_t kRequiredSvmEdx = kHvSvmNp | kHvSvmLbrVirt | kHvSvmNrips | kHvSvmVmcbClean | kHvSvmFlushByAsid |
                                     kHvSvmDecodeAssists | kHvSvmVSpecCtrl | kHvSvmVnmi;

HvCpuInfo bench() {
	HvCpuInfo c = {};
	c.leaf0Ebx = kAmdEbx;
	c.leaf0Ecx = kAmdEcx;
	c.leaf0Edx = kAmdEdx;
	c.leaf1Eax = kBenchLeaf1Eax;
	c.extMaxLeaf = 0x80000028u;
	c.ext1Ecx = 0x75c237ffu;   // bit 2 (SVM) set
	c.svmEbx = 32768;
	c.svmEdx = kBenchSvmEdx;
	c.vmCrRead = true;
	c.vmCr = kHvVmCrLock;      // SVM enabled by the BIOS and VM_CR locked
	return c;
}

} // namespace

TEST(hvprobe_bench_goes) {
	CHECK(hvProbe(bench()) == HvProbeReason::None);
}

TEST(hvprobe_vm_cr_unlocked_enabled_goes) {
	HvCpuInfo c = bench();
	c.vmCr = 0;
	CHECK(hvProbe(c) == HvProbeReason::None);
	// Other VM_CR bits (DPD, R_INIT, DIS_A20M) don't matter while SVMDIS is 0.
	c.vmCr = kHvVmCrLock | 0x7u;
	CHECK(hvProbe(c) == HvProbeReason::None);
}

TEST(hvprobe_only_the_required_svm_bits_go) {
	HvCpuInfo c = bench();
	c.svmEdx = kRequiredSvmEdx;
	CHECK(hvProbe(c) == HvProbeReason::None);
}

TEST(hvprobe_intel_declines) {
	HvCpuInfo c = bench();
	c.leaf0Ebx = kIntelEbx;
	c.leaf0Ecx = kIntelEcx;
	c.leaf0Edx = kIntelEdx;
	CHECK(hvProbe(c) == HvProbeReason::NotAmd);
}

TEST(hvprobe_other_families_decline) {
	HvCpuInfo c = bench();
	c.leaf1Eax = kZen2Leaf1Eax;
	CHECK(hvProbe(c) == HvProbeReason::Family);
	c.leaf1Eax = kZen5Leaf1Eax;
	CHECK(hvProbe(c) == HvProbeReason::Family);
}

TEST(hvprobe_ext_leaves_boundary) {
	HvCpuInfo c = bench();
	c.extMaxLeaf = 0x80000008u;
	CHECK(hvProbe(c) == HvProbeReason::ExtLeaves);
	c.extMaxLeaf = 0x80000009u;
	CHECK(hvProbe(c) == HvProbeReason::ExtLeaves);
	c.extMaxLeaf = kHvExtLeafSvm;
	CHECK(hvProbe(c) == HvProbeReason::None);
}

TEST(hvprobe_no_svm_declines) {
	HvCpuInfo c = bench();
	c.ext1Ecx &= ~kHvExt1EcxSvm;
	CHECK(hvProbe(c) == HvProbeReason::NoSvm);
}

TEST(hvprobe_vm_cr_unreadable_declines) {
	HvCpuInfo c = bench();
	c.vmCrRead = false;
	CHECK(hvProbe(c) == HvProbeReason::VmCrUnreadable);
}

TEST(hvprobe_svmdis_declines_and_lock_names_it) {
	HvCpuInfo c = bench();
	c.vmCr = kHvVmCrSvmdis | kHvVmCrLock;
	CHECK(hvProbe(c) == HvProbeReason::SvmDisabledLocked);
	c.vmCr = kHvVmCrSvmdis;
	CHECK(hvProbe(c) == HvProbeReason::SvmDisabled);
}

TEST(hvprobe_each_svm_feature_is_a_gate) {
	struct Case { uint32_t bit; HvProbeReason reason; };
	static const Case kCases[] = {
		{kHvSvmNp, HvProbeReason::NoNp},
		{kHvSvmLbrVirt, HvProbeReason::NoLbrVirt},
		{kHvSvmNrips, HvProbeReason::NoNrips},
		{kHvSvmVmcbClean, HvProbeReason::NoVmcbClean},
		{kHvSvmFlushByAsid, HvProbeReason::NoFlushByAsid},
		{kHvSvmDecodeAssists, HvProbeReason::NoDecodeAssists},
		{kHvSvmVSpecCtrl, HvProbeReason::NoVSpecCtrl},
		{kHvSvmVnmi, HvProbeReason::NoVnmi},
	};
	for (const Case &k : kCases) {
		HvCpuInfo c = bench();
		c.svmEdx &= ~k.bit;
		CHECK(hvProbe(c) == k.reason);
	}
}

TEST(hvprobe_asid_boundary) {
	HvCpuInfo c = bench();
	c.svmEbx = kHvMinAsids - 1;
	CHECK(hvProbe(c) == HvProbeReason::FewAsids);
	c.svmEbx = 0;
	CHECK(hvProbe(c) == HvProbeReason::FewAsids);
	c.svmEbx = kHvMinAsids;
	CHECK(hvProbe(c) == HvProbeReason::None);
}

TEST(hvprobe_zen3_without_vnmi_declines) {
	HvCpuInfo c = bench();
	c.leaf1Eax = kZen3Leaf1Eax;
	c.svmEdx = kBenchSvmEdx & ~kHvSvmVnmi;
	CHECK(hvProbe(c) == HvProbeReason::NoVnmi);
}

TEST(hvprobe_first_failure_in_order_wins) {
	HvCpuInfo c = bench();
	c.leaf0Ebx = kIntelEbx;
	c.leaf1Eax = kZen2Leaf1Eax;
	c.ext1Ecx = 0;
	CHECK(hvProbe(c) == HvProbeReason::NotAmd);

	c = bench();
	c.leaf1Eax = kZen2Leaf1Eax;
	c.extMaxLeaf = 0x80000008u;
	CHECK(hvProbe(c) == HvProbeReason::Family);

	c = bench();
	c.ext1Ecx = 0;
	c.vmCrRead = false;
	c.svmEdx = 0;
	CHECK(hvProbe(c) == HvProbeReason::NoSvm);

	c = bench();
	c.vmCr = kHvVmCrSvmdis | kHvVmCrLock;
	c.svmEdx = 0;
	c.svmEbx = 0;
	CHECK(hvProbe(c) == HvProbeReason::SvmDisabledLocked);

	c = bench();
	c.svmEdx &= ~(kHvSvmNp | kHvSvmVnmi);
	c.svmEbx = 1;
	CHECK(hvProbe(c) == HvProbeReason::NoNp);

	c = bench();
	c.svmEdx &= ~kHvSvmVnmi;
	c.svmEbx = 1;
	CHECK(hvProbe(c) == HvProbeReason::NoVnmi);
}

TEST(hvprobe_reason_strings) {
	static const char *const kNames[kHvProbeReasonCount] = {
		"none", "not-amd", "family", "ext-leaves", "no-svm", "vm-cr-unreadable", "svm-disabled-locked",
		"svm-disabled", "no-np", "no-lbrvirt", "no-nrips", "no-vmcbclean", "no-flushbyasid", "no-decodeassists",
		"no-v-spec-ctrl", "no-vnmi", "few-asids",
	};
	for (uint32_t i = 0; i < kHvProbeReasonCount; i++) {
		const char *s = hvProbeReasonString(static_cast<HvProbeReason>(i));
		CHECK(s != nullptr && std::strcmp(s, kNames[i]) == 0);
	}
}
