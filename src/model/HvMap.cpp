// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// hv_vm_map / protect / unmap argument checks (HvMap.h).

#include "HvMap.h"
#include "HvLimits.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

HvMapPlan fail(uint32_t result) { return {result, 0, 0, 0, 0, 0}; }

// Steps a-c, shared by map, protect and unmap.
uint32_t commonChecks(const HvMapItem &item, const HvMapFacts &facts) {
	if (!facts.vmActive)
		return kHvNoDevice;
	if (!facts.copyinOk)
		return kHvError;
	if (!hvSpaceValid(facts.spaceFreeMask, item.space))
		return kHvBadArgument;
	return kHvSuccess;
}

void setProt(HvMapPlan &p, uint64_t flags) { p.prot = flags & kHvMemProtMask; }

// gpa rounded down to its page, the size rounded up to cover [gpa, gpa + size). The caller checked no wrap.
void roundGpa(HvMapPlan &p, uint64_t gpa, uint64_t size) {
	const uint64_t start = gpa & ~(kHvPageBytes - 1);
	const uint64_t end = (gpa + size + kHvPageBytes - 1) & ~(kHvPageBytes - 1);
	p.gpa = start;
	p.size = end - start;
}

} // namespace

HvMaxProt hvMaxProtOf(uint64_t flags) {
	if ((flags & kHvMemMaxprot) == 0)
		return {false, 0};
	return {true, (flags >> 5) & kHvMemProtMask};
}

HvMapPlan hvPlanMap(const HvMapItem &item, const HvMapFacts &facts) {
	const uint32_t c = commonChecks(item, facts);
	if (c != kHvSuccess)
		return fail(c);
	// d. On the raw values; a sum equal to the limit is allowed.
	if (item.uva + item.size < item.uva)
		return fail(kHvBadArgument);
	if (item.gpa + item.size < item.gpa || item.gpa + item.size > kHvGpaLimit)
		return fail(kHvBadArgument);
	if (item.uva + item.size > kHvUvaLimit)
		return fail(kHvBadArgument);
	// e.
	if ((item.flags & kHvMemUexec) != 0 && !facts.mbe)
		return fail(kHvBadArgument);
	// f.
	if (item.size == 0)
		return fail(kHvError);
	HvMapPlan p = fail(kHvSuccess);
	p.space = item.space;
	const uint64_t uvaStart = item.uva & ~(kHvPageBytes - 1);
	const uint64_t uvaEnd = (item.uva + item.size + kHvPageBytes - 1) & ~(kHvPageBytes - 1);
	p.uva = uvaStart;
	p.size = uvaEnd - uvaStart;
	p.gpa = item.gpa & ~(kHvPageBytes - 1);
	setProt(p, item.flags);
	return p;
}

HvMapPlan hvPlanProtect(const HvMapItem &item, const HvMapFacts &facts) {
	const uint32_t c = commonChecks(item, facts);
	if (c != kHvSuccess)
		return fail(c);
	if ((item.flags & kHvMemUexec) != 0 && !facts.mbe)
		return fail(kHvBadArgument);
	if (item.gpa + item.size > kHvGpaLimit)   // on the raw (wrapping) sum, as step 2 reads
		return fail(kHvBadArgument);
	if (item.size > kHvUvaLimit)
		return fail(kHvBadArgument);
	if (item.gpa + item.size < item.gpa)
		return fail(kHvBadArgument);
	HvMapPlan p = fail(kHvSuccess);
	p.space = item.space;
	roundGpa(p, item.gpa, item.size);
	setProt(p, item.flags);
	return p;
}

HvMapPlan hvPlanUnmap(const HvMapItem &item, const HvMapFacts &facts) {
	const uint32_t c = commonChecks(item, facts);
	if (c != kHvSuccess)
		return fail(c);
	HvMapPlan p = fail(kHvSuccess);
	p.space = item.space;
	// An unrecorded corner (design): a range that wraps or passes 2^48 is clamped to 2^48; nothing lies above it.
	const uint64_t size = (item.gpa >= kHvGpaLimit) ? 0
	                      : (item.size > kHvGpaLimit - item.gpa ? kHvGpaLimit - item.gpa : item.size);
	roundGpa(p, item.gpa >= kHvGpaLimit ? kHvGpaLimit : item.gpa, size);
	return p;
}

} // namespace RyzentoshCPUModel
