// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// AppleHV's limits and the APIC answer before A2 (HvLimits.h).

#include "HvLimits.h"

namespace RyzentoshCPUModel {

namespace {

// The lowest set bit's index; v != 0.
uint32_t lowestSet(uint64_t v) {
	uint32_t i = 0;
	while (((v >> i) & 1) == 0)
		i++;
	return i;
}

} // namespace

uint32_t hvVmTableAlloc(HvVmTable &table, uint32_t *id) {
	for (uint32_t w = 0; w < kHvMaxVms / 64; w++) {
		if (table.used[w] != ~0ull) {
			const uint32_t b = lowestSet(~table.used[w]);
			table.used[w] |= 1ull << b;
			*id = w * 64 + b;
			return kHvSuccess;
		}
	}
	return kHvError;
}

void hvVmTableFree(HvVmTable &table, uint32_t id) {
	if (id < kHvMaxVms)
		table.used[id / 64] &= ~(1ull << (id % 64));
}

uint32_t hvVmTableCount(const HvVmTable &table) {
	uint32_t n = 0;
	for (uint32_t w = 0; w < kHvMaxVms / 64; w++)
		for (uint64_t v = table.used[w]; v != 0; v &= v - 1)
			n++;
	return n;
}

uint32_t hvVcpuSlotAlloc(uint64_t *usedMask, const HvVcpuCreateFacts &facts, uint32_t *id) {
	if (!facts.copyinOk)
		return kHvError;
	if (facts.options > kHvVcpuOptionsMax)
		return kHvBadArgument;
	if (facts.threadHasVcpu)
		return kHvError;
	if (*usedMask == ~0ull)
		return kHvNoDevice;
	const uint32_t b = lowestSet(~*usedMask);
	*usedMask |= 1ull << b;
	*id = b;
	return kHvSuccess;
}

void hvVcpuSlotFree(uint64_t *usedMask, uint32_t id) {
	if (id < kHvMaxVcpus)
		*usedMask &= ~(1ull << id);
}

uint32_t hvSpaceCreate(uint64_t *freeMask, uint32_t *id) {
	if (*freeMask == 0)
		return kHvNoResources;
	const uint32_t b = lowestSet(*freeMask);
	*freeMask &= ~(1ull << b);
	*id = b;
	return kHvSuccess;
}

uint32_t hvSpaceDestroy(uint64_t *freeMask, uint64_t id, bool referenced) {
	if (id == 0 || id >= kHvMaxSpaces)
		return kHvBadArgument;
	if (((*freeMask >> id) & 1) != 0)
		return kHvError;
	if (referenced)
		return kHvBusy;
	*freeMask |= 1ull << id;
	return kHvSuccess;
}

bool hvSpaceValid(uint64_t freeMask, uint64_t id) { return id < kHvMaxSpaces && ((freeMask >> id) & 1) == 0; }

uint32_t hvSpaceReserve(uint64_t freeMask, uint64_t *reserved, uint32_t *id) {
	const uint64_t avail = freeMask & ~*reserved;
	if (avail == 0)
		return kHvNoResources;
	const uint32_t b = lowestSet(avail);
	*reserved |= 1ull << b;
	*id = b;
	return kHvSuccess;
}

void hvSpaceCommit(uint64_t *freeMask, uint64_t *reserved, uint32_t id) {
	if (id < kHvMaxSpaces && ((*reserved >> id) & 1) != 0) {
		*reserved &= ~(1ull << id);
		*freeMask &= ~(1ull << id);
	}
}

void hvSpaceAbort(uint64_t *reserved, uint32_t id) {
	if (id < kHvMaxSpaces)
		*reserved &= ~(1ull << id);
}

uint32_t hvVmDestroyCheck(uint32_t liveVcpus) { return liveVcpus != 0 ? kHvError : kHvSuccess; }

HvTrapVerdict hvCheckApicTrap(HvTrapKind kind, uint32_t index, bool apicVm) {
	const bool apicTrap = (kind == HvTrapKind::Task && (index == 10 || index == 11)) ||
	                      (kind == HvTrapKind::Thread && index == 13);
	if (apicTrap && !apicVm)
		return {false, kHvNoDevice};
	return {true, kHvSuccess};
}

} // namespace RyzentoshCPUModel
