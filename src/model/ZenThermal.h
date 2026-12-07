// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Decoding of the Zen thermal registers reached over SMN. Pure logic: no IOKit, no hardware access, host-testable.
//
// Register facts (studied, not copied; see docs/LLMs/decisions/ADR-0001-v0.1-sensors-and-mce.md §3):
//  - Reported temperature control, SMN 0x00059800 (Linux drivers/hwmon/k10temp.c, ZEN_REPORTED_TEMP_CTRL_BASE):
//    CurTmp = bits 31:21 in 0.125 °C steps. When bit 19 (CurTmpRangeSel) is set, or bits 17:16 (TJ_SEL) read 0b11,
//    the reading is offset by -49 °C.
//  - Per-CCD temperature, SMN 0x00059800 + ccdOffset + 4 * ccd: bits 10:0 in 0.125 °C steps, offset -49 °C;
//    bit 11 = valid. ccdOffset is 0x308 on family 19h models 60h-7Fh (Raphael, our 7900X3D is model 61h).
//  - The family 17h Tctl->Tdie offsets (1600X/1700X/1800X/2700X/Threadripper 19xx/29xx) don't apply to family 19h,
//    so Tdie == Tctl on this CPU.
//  - SMN returns all ones (a PCI error response) when the register can't be reached, and zero for read-as-zero.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kSmnThermalBase     = 0x00059800;
constexpr uint32_t kSmnCcdOffsetZen4   = 0x308;
constexpr uint32_t kMaxCcds            = 8;

// What we accept as a physically meaningful die temperature. Outside this window the register is treated as nonsense
// (a read-as-zero, a decode of a PCI error response, or a sensor that isn't running) and the key reports
// "can't be read" instead of a number.
constexpr int32_t kMinPlausibleMilliC  = -20000;
constexpr int32_t kMaxPlausibleMilliC  = 130000;

struct TempReading {
	bool valid;
	int32_t milliC;   // meaningful only when valid
};

// Decodes the Tctl register value read from kSmnThermalBase.
TempReading decodeTctl(uint32_t reg);

// Decodes a per-CCD temperature register value. valid is false when the CCD reports no reading (bit 11 clear),
// on the all-ones error response, or when the decoded value is implausible.
TempReading decodeCcd(uint32_t reg);

// SMN address of the temperature register of CCD `ccd` with the given model-specific offset.
constexpr uint32_t ccdTempAddress(uint32_t ccdOffset, uint32_t ccd) { return kSmnThermalBase + ccdOffset + ccd * 4; }

} // namespace RyzentoshCPUModel
