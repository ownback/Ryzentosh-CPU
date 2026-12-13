// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// Criterion 4 (ADR-0004 §4.3; A0 Q1; A1 RE note Q3, Q5 row 7): the PIO notifier block of task traps 8 and 9. From
// amdhv's tests/ion_test.cpp @ 627b9f1, fixed: the block is AppleHV's 0x24 bytes with flags at +0x1c and a reserved
// word at +0x20 that must be 0 (amdhv read five qwords and took flags from +0x20), 0xC is ANY_SIZE | EXIT_FULL (amdhv
// called it ANY_VALUE | ANY_SIZE), and amdhv's port-0 refusal is dropped (not recorded Apple behaviour). Built byte by
// byte at explicit offsets, not from a struct. M2a: written before the code (tests first); they fail against the stub
// until M2b.

#include <cstring>

#include "check.h"
#include "../../src/model/HvPio.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

struct Block {
	uint8_t b[kHvPioBlockBytes];
};

void put64(uint8_t *p, uint64_t v) {
	for (int i = 0; i < 8; i++)
		p[i] = static_cast<uint8_t>(v >> (8 * i));
}
void put32(uint8_t *p, uint32_t v) {
	for (int i = 0; i < 4; i++)
		p[i] = static_cast<uint8_t>(v >> (8 * i));
}

Block block(uint64_t addr, uint64_t size, uint64_t value, uint32_t port, uint32_t flags, uint32_t reserved = 0) {
	Block k;
	std::memset(k.b, 0, sizeof k.b);
	put64(k.b + 0x00, addr);
	put64(k.b + 0x08, size);
	put64(k.b + 0x10, value);
	put32(k.b + 0x18, port);
	put32(k.b + 0x1c, flags);
	put32(k.b + 0x20, reserved);
	return k;
}

uint32_t decode(const Block &k, HvPioNotifier *out) { return hvDecodePioBlock(k.b, kHvPioBlockBytes, out); }

} // namespace

TEST(hvpio_block_is_0x24_bytes) {
	CHECK_EQ(kHvPioBlockBytes, 0x24u);
	CHECK_EQ(kHvIonAnyValue, 2u);
	CHECK_EQ(kHvIonAnySize, 4u);
	CHECK_EQ(kHvIonExitFull, 8u);
	HvPioNotifier n = {};
	const Block k = block(0x3F8, 1, 0x12, 0xA03, 0);
	CHECK(hvDecodePioBlock(k.b, kHvPioBlockBytes, &n) == kHvSuccess);
	CHECK(hvDecodePioBlock(k.b, 0x28, &n) != kHvSuccess);   // amdhv's size
}

TEST(hvpio_decode_fields) {
	HvPioNotifier n = {};
	CHECK(decode(block(0x3F8, 1, 0x12, 0xA03, 0), &n) == kHvSuccess);
	CHECK(n.addr == 0x3F8);
	CHECK(n.size == 1);
	CHECK(n.value == 0x12);
	CHECK(n.port == 0xA03);
	CHECK(n.flags == 0);
}

TEST(hvpio_flags_at_0x1c) {
	HvPioNotifier n = {};
	// ANY_SIZE | EXIT_FULL (0xC): the size need not be 1, 2 or 4.
	CHECK(decode(block(0x3F8, 3, 0, 0xA03, kHvIonAnySize | kHvIonExitFull), &n) == kHvSuccess);
	CHECK(n.flags == (kHvIonAnySize | kHvIonExitFull));
	// ANY_VALUE: the value need not fit the size.
	CHECK(decode(block(0x3F8, 1, 0x1234, 0xA03, kHvIonAnyValue), &n) == kHvSuccess);
	CHECK(n.flags == kHvIonAnyValue);
	CHECK(decode(block(0x3F8, 2, 0, 0xA03, kHvIonAnyValue | kHvIonAnySize | kHvIonExitFull), &n) == kHvSuccess);
	CHECK(n.flags == 0xEu);
}

TEST(hvpio_reserved_word_must_be_zero) {
	HvPioNotifier n = {};
	CHECK(decode(block(0x3F8, 1, 0, 0xA03, 0, 1), &n) == kHvBadArgument);
	CHECK(decode(block(0x3F8, 1, 0, 0xA03, 0, 0x80000000u), &n) == kHvBadArgument);
	// amdhv's model: flags written at +0x20 instead of +0x1c.
	CHECK(decode(block(0x3F8, 1, 0, 0xA03, 0, kHvIonAnySize | kHvIonExitFull), &n) == kHvBadArgument);
}

TEST(hvpio_field_limits) {
	HvPioNotifier n = {};
	CHECK(decode(block(0xFFFF, 1, 0, 0xA03, 0), &n) == kHvSuccess);
	CHECK(decode(block(0x10000, 1, 0, 0xA03, 0), &n) == kHvBadArgument);   // port I/O only
	static const uint64_t kBadSizes[] = {0, 3, 5, 8};
	for (uint64_t size : kBadSizes)
		CHECK(decode(block(0x3F8, size, 0, 0xA03, 0), &n) == kHvBadArgument);
	CHECK(decode(block(0x3F8, 1, 0xFF, 0xA03, 0), &n) == kHvSuccess);
	CHECK(decode(block(0x3F8, 1, 0x100, 0xA03, 0), &n) == kHvBadArgument);
	CHECK(decode(block(0x3F8, 2, 0xFFFF, 0xA03, 0), &n) == kHvSuccess);
	CHECK(decode(block(0x3F8, 2, 0x10000, 0xA03, 0), &n) == kHvBadArgument);
	CHECK(decode(block(0x3F8, 4, 0xFFFFFFFFull, 0xA03, 0), &n) == kHvSuccess);
	CHECK(decode(block(0x3F8, 4, 0x100000000ull, 0xA03, 0), &n) == kHvBadArgument);
	static const uint32_t kBadFlags[] = {1, 0x10, 0x80000000u};
	for (uint32_t flags : kBadFlags)
		CHECK(decode(block(0x3F8, 1, 0, 0xA03, flags), &n) == kHvBadArgument);
}

// ---- PR-stage RE 2 item 3 (added in M2b) ---------------------------------------------------------------------------

TEST(hvpio_re2_any_size_skips_size_and_value) {
	HvPioNotifier n = {};
	CHECK(decode(block(0x3F8, 1, 0x1234, 0xA03, kHvIonAnySize), &n) == kHvSuccess);   // value doesn't fit 1 byte
	CHECK(decode(block(0x3F8, 0, ~0ull, 0xA03, kHvIonAnySize), &n) == kHvSuccess);
	CHECK(decode(block(0x3F8, 1, 0x1234, 0xA03, 0), &n) == kHvBadArgument);
}

TEST(hvpio_re2_copyin_size_and_field_order) {
	HvPioNotifier n = {};
	const Block k = block(0x3F8, 1, 0, 0xA03, 0);
	CHECK(hvDecodePioBlock(k.b, 0x20, &n) == kHvError);   // anything but the 0x24-byte copy-in: HV_ERROR
	CHECK(hvDecodePioBlock(nullptr, kHvPioBlockBytes, &n) == kHvError);
	CHECK(decode(block(0x10000, 3, 0, 0xA03, 1, 1), &n) == kHvBadArgument);
}

TEST(hvpio_re2_only_a_plain_out_is_offered) {
	CHECK(hvPioNotifierEligible(false, false, false));    // OUT
	CHECK(!hvPioNotifierEligible(true, false, false));    // IN to a notified port: always exit 30
	CHECK(!hvPioNotifierEligible(false, true, false));    // OUTS
	CHECK(!hvPioNotifierEligible(false, false, true));    // REP
	CHECK(!hvPioNotifierEligible(true, true, true));
}

TEST(hvpio_re2_value_is_full_rax) {
	CHECK(hvPioNotifierValue(0x1122334455667788ull) == 0x1122334455667788ull);   // not masked to the size
	HvPioNotifier n = {0x3F8, 1, 0x88, 0xA03, 0};
	CHECK(!hvPioNotifierMatches(n, 0x3F8, 1, hvPioNotifierValue(0x1122334455667788ull)));
	CHECK(hvPioNotifierMatches(n, 0x3F8, 1, hvPioNotifierValue(0x88)));
	n.flags = kHvIonAnyValue;
	CHECK(hvPioNotifierMatches(n, 0x3F8, 1, 0x1122334455667788ull));
	CHECK(!hvPioNotifierMatches(n, 0x3F9, 1, 0x88));
	CHECK(!hvPioNotifierMatches(n, 0x3F8, 2, 0x88));
	n.flags = kHvIonAnyValue | kHvIonAnySize;
	CHECK(hvPioNotifierMatches(n, 0x3F8, 4, 0));
}

TEST(hvpio_re2_fire_outcome) {
	CHECK(!hvPioSendFailed(HvPioSend::Sent, 0));
	CHECK(!hvPioSendFailed(HvPioSend::QueueFull, 0));               // dropped, but handled
	CHECK(hvPioSendFailed(HvPioSend::QueueFull, kHvIonExitFull));
	CHECK(hvPioSendFailed(HvPioSend::Error, 0));
	CHECK(hvPioFireResolves(1, 0));
	CHECK(hvPioFireResolves(3, 0));
	CHECK(!hvPioFireResolves(0, 0));   // no match: exit 30, RIP unchanged
	CHECK(!hvPioFireResolves(2, 1));
}

TEST(hvpio_svm_ioio_decode) {
	// OUT DX, AL to 0x3F8; IN EAX, DX from 0xCF8; REP OUTSW to 0x1F0 (APM vol. 2 §15.10.2).
	HvSvmIo io = hvSvmIoDecode(0x3F8ull << 16 | 0x10);
	CHECK_EQ(io.port, 0x3F8u);
	CHECK_EQ(io.size, 1u);
	CHECK(!io.in && !io.string && !io.rep);
	CHECK(hvPioNotifierEligible(io.in, io.string, io.rep));
	io = hvSvmIoDecode(0xCF8ull << 16 | 0x40 | 1);
	CHECK_EQ(io.port, 0xCF8u);
	CHECK_EQ(io.size, 4u);
	CHECK(io.in);
	CHECK(!hvPioNotifierEligible(io.in, io.string, io.rep));
	io = hvSvmIoDecode(0x1F0ull << 16 | 0x20 | 8 | 4);
	CHECK_EQ(io.size, 2u);
	CHECK(io.string && io.rep && !io.in);
	CHECK(!hvPioNotifierEligible(io.in, io.string, io.rep));
	CHECK_EQ(hvSvmIoDecode(0).size, 0u);
}
