// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The FADT fields B1 needs (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.2 step 5). Pure logic,
// host-testable. The input is the whole table, 36-byte header included, as IOACPIPlatformDevice::getACPITableData
// returns it.
//
// Facts (ACPI 6.5 §5.2.9, "Fixed ACPI Description Table"; §5.2.3.2, "Generic Address Structure"):
//  - Header: signature "FACP" at 0, Length (u32) at 4, Revision at 8. A revision 1 FADT is 116 bytes.
//  - PM1a_EVT_BLK (u32) at 56, PM1b_EVT_BLK at 60, PM1a_CNT_BLK at 64: SystemIO port addresses, 0 = absent.
//  - PM1_EVT_LEN (u8) at 88: bytes in a PM1 event block; the status register is its first half.
//  - CST_CNT (u8) at 95: if non-zero, the value the OS writes to SMI_CMD to take over _CST.
//  - Flags (u32) at 112: bit 20 = HW_REDUCED_ACPI.
//  - X_PM1a_EVT_BLK at 148, X_PM1b_EVT_BLK at 160, X_PM1a_CNT_BLK at 172: 12-byte GAS each (space, bit width,
//    bit offset, access size, u64 address). A non-zero X_ address supersedes the 32-bit field.
//  - PM1 status bit 4 = BM_STS, write-1-to-clear.
//  - The bench (ADR-0002 §3.7, a legacy dump): PM1a_EVT_BLK 0x800, CST_CNT 0.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kFadtMinLength = 116;

enum class FadtRefusal : uint8_t {
	None,
	Unreadable,   // null, too short, wrong signature, or a header Length outside [116, buffer length]
	CstCnt,       // CST_CNT != 0: the firmware expects an SMI_CMD write B1 doesn't do
};

// Why every type-3 state is dropped; the first that applies.
enum class Type3Drop : uint8_t {
	None,
	HwReduced,         // Flags bit 20
	Pm1aNotSystemIo,
	Pm1aAddress,       // 0 or beyond 0xFFFF
	Pm1EvtLen,         // < 4: no 16-bit status register
	Pm1bNotSystemIo,   // a PM1b block is present but not SystemIO
	Pm1bAddress,       // a PM1b block is present beyond 0xFFFF
	Unreadable,        // the table couldn't be read (the refusal stops B1 anyway)
};

// The block selected for one register: the X_ GAS, or the 32-bit field (always SystemIO).
struct FadtBlock {
	uint8_t space;
	bool extended;      // from the X_ GAS
	uint64_t address;   // 0 = absent
};

struct FadtInfo {
	FadtRefusal refusal;
	uint8_t revision;
	uint32_t length;      // the header's Length
	uint8_t cstCnt;
	uint8_t pm1EvtLen;
	uint32_t flags;
	bool hwReduced;
	FadtBlock pm1a;
	FadtBlock pm1b;
	FadtBlock pm1aControl;
	bool type3Allowed;
	Type3Drop type3Drop;
	uint16_t pm1aStatusPort;    // 0 unless SystemIO in 1..0xFFFF
	uint16_t pm1bStatusPort;    // 0 = none
	uint16_t pm1aControlPort;   // for logging BM_RLD only; 0 = none
};

FadtInfo readFadt(const uint8_t *table, uint32_t length);

} // namespace RyzentoshCPUModel
