// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "ZenThermal.h"

namespace RyzentoshCPUModel {

namespace {
constexpr uint32_t kPciErrorResponse   = 0xFFFFFFFFu;
constexpr uint32_t kCurTmpShift        = 21;
constexpr uint32_t kCurTmpRangeSel     = 1u << 19;
constexpr uint32_t kTjSelMask          = 3u << 16;
constexpr uint32_t kCcdValid           = 1u << 11;
constexpr uint32_t kCcdTempMask        = 0x7FFu;
constexpr int32_t  kStepMilliC         = 125;     // 0.125 °C
constexpr int32_t  kRangeOffsetMilliC  = 49000;   // -49 °C range offset

TempReading plausible(int32_t milliC) {
	if (milliC < kMinPlausibleMilliC || milliC > kMaxPlausibleMilliC)
		return {false, 0};
	return {true, milliC};
}
} // namespace

TempReading decodeTctl(uint32_t reg) {
	// Zero is what an unreachable or read-as-zero register returns; a real 0 °C reading still has the range bits
	// set or a non-zero CurTmp, so zero is never a legitimate value of the whole register.
	if (reg == kPciErrorResponse || reg == 0)
		return {false, 0};
	int32_t milliC = static_cast<int32_t>(reg >> kCurTmpShift) * kStepMilliC;
	if ((reg & kCurTmpRangeSel) || (reg & kTjSelMask) == kTjSelMask)
		milliC -= kRangeOffsetMilliC;
	return plausible(milliC);
}

TempReading decodeCcd(uint32_t reg) {
	if (reg == kPciErrorResponse || !(reg & kCcdValid))
		return {false, 0};
	return plausible(static_cast<int32_t>(reg & kCcdTempMask) * kStepMilliC - kRangeOffsetMilliC);
}

} // namespace RyzentoshCPUModel
