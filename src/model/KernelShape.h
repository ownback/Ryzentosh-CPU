// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The build check's one shared helper: masked whole-function shape pins, the RIP-target decode, and the section
// slide and bounds checks. B1 uses it before any call into the PM interface and on the callbacks
// (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.3 steps 1 and 5); A1 reuses it for hv_get_support
// (ADR-0004 §3.2 "Decode" and condition 3). Pure logic, host-testable, kernel-safe.
//
// A pin is the SHA-256 of a function's exact bytes, [0, length), with the 4 bytes of every mask set to 0. Only two
// kinds of bytes are masked: a RIP-relative disp32 and the rel32 of a direct call/jump to outside the function.
// Every other byte, every other displacement and every immediate is compared exactly. tools/kshape/gen_pins.py
// derives the pins from the KDK kernel.
//
// Facts:
//  - x86-64 (Intel SDM vol. 2, §2.2.1.6): a RIP-relative operand's address is the end of its instruction (immediates
//    included) plus the sign-extended disp32. A rel32 branch target is the end of the instruction plus the rel32.
//  - ADR-0004 §3.2 condition 3: a section's address from the kernel's in-memory Mach-O header is shifted by the
//    header's address minus the __TEXT vmaddr in that header (0 for a slid header, the slide for an unslid one), and
//    an access is in bounds when start <= addr and addr <= end - size, computed so neither side can wrap.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kShapeMaxLength = 4096;
constexpr uint32_t kShapeMaskBytes = 4;

enum class ShapeMaskKind : uint8_t { RipDisp32, ExternalRel32 };

struct ShapeMask {
	uint16_t offset;   // the first of the 4 masked bytes, from the function's start
	uint16_t nextIp;   // the end of that instruction: a target is fnAddr + nextIp + disp
	ShapeMaskKind kind;
};

struct ShapePin {
	const char *name;        // for logs
	uint32_t length;         // bytes, the whole function
	const ShapeMask *masks;  // sorted by offset
	uint32_t maskCount;
	uint8_t sha256[32];      // over the masked bytes
};

// 1 <= length <= 4096; a name; masks sorted, non-overlapping, of a known kind, each with offset + 4 <= nextIp <=
// length. A pin that fails this never matches.
constexpr bool pinWellFormed(const ShapePin &pin) {
	if (pin.name == nullptr || pin.length < 1 || pin.length > kShapeMaxLength)
		return false;
	// Skipped in constant evaluation, where GCC won't compare an inline variable's address with null and a null
	// masks would stop the evaluation anyway.
	if (!__builtin_is_constant_evaluated() && pin.maskCount > 0 && pin.masks == nullptr)
		return false;
	if (pin.maskCount > pin.length / kShapeMaskBytes)
		return false;
	uint32_t prevEnd = 0;
	for (uint32_t i = 0; i < pin.maskCount; i++) {
		const ShapeMask &m = pin.masks[i];
		if (m.kind != ShapeMaskKind::RipDisp32 && m.kind != ShapeMaskKind::ExternalRel32)
			return false;
		const uint32_t end = static_cast<uint32_t>(m.offset) + kShapeMaskBytes;
		if (i > 0 && m.offset < prevEnd)
			return false;   // unsorted or overlapping
		if (end > m.nextIp || m.nextIp > pin.length)
			return false;
		prevEnd = end;
	}
	return true;
}

// A copy of pin with the first digest byte's low bit flipped, everything else equal: it never matches the code the
// pin was made from. Only the C7 fail-closed test builds use it (ADR-0002 §8 C7, §12 item 29); the real pins are
// never changed.
constexpr ShapePin pinWithFlippedDigest(const ShapePin &pin) {
	ShapePin p = pin;
	p.sha256[0] = static_cast<uint8_t>(p.sha256[0] ^ 0x01u);
	return p;
}

// Reads exactly pin.length bytes of code, streamed into the hash a byte at a time (no copy of the function).
bool shapeMatches(const uint8_t *code, const ShapePin &pin);

// The little-endian, signed disp32 or rel32 under a mask.
constexpr int32_t maskedDisp(const uint8_t *code, const ShapeMask &mask) {
	const uint8_t *p = code + mask.offset;
	const uint32_t u = static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
	                   static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
	return u <= 0x7FFFFFFFu ? static_cast<int32_t>(u) : static_cast<int32_t>(u - 0x80000000u) + INT32_MIN;
}

// fnAddr + nextIp + the sign-extended displacement, wrapping modulo 2^64.
constexpr uint64_t ripTarget(uint64_t fnAddr, const uint8_t *code, const ShapeMask &mask) {
	return fnAddr + mask.nextIp + static_cast<uint64_t>(static_cast<int64_t>(maskedDisp(code, mask)));
}

struct KernelRange {
	uint64_t start;
	uint64_t size;
};

// The running address of a section: sectAddr + (headerAddr - textVmaddr). Refuses a size of 0, headerAddr <
// textVmaddr, and any wrap (an end of exactly 2^64 included). On refusal, out is {0, 0}.
bool slideSection(uint64_t headerAddr, uint64_t textVmaddr, uint64_t sectAddr, uint64_t sectSize, KernelRange &out);

// An access of accessSize bytes at addr lies inside range: align is a power of two and addr is aligned;
// 1 <= accessSize <= size; start <= addr <= end - accessSize. A range that would wrap holds nothing.
bool rangeHolds(const KernelRange &range, uint64_t addr, uint64_t accessSize, uint64_t align);

} // namespace RyzentoshCPUModel
