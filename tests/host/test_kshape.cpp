// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The shared build-check helper (ADR-0002 §5.3 steps 1 and 5; ADR-0004 §3.2 "Decode" and condition 3): masked
// whole-function shape pins, the RIP-target decode, and the section slide and bounds checks.
//
// Every code buffer here is our own synthetic function made of generic x86-64 idioms (push rbp / mov rbp,rsp /
// RIP-relative mov / call rel32 / pop rbp / ret). No Apple code bytes.

#include <cstring>

#include "check.h"
#include "../../src/model/KernelShape.h"
#include "../../src/model/Sha256.h"

using namespace RyzentoshCPUModel;

namespace {
// A 34-byte synthetic function:
//   0  55                            push rbp
//   1  48 89 e5                      mov rbp, rsp
//   4  48 8b 05 <12 34 56 78>        mov rax, [rip + 0x78563412]   mask {7, 11, RipDisp32}
//  11  48 85 c0                      test rax, rax
//  14  74 06                         je +6 (to 22, internal)
//  16  e8 <f0 ff ff ff>              call rel32 -16 (external)     mask {17, 21, ExternalRel32}
//  21  90                            nop
//  22  c7 05 <00 10 00 00> 01 00 00 00  mov dword [rip + 0x1000], 1  mask {24, 32, RipDisp32}
//  32  5d                            pop rbp
//  33  c3                            ret
// Byte 34 (0xcc) is past the function, for the length +1 case.
const uint8_t kCode[35] = {
	0x55, 0x48, 0x89, 0xe5, 0x48, 0x8b, 0x05, 0x12, 0x34, 0x56, 0x78, 0x48, 0x85, 0xc0, 0x74, 0x06, 0xe8, 0xf0,
	0xff, 0xff, 0xff, 0x90, 0xc7, 0x05, 0x00, 0x10, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x5d, 0xc3, 0xcc,
};
constexpr uint32_t kCodeLength = 34;
constexpr ShapeMask kMasks[3] = {
	{7, 11, ShapeMaskKind::RipDisp32},
	{17, 21, ShapeMaskKind::ExternalRel32},
	{24, 32, ShapeMaskKind::RipDisp32},
};
// Python: hashlib.sha256(code[0:34] with bytes 7-10, 17-20 and 24-27 set to 0).hexdigest() =
// a8181946b791fe98928416e0e4c49f62222f6925bab37ecf726cfc5a057d0852.
constexpr ShapePin kPin = {
	"synthetic", kCodeLength, kMasks, 3,
	{0xa8, 0x18, 0x19, 0x46, 0xb7, 0x91, 0xfe, 0x98, 0x92, 0x84, 0x16, 0xe0, 0xe4, 0xc4, 0x9f, 0x62,
	 0x22, 0x2f, 0x69, 0x25, 0xba, 0xb3, 0x7e, 0xcf, 0x72, 0x6c, 0xfc, 0x5a, 0x05, 0x7d, 0x08, 0x52},
};

static_assert(pinWellFormed(kPin), "the synthetic pin is well formed");

bool inMask(uint32_t at) {
	for (const ShapeMask &m : kMasks)
		if (at >= m.offset && at < m.offset + 4u)
			return true;
	return false;
}

ShapePin withLength(uint32_t length) {
	ShapePin p = kPin;
	p.length = length;
	return p;
}

ShapePin withMasks(const ShapeMask *masks, uint32_t count, uint32_t length = kCodeLength) {
	ShapePin p = kPin;
	p.masks = masks;
	p.maskCount = count;
	p.length = length;
	return p;
}

bool wellFormedWith(const ShapeMask *masks, uint32_t count, uint32_t length = kCodeLength) {
	return pinWellFormed(withMasks(masks, count, length));
}
} // namespace

TEST(kshape_match) {
	CHECK(shapeMatches(kCode, kPin));
	// The digest is of the masked bytes, so it isn't the plain digest of the function.
	uint8_t plain[kSha256Bytes];
	sha256(kCode, kCodeLength, plain);
	CHECK(std::memcmp(plain, kPin.sha256, kSha256Bytes) != 0);
	CHECK(!shapeMatches(nullptr, kPin));
}

TEST(kshape_every_byte_outside_masks_is_compared) {
	uint8_t code[sizeof kCode];
	int refused = 0, positions = 0;
	for (uint32_t at = 0; at < kCodeLength; at++) {
		if (inMask(at))
			continue;
		positions++;
		for (uint32_t v = 0; v < 256; v++) {
			if (v == kCode[at])
				continue;
			std::memcpy(code, kCode, sizeof code);
			code[at] = static_cast<uint8_t>(v);
			if (!shapeMatches(code, kPin))
				refused++;
		}
	}
	CHECK_EQ(positions, 22);
	CHECK_EQ(refused, 22 * 255);
}

TEST(kshape_every_byte_inside_masks_is_ignored) {
	uint8_t code[sizeof kCode];
	int accepted = 0;
	for (uint32_t at = 0; at < kCodeLength; at++) {
		if (!inMask(at))
			continue;
		for (uint32_t v = 0; v < 256; v++) {
			std::memcpy(code, kCode, sizeof code);
			code[at] = static_cast<uint8_t>(v);
			if (shapeMatches(code, kPin))
				accepted++;
		}
	}
	CHECK_EQ(accepted, 12 * 256);
	// All twelve masked bytes changed at once.
	std::memcpy(code, kCode, sizeof code);
	for (const ShapeMask &m : kMasks)
		for (uint32_t i = 0; i < 4; i++)
			code[m.offset + i] = 0xa5;
	CHECK(shapeMatches(code, kPin));
}

TEST(kshape_length_off_by_one_refused) {
	CHECK(!shapeMatches(kCode, withLength(kCodeLength - 1)));
	CHECK(!shapeMatches(kCode, withLength(kCodeLength + 1)));
	CHECK(shapeMatches(kCode, withLength(kCodeLength)));
}

TEST(kshape_long_function_across_blocks) {
	// 4096 bytes (the limit), with masks straddling and touching SHA-256 block boundaries (every 64 bytes).
	static uint8_t code[kShapeMaxLength];
	for (uint32_t i = 0; i < kShapeMaxLength; i++)
		code[i] = static_cast<uint8_t>(i * 131 + 17);
	const ShapeMask masks[] = {
		{1, 5, ShapeMaskKind::RipDisp32},
		{60, 64, ShapeMaskKind::RipDisp32},       // ends at a boundary
		{64, 70, ShapeMaskKind::ExternalRel32},   // starts at one
		{126, 131, ShapeMaskKind::RipDisp32},     // straddles one
		{4092, 4096, ShapeMaskKind::ExternalRel32},
	};
	static uint8_t masked[kShapeMaxLength];
	std::memcpy(masked, code, sizeof masked);
	for (const ShapeMask &m : masks)
		std::memset(masked + m.offset, 0, 4);
	ShapePin pin = withMasks(masks, 5, kShapeMaxLength);
	sha256(masked, sizeof masked, pin.sha256);
	CHECK(pinWellFormed(pin));
	CHECK(shapeMatches(code, pin));
	const uint32_t outside[] = {0, 5, 59, 68, 125, 130, 2048, 4091};
	for (uint32_t at : outside) {
		code[at] ^= 0x40;
		CHECK(!shapeMatches(code, pin));
		code[at] ^= 0x40;
	}
	const uint32_t inside[] = {1, 4, 60, 63, 64, 67, 126, 129, 4092, 4095};
	for (uint32_t at : inside) {
		code[at] ^= 0x40;
		CHECK(shapeMatches(code, pin));
		code[at] ^= 0x40;
	}
}

TEST(kshape_pin_well_formed) {
	CHECK(pinWellFormed(kPin));
	CHECK(!pinWellFormed(withLength(0)));
	CHECK(!pinWellFormed(withLength(kShapeMaxLength + 1)));
	CHECK(wellFormedWith(nullptr, 0));
	CHECK(!wellFormedWith(nullptr, 1));
	ShapePin unnamed = kPin;
	unnamed.name = nullptr;
	CHECK(!pinWellFormed(unnamed));

	const ShapeMask unsorted[] = {{17, 21, ShapeMaskKind::ExternalRel32}, {7, 11, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(unsorted, 2));
	const ShapeMask overlapping[] = {{7, 11, ShapeMaskKind::RipDisp32}, {10, 14, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(overlapping, 2));
	const ShapeMask same[] = {{7, 11, ShapeMaskKind::RipDisp32}, {7, 11, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(same, 2));
	const ShapeMask adjacent[] = {{7, 11, ShapeMaskKind::RipDisp32}, {11, 15, ShapeMaskKind::RipDisp32}};
	CHECK(wellFormedWith(adjacent, 2));

	const ShapeMask pastEnd[] = {{31, 35, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(pastEnd, 1));        // bytes 31..34, length 34
	const ShapeMask lastBytes[] = {{30, 34, ShapeMaskKind::RipDisp32}};
	CHECK(wellFormedWith(lastBytes, 1));
	const ShapeMask nextIpPastEnd[] = {{7, 35, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(nextIpPastEnd, 1));
	const ShapeMask nextIpInsideDisp[] = {{7, 10, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(nextIpInsideDisp, 1));
	const ShapeMask hugeOffset[] = {{0xFFFE, 0xFFFF, ShapeMaskKind::RipDisp32}};
	CHECK(!wellFormedWith(hugeOffset, 1, kShapeMaxLength));
	ShapeMask badKind[] = {{7, 11, ShapeMaskKind::RipDisp32}};
	std::memset(&badKind[0].kind, 7, 1);
	CHECK(!wellFormedWith(badKind, 1));

	// A malformed pin never matches, even over bytes its digest describes.
	CHECK(!shapeMatches(kCode, withMasks(overlapping, 2)));
}

TEST(kshape_masked_disp) {
	CHECK_EQ(maskedDisp(kCode, kMasks[0]), 0x78563412);
	CHECK_EQ(maskedDisp(kCode, kMasks[1]), -16);
	CHECK_EQ(maskedDisp(kCode, kMasks[2]), 0x1000);
	const uint8_t edges[12] = {0x00, 0x00, 0x00, 0x80, 0xff, 0xff, 0xff, 0x7f, 0xff, 0xff, 0xff, 0xff};
	const ShapeMask m0 {0, 4, ShapeMaskKind::RipDisp32}, m4 {4, 8, ShapeMaskKind::RipDisp32},
	    m8 {8, 12, ShapeMaskKind::RipDisp32};
	CHECK_EQ(maskedDisp(edges, m0), INT32_MIN);
	CHECK_EQ(maskedDisp(edges, m4), INT32_MAX);
	CHECK_EQ(maskedDisp(edges, m8), -1);
}

TEST(kshape_rip_target) {
	const uint64_t fn = 0xffffff8000100000ull;
	CHECK(ripTarget(fn, kCode, kMasks[0]) == fn + 11 + 0x78563412);
	CHECK(ripTarget(fn, kCode, kMasks[1]) == fn + 21 - 16);
	CHECK(ripTarget(fn, kCode, kMasks[2]) == fn + 32 + 0x1000);

	const uint8_t d[12] = {0xf0, 0xff, 0xff, 0xff, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80};
	const ShapeMask neg {0, 4, ShapeMaskKind::RipDisp32};    // -16
	const ShapeMask pos {4, 8, ShapeMaskKind::RipDisp32};    // +32
	const ShapeMask minDisp {8, 12, ShapeMaskKind::RipDisp32};   // INT32_MIN
	// Wraps in unsigned arithmetic, both ways.
	CHECK(ripTarget(0x8, d, neg) == 0xfffffffffffffffcull);           // 8 + 4 - 16
	CHECK(ripTarget(0xfffffffffffffff0ull, d, pos) == 0x18);           // ... + 8 + 32
	CHECK(ripTarget(0xfffffffffffffffbull, d, neg) == 0xffffffffffffffefull);   // ... + 4 - 16
	CHECK(ripTarget(0x0, d, minDisp) == 0xffffffff8000000cull);            // 12 - 2^31
	CHECK(ripTarget(UINT64_MAX, d, minDisp) == 0xffffffff8000000bull);
}

TEST(kshape_slide_section) {
	const uint64_t text = 0xffffff8000200000ull, sect = 0xffffff8000c00000ull, size = 0x1000;
	KernelRange r {};
	// Slid header: its own fields already carry the slide.
	CHECK(slideSection(text, text, sect, size, r));
	CHECK(r.start == sect);
	CHECK(r.size == size);
	// Unslid header: shift by the slide.
	const uint64_t slide = 0x1a00000;
	CHECK(slideSection(text + slide, text, sect, size, r));
	CHECK(r.start == sect + slide);
	CHECK(r.size == size);
	// Refusals leave nothing usable behind.
	r = {1, 1};
	CHECK(!slideSection(text, text, sect, 0, r));
	CHECK(r.start == 0 && r.size == 0);
	CHECK(!slideSection(text - 1, text, sect, size, r));
	CHECK(!slideSection(text + 0x100000000ull, text, 0xffffffffff000000ull, size, r));         // start wraps
	CHECK(!slideSection(text, text, 0xfffffffffffff800ull, size, r));                        // end wraps
	CHECK(!slideSection(text, text, 0xfffffffffffff000ull, size, r));                        // end = 2^64
	CHECK(slideSection(text, text, 0xffffffffffffe000ull, size, r));                         // ends below 2^64
}

TEST(kshape_range_holds_edges) {
	const KernelRange r {0xffffff8000400000ull, 0x1000};
	const uint64_t s = r.start, e = r.start + r.size;
	CHECK(rangeHolds(r, s, 8, 8));
	CHECK(!rangeHolds(r, s - 8, 8, 8));
	CHECK(!rangeHolds(r, s - 1, 1, 1));
	CHECK(rangeHolds(r, s + 1, 1, 1));
	CHECK(rangeHolds(r, e - 8, 8, 8));
	CHECK(!rangeHolds(r, e, 8, 8));
	CHECK(rangeHolds(r, e - 1, 1, 1));
	CHECK(!rangeHolds(r, e, 1, 1));
	CHECK(rangeHolds(r, e - 9, 8, 1));
	CHECK(!rangeHolds(r, e - 7, 8, 1));       // runs one byte past the end
	CHECK(rangeHolds(r, e - 4, 4, 4));
	CHECK(!rangeHolds(r, e - 3, 4, 1));
	CHECK(rangeHolds(r, s, 0x1000, 8));       // the whole section
	CHECK(!rangeHolds(r, s, 0x1001, 1));
}

TEST(kshape_range_holds_alignment_and_sizes) {
	const KernelRange r {0xffffff8000400000ull, 0x1000};
	CHECK(!rangeHolds(r, r.start + 4, 8, 8));   // misaligned
	CHECK(rangeHolds(r, r.start + 4, 4, 4));
	CHECK(!rangeHolds(r, r.start + 2, 4, 4));
	CHECK(!rangeHolds(r, r.start, 8, 0));       // not a power of two
	CHECK(!rangeHolds(r, r.start, 8, 3));
	CHECK(!rangeHolds(r, r.start, 8, 12));
	CHECK(!rangeHolds(r, r.start, 0, 8));       // empty access
	CHECK(!rangeHolds(KernelRange {r.start, 4}, r.start, 8, 8));   // access larger than the section
	CHECK(rangeHolds(KernelRange {r.start, 8}, r.start, 8, 8));
	CHECK(!rangeHolds(KernelRange {r.start, 0}, r.start, 1, 1));   // empty section
}

TEST(kshape_range_holds_wrap) {
	// A range whose end would be 2^64 is refused outright.
	CHECK(!rangeHolds(KernelRange {UINT64_MAX - 7, 8}, UINT64_MAX - 7, 8, 8));
	const KernelRange top {UINT64_MAX - 15, 8};
	CHECK(rangeHolds(top, UINT64_MAX - 15, 8, 8));
	CHECK(!rangeHolds(top, UINT64_MAX - 7, 8, 8));
	CHECK(!rangeHolds(top, UINT64_MAX, 1, 1));
	CHECK(!rangeHolds(top, 0, 8, 8));
	const KernelRange low {0, 0x100};
	CHECK(rangeHolds(low, 0, 8, 8));
	CHECK(!rangeHolds(low, UINT64_MAX - 7, 8, 8));   // "below" start, as an unsigned address
	CHECK(!rangeHolds(low, 0x100, 8, 8));
	CHECK(!rangeHolds(KernelRange {0x1000, UINT64_MAX}, 0x1000, 8, 8));
}
