// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H6: the FADT reader (ADR-0002 §5.2 step 5), over whole tables including the 36-byte header, as
// getACPITableData returns them. Field offsets are from the ACPI 6.5 spec, §5.2.9.

#include <cstring>

#include "check.h"
#include "../../src/model/Fadt.h"

using namespace RyzentoshCPUModel;

namespace {
constexpr uint32_t kBufLen = 300;
uint8_t fadt[kBufLen];

void put8(uint32_t off, uint8_t v) { fadt[off] = v; }
void put32(uint32_t off, uint32_t v) {
	for (uint32_t i = 0; i < 4; i++)
		fadt[off + i] = static_cast<uint8_t>(v >> (8 * i));
}
void put64(uint32_t off, uint64_t v) {
	for (uint32_t i = 0; i < 8; i++)
		fadt[off + i] = static_cast<uint8_t>(v >> (8 * i));
}
void putGas(uint32_t off, uint8_t space, uint8_t width, uint64_t address) {
	put8(off, space);
	put8(off + 1, width);
	put8(off + 2, 0);
	put8(off + 3, 0);
	put64(off + 4, address);
}

constexpr uint32_t kPm1aEvt = 56, kPm1bEvt = 60, kPm1aCnt = 64, kPm1EvtLen = 88, kCstCnt = 95, kFlags = 112;
constexpr uint32_t kXPm1aEvt = 148, kXPm1bEvt = 160, kXPm1aCnt = 172;
constexpr uint8_t kSysMem = 0, kSysIo = 1;

// A table with the bench's 32-bit values (§3.7: PM1a_EVT_BLK 0x800, CST_CNT 0).
void build(uint32_t headerLength, uint8_t revision) {
	std::memset(fadt, 0, sizeof fadt);
	std::memcpy(fadt, "FACP", 4);
	put32(4, headerLength);
	put8(8, revision);
	put32(kPm1aEvt, 0x800);
	put32(kPm1aCnt, 0x804);
	put8(kPm1EvtLen, 4);
	put32(kFlags, 0x000084A5);   // WBINVD, C1 supported, ... but not HW_REDUCED_ACPI
}
// Revision 6 with X_ blocks that mirror the 32-bit ones.
void buildRev6WithX() {
	build(276, 6);
	putGas(kXPm1aEvt, kSysIo, 32, 0x800);
	putGas(kXPm1aCnt, kSysIo, 16, 0x804);
}

FadtInfo read(uint32_t bufLen = kBufLen) { return readFadt(fadt, bufLen); }
} // namespace

TEST(fadt_rev1_32bit_blocks) {
	build(116, 1);
	FadtInfo f = read(116);
	CHECK(f.refusal == FadtRefusal::None);
	CHECK_EQ(f.revision, 1);
	CHECK_EQ(f.length, 116u);
	CHECK_EQ(f.cstCnt, 0);
	CHECK_EQ(f.pm1EvtLen, 4);
	CHECK(!f.hwReduced);
	CHECK(f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::None);
	CHECK_EQ(f.pm1aStatusPort, 0x800);
	CHECK_EQ(f.pm1bStatusPort, 0);
	CHECK_EQ(f.pm1aControlPort, 0x804);
	CHECK(!f.pm1a.extended);
	CHECK_EQ(f.pm1a.space, kSysIo);
	CHECK_EQ(f.pm1a.address, 0x800u);
}

TEST(fadt_bench_values) {
	buildRev6WithX();
	FadtInfo f = read();
	CHECK(f.refusal == FadtRefusal::None);
	CHECK_EQ(f.revision, 6);
	CHECK_EQ(f.cstCnt, 0);
	CHECK_EQ(f.pm1aStatusPort, 0x800);
	CHECK(f.pm1a.extended);
	CHECK(f.type3Allowed);
}

TEST(fadt_x_blocks_preferred) {
	buildRev6WithX();
	put32(kPm1bEvt, 0x820);
	putGas(kXPm1aEvt, kSysIo, 32, 0x1800);
	putGas(kXPm1bEvt, kSysIo, 32, 0x1820);
	putGas(kXPm1aCnt, kSysIo, 16, 0x1804);
	FadtInfo f = read();
	CHECK_EQ(f.pm1aStatusPort, 0x1800);
	CHECK_EQ(f.pm1bStatusPort, 0x1820);
	CHECK_EQ(f.pm1aControlPort, 0x1804);
	CHECK(f.pm1a.extended && f.pm1b.extended && f.pm1aControl.extended);
	CHECK(f.type3Allowed);
}

TEST(fadt_zero_x_address_falls_back) {
	build(276, 6);
	put32(kPm1bEvt, 0x820);
	putGas(kXPm1aEvt, kSysMem, 32, 0);   // a zero address: the 32-bit field wins, whatever the space says
	FadtInfo f = read();
	CHECK(!f.pm1a.extended);
	CHECK_EQ(f.pm1a.space, kSysIo);
	CHECK_EQ(f.pm1aStatusPort, 0x800);
	CHECK_EQ(f.pm1bStatusPort, 0x820);
	CHECK_EQ(f.pm1aControlPort, 0x804);
	CHECK(f.type3Allowed);
}

TEST(fadt_table_too_short_for_x_pm1b) {
	// The header Length covers X_PM1a_EVT_BLK (148..159) but not X_PM1b_EVT_BLK (160..171).
	buildRev6WithX();
	put32(4, 168);
	put32(kPm1bEvt, 0x820);
	putGas(kXPm1aEvt, kSysIo, 32, 0x1800);
	putGas(kXPm1bEvt, kSysIo, 32, 0x1820);
	FadtInfo f = read();
	CHECK_EQ(f.length, 168u);
	CHECK(f.pm1a.extended);
	CHECK_EQ(f.pm1aStatusPort, 0x1800);
	CHECK(!f.pm1b.extended);
	CHECK_EQ(f.pm1bStatusPort, 0x820);
	CHECK(!f.pm1aControl.extended);
	CHECK_EQ(f.pm1aControlPort, 0x804);
	// One byte short of X_PM1a's end: X_PM1a isn't used either.
	put32(4, 159);
	f = read();
	CHECK(!f.pm1a.extended);
	CHECK_EQ(f.pm1aStatusPort, 0x800);
	// Exactly covering it.
	put32(4, 160);
	f = read();
	CHECK(f.pm1a.extended);
}

TEST(fadt_only_header_length_is_parsed) {
	// The buffer is longer than the header says; the X_ blocks beyond the Length are ignored.
	buildRev6WithX();
	put32(4, 116);
	putGas(kXPm1aEvt, kSysMem, 32, 0xFED80000);
	FadtInfo f = read();
	CHECK(f.refusal == FadtRefusal::None);
	CHECK(!f.pm1a.extended);
	CHECK_EQ(f.pm1aStatusPort, 0x800);
	CHECK(f.type3Allowed);
}

TEST(fadt_pm1b) {
	// None.
	buildRev6WithX();
	FadtInfo f = read();
	CHECK_EQ(f.pm1bStatusPort, 0);
	CHECK_EQ(f.pm1b.address, 0u);
	CHECK(f.type3Allowed);
	// Present, 32-bit.
	put32(kPm1bEvt, 0x820);
	f = read();
	CHECK_EQ(f.pm1bStatusPort, 0x820);
	CHECK(f.type3Allowed);
	// Present but not SystemIO.
	putGas(kXPm1bEvt, kSysMem, 32, 0xFED80820);
	f = read();
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::Pm1bNotSystemIo);
	CHECK_EQ(f.pm1bStatusPort, 0);
	// Present, SystemIO, beyond the I/O space.
	putGas(kXPm1bEvt, kSysIo, 32, 0x10000);
	f = read();
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::Pm1bAddress);
	CHECK_EQ(f.pm1bStatusPort, 0);
	CHECK_EQ(f.pm1aStatusPort, 0x800);
}

TEST(fadt_hw_reduced) {
	buildRev6WithX();
	put32(kFlags, 0x000084A5u | (1u << 20));
	FadtInfo f = read();
	CHECK(f.refusal == FadtRefusal::None);
	CHECK(f.hwReduced);
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::HwReduced);
}

TEST(fadt_pm1a_not_system_io) {
	buildRev6WithX();
	putGas(kXPm1aEvt, kSysMem, 32, 0xFED80800);
	FadtInfo f = read();
	CHECK(f.refusal == FadtRefusal::None);
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::Pm1aNotSystemIo);
	CHECK_EQ(f.pm1aStatusPort, 0);
	CHECK_EQ(f.pm1a.space, kSysMem);
	CHECK_EQ(f.pm1a.address, 0xFED80800u);
}

TEST(fadt_pm1a_address) {
	// Zero in both the 32-bit field and X_.
	build(276, 6);
	put32(kPm1aEvt, 0);
	FadtInfo f = read();
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::Pm1aAddress);
	CHECK_EQ(f.pm1aStatusPort, 0);
	// SystemIO beyond 0xFFFF.
	buildRev6WithX();
	putGas(kXPm1aEvt, kSysIo, 32, 0x10000);
	f = read();
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::Pm1aAddress);
	CHECK_EQ(f.pm1aStatusPort, 0);
}

TEST(fadt_pm1_evt_len) {
	buildRev6WithX();
	put8(kPm1EvtLen, 2);
	FadtInfo f = read();
	CHECK_EQ(f.pm1EvtLen, 2);
	CHECK(!f.type3Allowed);
	CHECK(f.type3Drop == Type3Drop::Pm1EvtLen);
	CHECK_EQ(f.pm1aStatusPort, 0x800);   // still reported, for the log
}

TEST(fadt_control_port_never_drops_type3) {
	buildRev6WithX();
	put32(kPm1aCnt, 0);
	putGas(kXPm1aCnt, kSysIo, 16, 0);
	FadtInfo f = read();
	CHECK_EQ(f.pm1aControlPort, 0);
	CHECK(f.type3Allowed);
	putGas(kXPm1aCnt, kSysMem, 16, 0xFED80804);
	f = read();
	CHECK_EQ(f.pm1aControlPort, 0);
	CHECK(f.type3Allowed);
	putGas(kXPm1aCnt, kSysIo, 16, 0x10004);
	f = read();
	CHECK_EQ(f.pm1aControlPort, 0);
	CHECK(f.type3Allowed);
}

TEST(fadt_unreadable) {
	buildRev6WithX();
	// Null.
	CHECK(readFadt(nullptr, kBufLen).refusal == FadtRefusal::Unreadable);
	// Buffer shorter than the revision 1 table.
	CHECK(read(115).refusal == FadtRefusal::Unreadable);
	// Header Length beyond the buffer.
	put32(4, 277);
	CHECK(read(276).refusal == FadtRefusal::Unreadable);
	// Header Length below 116.
	put32(4, 115);
	CHECK(read().refusal == FadtRefusal::Unreadable);
	// Bad signature.
	buildRev6WithX();
	fadt[3] = 'Q';
	FadtInfo f = read();
	CHECK(f.refusal == FadtRefusal::Unreadable);
	CHECK(!f.type3Allowed);
	CHECK_EQ(f.pm1aStatusPort, 0);
	// Sanity: the same table with the right signature is readable.
	fadt[3] = 'P';
	CHECK(read().refusal == FadtRefusal::None);
}

TEST(fadt_cst_cnt) {
	buildRev6WithX();
	CHECK(read().refusal == FadtRefusal::None);
	put8(kCstCnt, 0xE3);
	FadtInfo f = read();
	CHECK(f.refusal == FadtRefusal::CstCnt);
	CHECK_EQ(f.cstCnt, 0xE3);
	CHECK_EQ(f.pm1aStatusPort, 0x800);   // the rest is still read, for the log
}
