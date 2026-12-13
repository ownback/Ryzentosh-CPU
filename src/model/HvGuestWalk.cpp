// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The guest's page walk (HvGuestWalk.h).

#include "HvGuestWalk.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint64_t kPg = 1ull << 31, kPae = 1ull << 5, kPse = 1ull << 4, kLa57 = 1ull << 12, kLma = 1ull << 10;
constexpr uint64_t kPresent = 1, kPageSize = 1ull << 7;
constexpr uint64_t kAddr = 0x000FFFFFFFFFF000ull;

bool read32(void *ctx, HvGpaRead64 read64, uint64_t gpa, uint32_t *out) {
	uint64_t v = 0;
	if (!read64(ctx, gpa & ~7ull, &v))
		return false;
	*out = static_cast<uint32_t>(v >> ((gpa & 4) * 8));
	return true;
}

} // namespace

uint64_t hvInstructionLinear(uint64_t csBase, uint64_t rip, bool longMode64) {
	if (longMode64)
		return rip;
	return (csBase + (rip & 0xFFFFFFFFull)) & 0xFFFFFFFFull;
}

bool hvGuestLinearToGpa(const HvWalkRegs &r, uint64_t linear, void *ctx, HvGpaRead64 read64, uint64_t *gpa) {
	if ((r.cr0 & kPg) == 0) {
		*gpa = (r.efer & kLma) != 0 ? linear : linear & 0xFFFFFFFFull;
		return true;
	}
	if ((r.cr4 & kPae) == 0) {
		// 32-bit paging.
		const uint32_t la = static_cast<uint32_t>(linear);
		uint32_t pde = 0, pte = 0;
		if (!read32(ctx, read64, (r.cr3 & 0xFFFFF000ull) + ((la >> 22) & 0x3FF) * 4, &pde) || (pde & kPresent) == 0)
			return false;
		if ((pde & kPageSize) != 0 && (r.cr4 & kPse) != 0) {
			*gpa = (pde & 0xFFC00000u) | (la & 0x3FFFFFu);
			return true;
		}
		if (!read32(ctx, read64, (pde & 0xFFFFF000u) + ((la >> 12) & 0x3FF) * 4, &pte) || (pte & kPresent) == 0)
			return false;
		*gpa = (pte & 0xFFFFF000u) | (la & 0xFFFu);
		return true;
	}
	uint64_t table;
	uint32_t level;
	if ((r.efer & kLma) == 0) {
		// PAE paging: the PDPTE first, then two levels.
		const uint32_t la = static_cast<uint32_t>(linear);
		uint64_t pdpte = 0;
		if (!read64(ctx, (r.cr3 & 0xFFFFFFE0ull) + ((la >> 30) & 3) * 8, &pdpte) || (pdpte & kPresent) == 0)
			return false;
		table = pdpte & kAddr;
		level = 2;
		linear = la;
	} else {
		table = r.cr3 & kAddr;
		level = (r.cr4 & kLa57) != 0 ? 5 : 4;
	}
	for (; level >= 1; level--) {
		const uint32_t shift = 12 + 9 * (level - 1);
		uint64_t e = 0;
		if (!read64(ctx, table + ((linear >> shift) & 0x1FF) * 8, &e) || (e & kPresent) == 0)
			return false;
		if (level == 1 || ((level == 2 || level == 3) && (e & kPageSize) != 0)) {
			const uint64_t pageMask = (1ull << shift) - 1;
			*gpa = (e & kAddr & ~pageMask) | (linear & pageMask);
			return true;
		}
		table = e & kAddr;
	}
	return false;
}

} // namespace RyzentoshCPUModel
