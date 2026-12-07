// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// SMC fixed-point encodings, as a real Mac's SMC stores them. Pure logic, integer only, host-testable.
//
// spXY is a signed two's-complement 16-bit value with Y fraction bits, stored big-endian. Evidence for two's
// complement (not sign-magnitude): Apple's own key reference lists the temperature error codes 0x8000 = -128,
// 0x8100 = -127, 0x8200 = -126 (VirtualSMC Docs/SMCKeysMacPro.html, "Special error codes"). VirtualSMC's
// encodeSp() writes sign-magnitude for negative numbers, so we encode ourselves.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

// Apple's "temperature can't be read" code for temperature keys (same reference as above).
constexpr uint16_t kSp78CantBeRead = 0x8000;

// Signed fixed point with `fractionBits` fraction bits from a value in thousandths (milli-units), rounded to nearest
// and saturated to the int16 range. Returned in host order; use storeBigEndian16() for the SMC data bytes.
uint16_t encodeSignedFixed(int64_t milli, unsigned fractionBits);

inline uint16_t encodeSp78(int32_t milliC) { return encodeSignedFixed(milliC, 8); }
// spa5: signed, 10 integer bits, 5 fraction bits (the type a real iMacPro1,1 uses for PCPT).
inline uint16_t encodeSpa5(uint64_t milliW) {
	return encodeSignedFixed(milliW > INT32_MAX ? INT32_MAX : static_cast<int64_t>(milliW), 5);
}

inline void storeBigEndian16(uint8_t out[2], uint16_t v) {
	out[0] = static_cast<uint8_t>(v >> 8);
	out[1] = static_cast<uint8_t>(v);
}

// The value a host-order spXY code stands for, in thousandths. For tests and diagnostics.
int64_t decodeSignedFixedMilli(uint16_t code, unsigned fractionBits);

} // namespace RyzentoshCPUModel
