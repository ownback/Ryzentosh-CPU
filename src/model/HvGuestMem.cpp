// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Guest memory: bind, pin on the first NPT fault, unpin (HvGuestMem.h). The binding table is a sorted array of
// disjoint intervals that grows by doubling (ruling 4 on the M2b checkpoint).

#include "HvGuestMem.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint32_t kMinCapacity = 16;

uint64_t endOf(const HvBinding &b) { return b.gpa + b.size; }
uint64_t maxU(uint64_t a, uint64_t b) { return a > b ? a : b; }
uint64_t minU(uint64_t a, uint64_t b) { return a < b ? a : b; }

// The first binding that ends after gpa (count if none): the one holding gpa, or the next one.
uint32_t firstEndingAfter(const HvGuestMem &mem, uint64_t gpa) {
	uint32_t lo = 0, hi = mem.count;
	while (lo < hi) {
		const uint32_t mid = lo + (hi - lo) / 2;
		if (endOf(mem.bindings[mid]) <= gpa)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

// Room for `extra` more bindings: kHvSuccess, or HV_NO_RESOURCES (the bound, or the allocation failed).
uint32_t reserve(HvGuestMem &mem, const HvMemPlatform &platform, uint32_t extra) {
	if (extra > mem.maxBindings || mem.count > mem.maxBindings - extra)
		return kHvNoResources;
	const uint32_t need = mem.count + extra;
	if (need <= mem.capacity)
		return kHvSuccess;
	uint64_t want = mem.capacity < kMinCapacity ? kMinCapacity : static_cast<uint64_t>(mem.capacity) * 2;
	if (want < need)
		want = need;
	if (want > mem.maxBindings)
		want = mem.maxBindings;
	HvBinding *fresh = platform.allocBindings(platform.ctx, static_cast<uint32_t>(want));
	if (fresh == nullptr)
		return kHvNoResources;
	if (mem.count != 0)
		__builtin_memcpy(fresh, mem.bindings, mem.count * sizeof(HvBinding));
	if (mem.bindings != nullptr)
		platform.freeBindings(platform.ctx, mem.bindings, mem.capacity);
	mem.bindings = fresh;
	mem.capacity = static_cast<uint32_t>(want);
	return kHvSuccess;
}

// Room was reserved.
void insertAt(HvGuestMem &mem, uint32_t at, const HvBinding &b) {
	if (at < mem.count)
		__builtin_memmove(&mem.bindings[at + 1], &mem.bindings[at], (mem.count - at) * sizeof(HvBinding));
	mem.bindings[at] = b;
	mem.count++;
}

void eraseRange(HvGuestMem &mem, uint32_t from, uint32_t to) {
	if (to < mem.count)
		__builtin_memmove(&mem.bindings[from], &mem.bindings[to], (mem.count - to) * sizeof(HvBinding));
	mem.count -= to - from;
}

// How many cuts [gpa, gpa + size)'s edges need: one per edge that lies strictly inside a binding.
uint32_t cutsNeeded(const HvGuestMem &mem, uint64_t gpa, uint64_t size) {
	uint32_t n = 0;
	const uint64_t edges[2] = {gpa, gpa + size};
	for (uint64_t edge : edges) {
		const uint32_t i = firstEndingAfter(mem, edge);
		if (i < mem.count && mem.bindings[i].gpa < edge)
			n++;
	}
	return n;
}

// Splits the binding that straddles `edge`, if any (room was reserved).
void cutAt(HvGuestMem &mem, uint64_t edge) {
	const uint32_t i = firstEndingAfter(mem, edge);
	if (i >= mem.count || mem.bindings[i].gpa >= edge)
		return;
	HvBinding tail = mem.bindings[i];
	const uint64_t headSize = edge - tail.gpa;
	mem.bindings[i].size = headSize;
	tail.gpa = edge;
	tail.uva += headSize;
	tail.size -= headSize;
	insertAt(mem, i + 1, tail);
}

bool mergeable(const HvBinding &a, const HvBinding &b) {
	return endOf(a) == b.gpa && a.uva + a.size == b.uva && a.prot == b.prot && a.maxProt == b.maxProt &&
	       a.backing == b.backing;
}

// Merges neighbours in [from, to] (indices, clamped) into their left neighbour where they may.
void mergeAround(HvGuestMem &mem, uint32_t from, uint32_t to) {
	uint32_t i = from == 0 ? 1 : from;
	uint32_t last = to + 1 < mem.count ? to + 1 : (mem.count == 0 ? 0 : mem.count - 1);
	while (i <= last && i < mem.count) {
		if (mergeable(mem.bindings[i - 1], mem.bindings[i])) {
			mem.bindings[i - 1].size += mem.bindings[i].size;
			eraseRange(mem, i, i + 1);
			if (last > 0)
				last--;
		} else {
			i++;
		}
	}
}

// Every byte of [gpa, gpa + size) lies in some binding.
bool covered(const HvGuestMem &mem, uint64_t gpa, uint64_t size) {
	uint64_t at = gpa;
	const uint64_t end = gpa + size;
	uint32_t i = firstEndingAfter(mem, gpa);
	while (at < end) {
		if (i >= mem.count || mem.bindings[i].gpa > at)
			return false;
		at = endOf(mem.bindings[i]);
		i++;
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
	const uint32_t at = firstEndingAfter(mem, plan.gpa);
	if (at < mem.count && mem.bindings[at].gpa < plan.gpa + plan.size)
		return kHvError;   // a gpa already mapped (M)
	const uint32_t room = reserve(mem, platform, 1);
	if (room != kHvSuccess)
		return room;
	HvBinding b = {};
	b.gpa = plan.gpa;
	b.uva = plan.uva;
	b.size = plan.size;
	b.maxProt = max.set ? (max.prot & kHvMemProtMask) : kHvMemProtMask;
	b.prot = plan.prot & b.maxProt;   // the current protection can't exceed the max (vm_protect's rule)
	const bool protOk = (plan.prot & ~b.maxProt) == 0;
	const HvBindResult r = platform.bind(platform.ctx, b);
	if (r == HvBindResult::RemapFailed)
		return kHvError;
	insertAt(mem, at, b);
	mergeAround(mem, at, at);
	return r == HvBindResult::Ok && protOk ? kHvSuccess : kHvError;
}

uint32_t hvMemMap(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan) {
	return hvMemMapMax(mem, platform, plan, {false, 0});
}

uint32_t hvMemUnmap(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size) {
	if (size == 0)
		return kHvSuccess;
	const uint64_t end = gpa + size;
	uint32_t i = firstEndingAfter(mem, gpa);
	if (i < mem.count && mem.bindings[i].gpa < gpa && endOf(mem.bindings[i]) > end) {
		// A hole inside one binding: its tail becomes a new entry.
		const uint32_t room = reserve(mem, platform, 1);
		if (room != kHvSuccess)
			return room;   // nothing changed
		unpinRange(mem, platform, gpa, size);
		platform.unbind(platform.ctx, gpa, size);
		HvBinding tail = mem.bindings[i];
		const uint64_t skip = end - tail.gpa;
		tail.gpa = end;
		tail.uva += skip;
		tail.size -= skip;
		mem.bindings[i].size = gpa - mem.bindings[i].gpa;
		insertAt(mem, i + 1, tail);
		return kHvSuccess;
	}
	uint32_t keepFrom = i;   // entries [keepFrom, removeTo) are removed whole
	uint32_t removeTo = i;
	for (; i < mem.count && mem.bindings[i].gpa < end; i++) {
		HvBinding &b = mem.bindings[i];
		const uint64_t lo = maxU(b.gpa, gpa), hi = minU(endOf(b), end);
		unpinRange(mem, platform, lo, hi - lo);
		platform.unbind(platform.ctx, lo, hi - lo);
		if (b.gpa < gpa) {
			b.size = gpa - b.gpa;   // the head stays
			keepFrom = i + 1;
		} else if (endOf(b) > end) {
			const uint64_t skip = end - b.gpa;   // the tail stays
			b.gpa = end;
			b.uva += skip;
			b.size -= skip;
			break;
		}
		removeTo = i + 1;
	}
	if (removeTo > keepFrom)
		eraseRange(mem, keepFrom, removeTo);
	return kHvSuccess;
}

uint32_t hvMemProtectMax(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot,
                         const HvMaxProt &max) {
	if (size == 0)
		return kHvSuccess;
	if (!covered(mem, gpa, size))
		return kHvError;   // vm_protect over a hole fails (M)
	const uint64_t newProt = prot & kHvMemProtMask;
	for (uint32_t i = firstEndingAfter(mem, gpa); i < mem.count && mem.bindings[i].gpa < gpa + size; i++) {
		const HvBinding &b = mem.bindings[i];
		const uint64_t maxNow = max.set ? (max.prot & kHvMemProtMask) : b.maxProt;
		if ((maxNow & ~b.maxProt) != 0 || (newProt & ~maxNow) != 0)
			return kHvError;   // the max can only be lowered, and the current protection can't exceed it
	}
	const uint32_t room = reserve(mem, platform, cutsNeeded(mem, gpa, size));
	if (room != kHvSuccess)
		return room;   // nothing changed
	cutAt(mem, gpa);
	cutAt(mem, gpa + size);
	const uint32_t from = firstEndingAfter(mem, gpa);
	uint32_t to = from;
	for (; to < mem.count && mem.bindings[to].gpa < gpa + size; to++) {
		HvBinding &b = mem.bindings[to];
		unpinRange(mem, platform, b.gpa, b.size);
		if (max.set)
			b.maxProt = max.prot & kHvMemProtMask;
		b.prot = newProt;
	}
	if (to > from)
		mergeAround(mem, from, to - 1);
	return kHvSuccess;
}

uint32_t hvMemProtect(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot) {
	return hvMemProtectMax(mem, platform, gpa, size, prot, {false, 0});
}

void hvMemDestroy(HvGuestMem &mem, const HvMemPlatform &platform) {
	for (uint32_t i = 0; i < mem.count; i++) {
		const HvBinding &b = mem.bindings[i];
		unpinRange(mem, platform, b.gpa, b.size);
		platform.unbind(platform.ctx, b.gpa, b.size);
	}
	if (mem.bindings != nullptr)
		platform.freeBindings(platform.ctx, mem.bindings, mem.capacity);
	mem.bindings = nullptr;
	mem.count = 0;
	mem.capacity = 0;
	mem.pinnedBytes = 0;
}

const HvBinding *hvMemFind(const HvGuestMem &mem, uint64_t gpa) {
	const uint32_t i = firstEndingAfter(mem, gpa);
	if (i < mem.count && mem.bindings[i].gpa <= gpa)
		return &mem.bindings[i];
	return nullptr;
}

HvGpaRange hvPinWindow(const HvBinding &binding, uint64_t gpa, uint64_t chunkBytes) {
	const uint64_t chunk = chunkBytes >= kHvPageBytes ? chunkBytes : kHvPageBytes;
	const uint64_t lo = gpa & ~(chunk - 1);
	return {maxU(lo, binding.gpa), minU(lo + chunk, endOf(binding))};
}

HvNpfResult hvMemFault(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint8_t access) {
	const HvBinding *found = hvMemFind(mem, gpa);
	if (found == nullptr)
		return HvNpfResult::NotMapped;
	const HvBinding b = *found;
	if (!accessAllowed(b.prot, access))
		return HvNpfResult::Protection;
	const uint64_t page = gpa & ~(kHvPageBytes - 1);
	const HvPageState st = platform.state(platform.ctx, page);
	if (st == HvPageState::Entered)
		return HvNpfResult::Resolved;   // another vCPU entered it meanwhile
	if (st == HvPageState::Free) {
		// The window, then the run of unowned pages around the faulting one.
		const HvGpaRange w = hvPinWindow(b, page, mem.chunkBytes);
		uint64_t lo = page, hi = page + kHvPageBytes;
		while (lo > w.lo && platform.state(platform.ctx, lo - kHvPageBytes) == HvPageState::Free)
			lo -= kHvPageBytes;
		while (hi < w.hi && platform.state(platform.ctx, hi) == HvPageState::Free)
			hi += kHvPageBytes;
		uint64_t bytes = hi - lo;
		if (bytes > mem.capBytes || mem.pinnedBytes > mem.capBytes - bytes)
			return HvNpfResult::OverCap;
		if (!platform.pin(platform.ctx, b, lo, bytes)) {
			if (bytes == kHvPageBytes || !platform.pin(platform.ctx, b, page, kHvPageBytes))
				return HvNpfResult::Failed;
			bytes = kHvPageBytes;
		}
		mem.pinnedBytes += bytes;
	}
	return platform.enter(platform.ctx, b, page) ? HvNpfResult::Resolved : HvNpfResult::Failed;
}

} // namespace RyzentoshCPUModel
