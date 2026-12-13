// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Guest memory: bind, pin on the first NPT fault, unpin (HvGuestMem.h).

#include "HvGuestMem.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

uint64_t endOf(const HvBinding &b) { return b.gpa + b.size; }
uint64_t maxU(uint64_t a, uint64_t b) { return a > b ? a : b; }
uint64_t minU(uint64_t a, uint64_t b) { return a < b ? a : b; }

bool overlaps(const HvBinding &b, uint64_t gpa, uint64_t size) {
	return b.used && b.gpa < gpa + size && gpa < endOf(b);
}

uint32_t freeSlots(const HvGuestMem &mem) {
	uint32_t n = 0;
	for (uint32_t i = 0; i < mem.capacity; i++)
		if (!mem.bindings[i].used)
			n++;
	return n;
}

HvBinding *freeSlot(HvGuestMem &mem) {
	for (uint32_t i = 0; i < mem.capacity; i++)
		if (!mem.bindings[i].used)
			return &mem.bindings[i];
	return nullptr;
}

// The slots a sub-range change needs: one per binding cut at both ends by [gpa, gpa + size) (it becomes two pieces
// outside the range, plus the piece inside for protect).
uint32_t slotsNeeded(const HvGuestMem &mem, uint64_t gpa, uint64_t size, bool keepMiddle) {
	uint32_t n = 0;
	for (uint32_t i = 0; i < mem.capacity; i++) {
		const HvBinding &b = mem.bindings[i];
		if (!overlaps(b, gpa, size))
			continue;
		const bool head = b.gpa < gpa, tail = endOf(b) > gpa + size;
		uint32_t pieces = (head ? 1u : 0u) + (tail ? 1u : 0u) + (keepMiddle ? 1u : 0u);
		if (pieces > 1)
			n += pieces - 1;
	}
	return n;
}

// Cuts every binding overlapping [gpa, gpa + size) so that none straddles the range's edges. The caller made sure
// slotsNeeded(…, true) slots are free.
void cutAt(HvGuestMem &mem, uint64_t gpa, uint64_t size) {
	const uint64_t edges[2] = {gpa, gpa + size};
	for (uint64_t edge : edges) {
		for (uint32_t i = 0; i < mem.capacity; i++) {
			HvBinding &b = mem.bindings[i];
			if (!b.used || !(b.gpa < edge && edge < endOf(b)))
				continue;
			HvBinding *t = freeSlot(mem);
			if (t == nullptr)
				return;
			const uint64_t headSize = edge - b.gpa;
			*t = b;
			t->gpa = edge;
			t->uva = b.uva + headSize;
			t->size = b.size - headSize;
			b.size = headSize;
			break;
		}
	}
}

// Merges neighbours that name contiguous task memory with the same protection, so protect's cuts don't use up slots.
void mergeAll(HvGuestMem &mem) {
	bool merged = true;
	while (merged) {
		merged = false;
		for (uint32_t i = 0; i < mem.capacity && !merged; i++) {
			HvBinding &a = mem.bindings[i];
			if (!a.used)
				continue;
			for (uint32_t j = 0; j < mem.capacity; j++) {
				HvBinding &b = mem.bindings[j];
				if (i == j || !b.used || endOf(a) != b.gpa || a.uva + a.size != b.uva || a.prot != b.prot ||
				    a.maxProt != b.maxProt)
					continue;
				a.size += b.size;
				b.used = false;
				merged = true;
				break;
			}
		}
	}
}

// Every byte of [gpa, gpa + size) lies in some binding.
bool covered(const HvGuestMem &mem, uint64_t gpa, uint64_t size) {
	uint64_t at = gpa;
	const uint64_t end = gpa + size;
	while (at < end) {
		bool found = false;
		for (uint32_t i = 0; i < mem.capacity; i++) {
			const HvBinding &b = mem.bindings[i];
			if (b.used && b.gpa <= at && at < endOf(b)) {
				at = endOf(b);
				found = true;
				break;
			}
		}
		if (!found)
			return false;
	}
	return true;
}

void unpinRange(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size) {
	const uint64_t n = platform.unpin(platform.ctx, gpa, size);
	mem.pinnedBytes = n > mem.pinnedBytes ? 0 : mem.pinnedBytes - n;
}

bool accessAllowed(uint64_t prot, uint8_t access) {
	if ((access & kHvAccessRead) != 0 && (prot & kHvMemRead) == 0)
		return false;
	if ((access & kHvAccessWrite) != 0 && (prot & kHvMemWrite) == 0)
		return false;
	if ((access & kHvAccessExec) != 0 && (prot & (kHvMemExec | kHvMemUexec)) == 0)
		return false;
	return true;
}

} // namespace

uint32_t hvMemMapMax(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan, const HvMaxProt &max) {
	if (plan.size == 0)
		return kHvError;
	for (uint32_t i = 0; i < mem.capacity; i++)
		if (overlaps(mem.bindings[i], plan.gpa, plan.size))
			return kHvError;
	HvBinding *slot = freeSlot(mem);
	if (slot == nullptr)
		return kHvError;
	HvBinding b = {};
	b.used = true;
	b.gpa = plan.gpa;
	b.uva = plan.uva;
	b.size = plan.size;
	b.maxProt = max.set ? (max.prot & kHvMemProtMask) : kHvMemProtMask;
	b.prot = plan.prot & b.maxProt;   // the current protection can't exceed the max (vm_protect's rule)
	const bool protOk = (plan.prot & ~b.maxProt) == 0;
	const HvBindResult r = platform.bind(platform.ctx, b);
	if (r == HvBindResult::RemapFailed)
		return kHvError;
	*slot = b;
	return r == HvBindResult::Ok && protOk ? kHvSuccess : kHvError;
}

uint32_t hvMemMap(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan) {
	return hvMemMapMax(mem, platform, plan, {false, 0});
}

uint32_t hvMemUnmap(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size) {
	if (size == 0)
		return kHvSuccess;
	if (slotsNeeded(mem, gpa, size, false) > freeSlots(mem))
		return kHvError;   // a hole in a binding needs a slot for its tail (design: the table's capacity)
	cutAt(mem, gpa, size);
	for (uint32_t i = 0; i < mem.capacity; i++) {
		HvBinding &b = mem.bindings[i];
		if (!overlaps(b, gpa, size))
			continue;
		unpinRange(mem, platform, b.gpa, b.size);
		platform.unbind(platform.ctx, b.gpa, b.size);
		b.used = false;
	}
	return kHvSuccess;
}

uint32_t hvMemProtectMax(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot,
                         const HvMaxProt &max) {
	if (size == 0)
		return kHvSuccess;
	if (!covered(mem, gpa, size))
		return kHvError;   // vm_protect over a hole fails (M)
	const uint64_t newProt = prot & kHvMemProtMask;
	for (uint32_t i = 0; i < mem.capacity; i++) {
		const HvBinding &b = mem.bindings[i];
		if (!overlaps(b, gpa, size))
			continue;
		const uint64_t maxNow = max.set ? (max.prot & kHvMemProtMask) : b.maxProt;
		if ((maxNow & ~b.maxProt) != 0 || (newProt & ~maxNow) != 0)
			return kHvError;   // the max can only be lowered, and the current protection can't exceed it
	}
	if (slotsNeeded(mem, gpa, size, true) > freeSlots(mem))
		return kHvError;
	cutAt(mem, gpa, size);
	for (uint32_t i = 0; i < mem.capacity; i++) {
		HvBinding &b = mem.bindings[i];
		if (!overlaps(b, gpa, size))
			continue;
		unpinRange(mem, platform, b.gpa, b.size);
		if (max.set)
			b.maxProt = max.prot & kHvMemProtMask;
		b.prot = newProt;
	}
	mergeAll(mem);
	return kHvSuccess;
}

uint32_t hvMemProtect(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot) {
	return hvMemProtectMax(mem, platform, gpa, size, prot, {false, 0});
}

void hvMemDestroy(HvGuestMem &mem, const HvMemPlatform &platform) {
	for (uint32_t i = 0; i < mem.capacity; i++) {
		HvBinding &b = mem.bindings[i];
		if (!b.used)
			continue;
		unpinRange(mem, platform, b.gpa, b.size);
		platform.unbind(platform.ctx, b.gpa, b.size);
		b.used = false;
	}
	mem.pinnedBytes = 0;
}

const HvBinding *hvMemFind(const HvGuestMem &mem, uint64_t gpa) {
	for (uint32_t i = 0; i < mem.capacity; i++) {
		const HvBinding &b = mem.bindings[i];
		if (b.used && b.gpa <= gpa && gpa < endOf(b))
			return &b;
	}
	return nullptr;
}

HvNpfResult hvMemFault(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint8_t access) {
	const HvBinding *found = hvMemFind(mem, gpa);
	if (found == nullptr)
		return HvNpfResult::NotMapped;
	const HvBinding b = *found;
	if (!accessAllowed(b.prot, access))
		return HvNpfResult::Protection;
	const uint64_t unit = mem.pinUnit >= kHvPageBytes ? mem.pinUnit : kHvPageBytes;
	const uint64_t unitStart = gpa - gpa % unit;
	const uint64_t start = maxU(unitStart, b.gpa);
	const uint64_t end = minU(unitStart + unit, endOf(b));
	// What is already pinned in the unit is released first, so the count stays exact whatever the unit.
	unpinRange(mem, platform, start, end - start);
	const uint64_t bytes = end - start;
	if (bytes > mem.capBytes || mem.pinnedBytes > mem.capBytes - bytes)
		return HvNpfResult::OverCap;
	if (!platform.pin(platform.ctx, b, start, bytes))
		return HvNpfResult::Failed;
	mem.pinnedBytes += bytes;
	return HvNpfResult::Resolved;
}

} // namespace RyzentoshCPUModel
