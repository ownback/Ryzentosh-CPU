// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV's probe() gates (ADR-0004 §4.2; the order and the facts are in HvProbe.h).

#include "HvProbe.h"

#include "CpuIdentity.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint32_t kFamily19h = 0x19;

struct SvmGate {
	uint32_t bit;
	HvProbeReason reason;
};

// CPUID 8000_000A EDX, in the order HvProbe.h gives.
constexpr SvmGate kSvmGates[] = {
	{kHvSvmNp, HvProbeReason::NoNp},
	{kHvSvmLbrVirt, HvProbeReason::NoLbrVirt},
	{kHvSvmNrips, HvProbeReason::NoNrips},
	{kHvSvmVmcbClean, HvProbeReason::NoVmcbClean},
	{kHvSvmFlushByAsid, HvProbeReason::NoFlushByAsid},
	{kHvSvmDecodeAssists, HvProbeReason::NoDecodeAssists},
	{kHvSvmVSpecCtrl, HvProbeReason::NoVSpecCtrl},
	{kHvSvmVnmi, HvProbeReason::NoVnmi},
};

} // namespace

const char *hvProbeReasonString(HvProbeReason reason) {
	switch (reason) {
	case HvProbeReason::None: return "none";
	case HvProbeReason::NotAmd: return "not-amd";
	case HvProbeReason::Family: return "family";
	case HvProbeReason::ExtLeaves: return "ext-leaves";
	case HvProbeReason::NoSvm: return "no-svm";
	case HvProbeReason::VmCrUnreadable: return "vm-cr-unreadable";
	case HvProbeReason::SvmDisabledLocked: return "svm-disabled-locked";
	case HvProbeReason::SvmDisabled: return "svm-disabled";
	case HvProbeReason::NoNp: return "no-np";
	case HvProbeReason::NoLbrVirt: return "no-lbrvirt";
	case HvProbeReason::NoNrips: return "no-nrips";
	case HvProbeReason::NoVmcbClean: return "no-vmcbclean";
	case HvProbeReason::NoFlushByAsid: return "no-flushbyasid";
	case HvProbeReason::NoDecodeAssists: return "no-decodeassists";
	case HvProbeReason::NoVSpecCtrl: return "no-v-spec-ctrl";
	case HvProbeReason::NoVnmi: return "no-vnmi";
	case HvProbeReason::FewAsids: return "few-asids";
	case HvProbeReason::Count: break;
	}
	return "unknown";
}

HvProbeReason hvProbe(const HvCpuInfo &cpu) {
	const CpuIdentity id = decodeCpuIdentity(cpu.leaf0Ebx, cpu.leaf0Ecx, cpu.leaf0Edx, cpu.leaf1Eax);
	if (!id.amd)
		return HvProbeReason::NotAmd;
	if (id.family != kFamily19h)
		return HvProbeReason::Family;
	// A maximum extended leaf below 8000_000A: the SVM leaves don't exist.
	if (cpu.extMaxLeaf < kHvExtLeafSvm)
		return HvProbeReason::ExtLeaves;
	if ((cpu.ext1Ecx & kHvExt1EcxSvm) == 0)
		return HvProbeReason::NoSvm;
	if (!cpu.vmCrRead)
		return HvProbeReason::VmCrUnreadable;
	if ((cpu.vmCr & kHvVmCrSvmdis) != 0)
		return (cpu.vmCr & kHvVmCrLock) != 0 ? HvProbeReason::SvmDisabledLocked : HvProbeReason::SvmDisabled;
	for (const SvmGate &g : kSvmGates)
		if ((cpu.svmEdx & g.bit) == 0)
			return g.reason;
	if (cpu.svmEbx < kHvMinAsids)
		return HvProbeReason::FewAsids;
	return HvProbeReason::None;
}

} // namespace RyzentoshCPUModel
