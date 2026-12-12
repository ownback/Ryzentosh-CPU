// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Written from ADR-0002 §3.5, §5.2 and §5.3; the facts are listed in CpuJoin.h.

#include "CpuJoin.h"

namespace RyzentoshCPUModel {

CpuSetCheck checkCpuSet(const CpuNub *nubs, uint32_t nubCount, uint32_t realNcpus, const uint32_t *apicIdOf,
                        uint32_t (&nubOfCpu)[kMaxCpus]) {
	for (uint32_t n = 0; n < kMaxCpus; n++)
		nubOfCpu[n] = kNoIndex;
	if (nubs == nullptr || apicIdOf == nullptr || realNcpus == 0 || realNcpus > kMaxCpus || nubCount != realNcpus)
		return {CpuSetFailure::Count, kNoIndex};
	// nubCount == realNcpus, all in range and none twice: exactly 0 .. realNcpus - 1, no gap.
	for (uint32_t i = 0; i < nubCount; i++) {
		const CpuNub &nub = nubs[i];
		if (!nub.propsOk)
			return {CpuSetFailure::MissingProperties, i};
		if (nub.number >= realNcpus)
			return {CpuSetFailure::OutOfRange, i};
		if (nubOfCpu[nub.number] != kNoIndex)
			return {CpuSetFailure::Duplicate, i};
		if (nub.lapic != apicIdOf[nub.number])
			return {CpuSetFailure::ApicMismatch, i};
		nubOfCpu[nub.number] = i;
	}
	return {CpuSetFailure::None, kNoIndex};
}

CstChoice chooseCstSource(const CpuNub &nub, const AcpiProcDevice *devices, uint32_t deviceCount) {
	if (nub.hasOwnCst)
		return {CstSource::Provider, CstHaltReason::None, kNoIndex, 0};
	if ((devices == nullptr && deviceCount != 0) || deviceCount > kMaxAcpiProcDevices)
		return {CstSource::Halt, CstHaltReason::DeviceListInvalid, kNoIndex, 0};
	uint32_t matches = 0, match = kNoIndex;
	for (uint32_t d = 0; d < deviceCount; d++) {
		if (devices[d].uidIsInteger && devices[d].uid == nub.processorId) {
			if (matches == 0)
				match = d;
			matches++;
		}
	}
	if (matches == 0)
		return {CstSource::Halt, CstHaltReason::NoDevice, kNoIndex, 0};
	if (matches > 1)
		return {CstSource::Halt, CstHaltReason::Ambiguous, kNoIndex, matches};
	if (!devices[match].hasCst)
		return {CstSource::Halt, CstHaltReason::DeviceHasNoCst, match, 1};
	return {CstSource::Device, CstHaltReason::None, match, 1};
}

} // namespace RyzentoshCPUModel
