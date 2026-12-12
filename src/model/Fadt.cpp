// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Written from ADR-0002 §5.2 step 5 and the ACPI 6.5 spec; the facts are listed in Fadt.h.

#include "Fadt.h"

namespace RyzentoshCPUModel {

namespace {
constexpr uint32_t kOffLength = 4, kOffRevision = 8;
constexpr uint32_t kOffPm1aEvt = 56, kOffPm1bEvt = 60, kOffPm1aCnt = 64;
constexpr uint32_t kOffPm1EvtLen = 88, kOffCstCnt = 95, kOffFlags = 112;
constexpr uint32_t kOffXPm1aEvt = 148, kOffXPm1bEvt = 160, kOffXPm1aCnt = 172;
constexpr uint32_t kGasBytes = 12, kGasAddressOffset = 4;
constexpr uint32_t kFlagHwReduced = 1u << 20;
constexpr uint8_t kSpaceSystemIo = 0x01;
constexpr uint64_t kMaxIoPort = 0xFFFF;
constexpr uint8_t kMinPm1EvtLen = 4;

uint32_t le32(const uint8_t *p) {
	return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
	       static_cast<uint32_t>(p[3]) << 24;
}
uint64_t le64(const uint8_t *p) { return static_cast<uint64_t>(le32(p)) | static_cast<uint64_t>(le32(p + 4)) << 32; }

// The X_ GAS at xOff if the table holds all of it and its address is non-zero, else the 32-bit field at off.
FadtBlock selectBlock(const uint8_t *t, uint32_t length, uint32_t off, uint32_t xOff) {
	if (length >= xOff + kGasBytes) {
		uint64_t address = le64(t + xOff + kGasAddressOffset);
		if (address != 0)
			return {t[xOff], true, address};
	}
	return {kSpaceSystemIo, false, le32(t + off)};
}

bool isPort(const FadtBlock &b) { return b.space == kSpaceSystemIo && b.address != 0 && b.address <= kMaxIoPort; }
uint16_t portOf(const FadtBlock &b) { return isPort(b) ? static_cast<uint16_t>(b.address) : 0; }

Type3Drop type3Drop(const FadtInfo &f) {
	if (f.hwReduced)
		return Type3Drop::HwReduced;
	if (f.pm1a.space != kSpaceSystemIo)
		return Type3Drop::Pm1aNotSystemIo;
	if (f.pm1a.address == 0 || f.pm1a.address > kMaxIoPort)
		return Type3Drop::Pm1aAddress;
	if (f.pm1EvtLen < kMinPm1EvtLen)
		return Type3Drop::Pm1EvtLen;
	if (f.pm1b.address != 0 && f.pm1b.space != kSpaceSystemIo)
		return Type3Drop::Pm1bNotSystemIo;
	if (f.pm1b.address > kMaxIoPort)
		return Type3Drop::Pm1bAddress;
	return Type3Drop::None;
}
} // namespace

FadtInfo readFadt(const uint8_t *table, uint32_t length) {
	FadtInfo f {};
	f.refusal = FadtRefusal::Unreadable;
	f.type3Drop = Type3Drop::Unreadable;
	if (table == nullptr || length < kFadtMinLength || table[0] != 'F' || table[1] != 'A' || table[2] != 'C' ||
	    table[3] != 'P')
		return f;
	uint32_t tableLength = le32(table + kOffLength);
	if (tableLength < kFadtMinLength || tableLength > length)
		return f;

	// From here on, only bytes below tableLength are read.
	f.length = tableLength;
	f.revision = table[kOffRevision];
	f.cstCnt = table[kOffCstCnt];
	f.pm1EvtLen = table[kOffPm1EvtLen];
	f.flags = le32(table + kOffFlags);
	f.hwReduced = (f.flags & kFlagHwReduced) != 0;
	f.pm1a = selectBlock(table, tableLength, kOffPm1aEvt, kOffXPm1aEvt);
	f.pm1b = selectBlock(table, tableLength, kOffPm1bEvt, kOffXPm1bEvt);
	f.pm1aControl = selectBlock(table, tableLength, kOffPm1aCnt, kOffXPm1aCnt);
	f.pm1aStatusPort = portOf(f.pm1a);
	f.pm1bStatusPort = portOf(f.pm1b);
	f.pm1aControlPort = portOf(f.pm1aControl);
	f.type3Drop = type3Drop(f);
	f.type3Allowed = f.type3Drop == Type3Drop::None;
	f.refusal = f.cstCnt != 0 ? FadtRefusal::CstCnt : FadtRefusal::None;
	return f;
}

} // namespace RyzentoshCPUModel
