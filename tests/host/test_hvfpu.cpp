// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §4.9 "XRSTOR image" (M2b item 2d): the kernel restores only an image that can't #GP (src/model/HvFpu.h).
// Written before the code; the standard-form cases follow amdhv tests/fpu_state_test.cpp @ 627b9f1.

#include "check.h"
#include "../../src/model/HvFpu.h"

#include <cstring>

using namespace RyzentoshCPUModel;

namespace {

constexpr uint32_t kBytes = 2752;   // a Zen 4 XSAVE area (CPUID.(0xD,0).ECX 0xAC0)
constexpr uint64_t kMask = 0xE7 | 0x2;

// Static: the tests share the kernel's 1 KiB frame limit.
struct Image {
	alignas(64) uint8_t b[kBytes];
	void set64(uint32_t off, uint64_t v) { std::memcpy(b + off, &v, 8); }
	void set32(uint32_t off, uint32_t v) { std::memcpy(b + off, &v, 4); }
};
Image gImage;

Image &fresh() {
	hvXsaveImageInit(gImage.b, kBytes);
	return gImage;
}

} // namespace

TEST(hvfpu_init_image_is_valid_and_reset) {
	Image &i = fresh();
	CHECK(hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
	CHECK(hvXsaveImageValid(i.b, 512, false, 0, false, 0xFFFF));
	uint32_t mxcsr;
	uint16_t fcw;
	std::memcpy(&mxcsr, i.b + kHvFxMxcsr, 4);
	std::memcpy(&fcw, i.b + kHvFxFcw, 2);
	CHECK_EQ(mxcsr, kHvMxcsrDefault);
	CHECK_EQ(fcw, kHvFcwDefault);
}

TEST(hvfpu_xstate_bv_inside_the_mask) {
	Image &i = fresh();
	i.set64(kHvXsaveXstateBv, 0x7);
	CHECK(hvXsaveImageValid(i.b, kBytes, true, kMask, false, 0xFFFF));
	i.set64(kHvXsaveXstateBv, 0x7 | (1ull << 9));   // PKRU: never in the guest mask
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, false, 0xFFFF));
	i.set64(kHvXsaveXstateBv, 0x7);
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, 0x3, false, 0xFFFF));
}

TEST(hvfpu_standard_form_needs_xcomp_bv_zero) {
	Image &i = fresh();
	i.set64(kHvXsaveXcompBv, 0x3);   // bit 63 clear but nonzero
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
}

TEST(hvfpu_compacted_form_rules) {
	Image &i = fresh();
	i.set64(kHvXsaveXcompBv, kHvXcompBvCompacted | 0x7);
	i.set64(kHvXsaveXstateBv, 0x3);
	CHECK(hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, false, 0xFFFF));   // no XSAVEC: refused
	i.set64(kHvXsaveXstateBv, 0x2 | 0x20);   // a component XCOMP_BV doesn't have
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
	i.set64(kHvXsaveXstateBv, 0x3);
	i.set64(kHvXsaveXcompBv, kHvXcompBvCompacted | 0x7 | (1ull << 9));   // XCOMP_BV outside the mask
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
}

TEST(hvfpu_reserved_header_bytes_zero) {
	for (uint32_t off = 528; off < 576; off += 7) {
		Image &i = fresh();
		i.b[off] = 1;
		CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
	}
}

TEST(hvfpu_mxcsr_against_the_mask) {
	Image &i = fresh();
	i.set32(kHvFxMxcsr, 0x1F80 | (1u << 6));   // DAZ: outside the default mask 0xFFBF
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, true, hvMxcsrMask(0)));
	CHECK(hvXsaveImageValid(i.b, kBytes, true, kMask, true, hvMxcsrMask(0xFFFF)));
	i.set32(kHvFxMxcsr, 0x10000);   // bits 31:16 are reserved everywhere
	CHECK(!hvXsaveImageValid(i.b, kBytes, true, kMask, true, 0xFFFF));
	CHECK(!hvXsaveImageValid(i.b, 512, false, 0, false, 0xFFFF));   // FXRSTOR checks it too
	CHECK_EQ(hvMxcsrMask(0), kHvMxcsrMaskDefault);
}

TEST(hvfpu_too_small_is_refused) {
	Image &i = fresh();
	CHECK(!hvXsaveImageValid(i.b, 575, true, kMask, true, 0xFFFF));
	CHECK(!hvXsaveImageValid(i.b, 511, false, 0, false, 0xFFFF));
	CHECK(!hvXsaveImageValid(nullptr, kBytes, true, kMask, true, 0xFFFF));
}
