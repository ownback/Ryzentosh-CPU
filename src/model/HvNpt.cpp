// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "HvNpt.h"

#include "HvMap.h"
#include "HvVmcb.h"

namespace RyzentoshCPUModel {

uint32_t hvNptIndex(uint64_t gpa, uint32_t level) {
	return static_cast<uint32_t>((gpa >> (12 + 9 * (level - 1))) & (kNptEntries - 1));
}

uint64_t hvNptTableEntry(uint64_t tablePa) { return (tablePa & kNptAddrMask) | kNptPresent | kNptWrite | kNptUser; }

uint64_t hvNptLeaf(uint64_t pa, uint64_t prot) {
	uint64_t e = (pa & kNptAddrMask) | kNptPresent | kNptUser;
	if ((prot & kHvMemWrite) != 0)
		e |= kNptWrite;
	if ((prot & kHvMemExec) == 0)
		e |= kNptNx;
	return e;
}

bool hvNptNeedsFlush(uint64_t before, uint64_t after) {
	if ((before & kNptPresent) == 0)
		return false;
	if ((after & kNptPresent) == 0 || (after & kNptAddrMask) != (before & kNptAddrMask))
		return true;
	return ((before & kNptWrite) != 0 && (after & kNptWrite) == 0) || ((before & kNptNx) == 0 && (after & kNptNx) != 0);
}

HvAsidEntry hvAsidOnEntry(HvAsidCpu &cpuState, int32_t cpu, uint32_t asidCount, bool flushByAsid, HvAsidVcpu &vcpu,
                          uint64_t nptGeneration, bool flushRequested) {
	const uint8_t flushOne = flushByAsid ? vmcb::kTlbFlushAsid : vmcb::kTlbFlushAll;
	if (vcpu.cpu == cpu && vcpu.generation == cpuState.generation && cpuState.generation != 0) {
		const bool stale = vcpu.nptSeen != nptGeneration || flushRequested;
		vcpu.nptSeen = nptGeneration;
		return {vcpu.asid, stale ? flushOne : vmcb::kTlbDoNothing};
	}
	uint8_t tlb = vmcb::kTlbDoNothing;
	if (cpuState.generation == 0 || cpuState.next == 0 || cpuState.next >= asidCount) {
		cpuState.generation++;
		cpuState.next = 1;
		tlb = vmcb::kTlbFlushAll;
	}
	vcpu.cpu = cpu;
	vcpu.asid = cpuState.next++;
	vcpu.generation = cpuState.generation;
	vcpu.nptSeen = nptGeneration;
	return {vcpu.asid, tlb};
}

} // namespace RyzentoshCPUModel
