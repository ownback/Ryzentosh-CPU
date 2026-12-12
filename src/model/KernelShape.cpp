// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Written from ADR-0002 §5.3 and ADR-0004 §3.2; the facts are listed in KernelShape.h.

#include "KernelShape.h"

#include "Sha256.h"

namespace RyzentoshCPUModel {

bool shapeMatches(const uint8_t *code, const ShapePin &pin) {
	if (code == nullptr || !pinWellFormed(pin))
		return false;
	Sha256 ctx;
	sha256Init(ctx);
	uint32_t m = 0;   // the first mask that doesn't end at or before the current byte
	for (uint32_t at = 0; at < pin.length; at++) {
		while (m < pin.maskCount && static_cast<uint32_t>(pin.masks[m].offset) + kShapeMaskBytes <= at)
			m++;
		const bool masked = m < pin.maskCount && at >= pin.masks[m].offset;
		const uint8_t byte = masked ? 0 : code[at];
		sha256Update(ctx, &byte, 1);
	}
	return sha256FinalMatches(ctx, pin.sha256);
}

bool slideSection(uint64_t headerAddr, uint64_t textVmaddr, uint64_t sectAddr, uint64_t sectSize, KernelRange &out) {
	out = {0, 0};
	if (sectSize == 0 || headerAddr < textVmaddr)
		return false;
	const uint64_t shift = headerAddr - textVmaddr;
	if (sectAddr > UINT64_MAX - shift)
		return false;   // start wraps
	const uint64_t start = sectAddr + shift;
	if (sectSize > UINT64_MAX - start)
		return false;   // end wraps, or is exactly 2^64
	out = {start, sectSize};
	return true;
}

bool rangeHolds(const KernelRange &range, uint64_t addr, uint64_t accessSize, uint64_t align) {
	if (align == 0 || (align & (align - 1)) != 0 || (addr & (align - 1)) != 0)
		return false;
	if (range.size == 0 || range.size > UINT64_MAX - range.start)
		return false;
	if (accessSize == 0 || accessSize > range.size)
		return false;
	// start <= addr and addr <= end - accessSize, as addr - start <= size - accessSize: neither side wraps.
	return addr >= range.start && addr - range.start <= range.size - accessSize;
}

} // namespace RyzentoshCPUModel
