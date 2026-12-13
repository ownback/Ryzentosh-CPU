// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The XRSTOR image check (HvFpu.h; amdhv policy/FpuState.hpp @ 627b9f1, PROVENANCE.md).

#include "HvFpu.h"

namespace RyzentoshCPUModel {

namespace {

uint64_t load64(const uint8_t *p) {
	uint64_t v = 0;
	for (uint32_t i = 0; i < 8; i++)
		v |= static_cast<uint64_t>(p[i]) << (8 * i);
	return v;
}

uint32_t load32(const uint8_t *p) { return static_cast<uint32_t>(load64(p) & 0xFFFFFFFFull); }

void store(uint8_t *p, uint64_t v, uint32_t bytes) {
	for (uint32_t i = 0; i < bytes; i++)
		p[i] = static_cast<uint8_t>(v >> (8 * i));
}

} // namespace

uint32_t hvMxcsrMask(uint32_t reported) { return reported != 0 ? reported : kHvMxcsrMaskDefault; }

bool hvXsaveImageValid(const uint8_t *img, uint32_t bytes, bool xsave, uint64_t mask, bool xsavec, uint32_t mxcsrMask) {
	if (img == nullptr || bytes < kHvXsaveLegacyBytes)
		return false;
	if ((load32(img + kHvFxMxcsr) & ~mxcsrMask) != 0)
		return false;
	if (!xsave)
		return true;
	if (bytes < kHvXsaveHeaderEnd)
		return false;
	const uint64_t xstateBv = load64(img + kHvXsaveXstateBv), xcompBv = load64(img + kHvXsaveXcompBv);
	if ((xcompBv & kHvXcompBvCompacted) == 0) {
		if (xcompBv != 0 || (xstateBv & ~mask) != 0)
			return false;
	} else {
		const uint64_t comps = xcompBv & ~kHvXcompBvCompacted;
		if (!xsavec || (xstateBv & ~comps) != 0 || (comps & ~mask) != 0)
			return false;
	}
	for (uint32_t i = kHvXsaveXcompBv + 8; i < kHvXsaveHeaderEnd; i++)
		if (img[i] != 0)
			return false;
	return true;
}

void hvXsaveImageInit(uint8_t *img, uint32_t bytes) {
	for (uint32_t i = 0; i < bytes; i++)
		img[i] = 0;
	if (bytes < kHvXsaveLegacyBytes)
		return;
	store(img + kHvFxFcw, kHvFcwDefault, 2);
	store(img + kHvFxMxcsr, kHvMxcsrDefault, 4);
}

} // namespace RyzentoshCPUModel
