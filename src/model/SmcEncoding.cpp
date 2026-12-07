// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "SmcEncoding.h"

namespace RyzentoshCPUModel {

uint16_t encodeSignedFixed(int64_t milli, unsigned fractionBits) {
	// milli * 2^f / 1000, rounded half away from zero. |milli| is at most 2^31 here and f <= 15, so the product fits.
	int64_t scaled = milli * (int64_t {1} << fractionBits);
	int64_t q = scaled >= 0 ? (scaled + 500) / 1000 : (scaled - 500) / 1000;
	if (q > INT16_MAX)
		q = INT16_MAX;
	if (q < INT16_MIN)
		q = INT16_MIN;
	return static_cast<uint16_t>(static_cast<int16_t>(q));
}

int64_t decodeSignedFixedMilli(uint16_t code, unsigned fractionBits) {
	int64_t v = static_cast<int16_t>(code);
	return (v * 1000) / (int64_t {1} << fractionBits);
}

} // namespace RyzentoshCPUModel
