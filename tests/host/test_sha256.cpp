// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// SHA-256 (FIPS 180-4), the hash behind the build check's shape pins (ADR-0002 §5.3 steps 1 and 5). The expected
// digests are the FIPS 180-4 / NIST CSVP example values; the padding-edge digests were computed with Python's
// hashlib.

#include <cstring>

#include "check.h"
#include "../../src/model/Sha256.h"

using namespace RyzentoshCPUModel;

namespace {
// "0a1b..." (64 hex digits) -> 32 bytes.
void fromHex(const char *hex, uint8_t out[kSha256Bytes]) {
	auto nibble = [](char c) -> uint8_t {
		return static_cast<uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10);
	};
	for (uint32_t i = 0; i < kSha256Bytes; i++)
		out[i] = static_cast<uint8_t>(nibble(hex[2 * i]) << 4 | nibble(hex[2 * i + 1]));
}

bool digestIs(const uint8_t *data, size_t length, const char *hex) {
	uint8_t want[kSha256Bytes], got[kSha256Bytes];
	fromHex(hex, want);
	sha256(data, length, got);
	return std::memcmp(want, got, kSha256Bytes) == 0;
}

bool digestIs(const char *text, const char *hex) {
	return digestIs(reinterpret_cast<const uint8_t *>(text), std::strlen(text), hex);
}

// The padding-edge pattern: byte i = (31 i + 7) mod 256.
void pattern(uint8_t *out, size_t n) {
	for (size_t i = 0; i < n; i++)
		out[i] = static_cast<uint8_t>(i * 31 + 7);
}

const char kAbc448[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
} // namespace

TEST(sha256_fips_empty) {
	CHECK(digestIs("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
	// A null pointer with length 0 is the empty message.
	CHECK(digestIs(nullptr, 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}

TEST(sha256_fips_abc) {
	CHECK(digestIs("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

TEST(sha256_fips_448_bits) {
	CHECK(digestIs(kAbc448, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

TEST(sha256_fips_million_a) {
	// Streamed in uneven pieces, so whole-block and partial-block updates are both exercised.
	static uint8_t chunk[1000];
	std::memset(chunk, 'a', sizeof chunk);
	Sha256 ctx;
	sha256Init(ctx);
	size_t left = 1000000, step = 1;
	while (left > 0) {
		size_t n = step < left ? step : left;
		sha256Update(ctx, chunk, n);
		left -= n;
		step = step % 977 + 13;   // 13 .. 989, under the chunk size
	}
	uint8_t got[kSha256Bytes], want[kSha256Bytes];
	sha256Final(ctx, got);
	fromHex("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", want);
	CHECK(std::memcmp(got, want, kSha256Bytes) == 0);
}

TEST(sha256_split_at_every_offset) {
	const uint8_t *msg = reinterpret_cast<const uint8_t *>(kAbc448);
	const size_t n = sizeof kAbc448 - 1;
	uint8_t want[kSha256Bytes];
	sha256(msg, n, want);
	for (size_t cut = 0; cut <= n; cut++) {
		Sha256 ctx;
		sha256Init(ctx);
		sha256Update(ctx, msg, cut);
		sha256Update(ctx, msg + cut, n - cut);
		uint8_t got[kSha256Bytes];
		sha256Final(ctx, got);
		CHECK(std::memcmp(got, want, kSha256Bytes) == 0);
	}
	// And a 200-byte message, split everywhere, so the cut crosses block boundaries too.
	uint8_t big[200];
	pattern(big, sizeof big);
	sha256(big, sizeof big, want);
	for (size_t cut = 0; cut <= sizeof big; cut++) {
		Sha256 ctx;
		sha256Init(ctx);
		sha256Update(ctx, big, cut);
		sha256Update(ctx, big + cut, sizeof big - cut);
		uint8_t got[kSha256Bytes];
		sha256Final(ctx, got);
		CHECK(std::memcmp(got, want, kSha256Bytes) == 0);
	}
}

TEST(sha256_padding_edges) {
	uint8_t buf[65];
	pattern(buf, sizeof buf);
	CHECK(digestIs(buf, 55, "8aa994584139d128848eeebc4e815639ba5ab6e6e39574195a63ac4f14f7c43b"));
	CHECK(digestIs(buf, 56, "ad574708f75c044c9b85de64cb568ee7711ff4f36448c6242f053ba8f6cc2b63"));
	CHECK(digestIs(buf, 63, "280ed3e8ff1df845b2e7dfe6ac6cee817bef20e783cc65abc41b818b4d2fe076"));
	CHECK(digestIs(buf, 64, "c6ab9724ade5b6a7a1edfffb12f3aa9181351355af8fd08c919952ad211339dd"));
	CHECK(digestIs(buf, 65, "788367c73c7ddf4c53f65e68cc0d943e6227ab55b0e78ba63ace822b1c6301c0"));
}

TEST(sha256_byte_at_a_time) {
	uint8_t buf[65];
	pattern(buf, sizeof buf);
	Sha256 ctx;
	sha256Init(ctx);
	for (size_t i = 0; i < sizeof buf; i++)
		sha256Update(ctx, buf + i, 1);
	uint8_t got[kSha256Bytes], want[kSha256Bytes];
	sha256Final(ctx, got);
	fromHex("788367c73c7ddf4c53f65e68cc0d943e6227ab55b0e78ba63ace822b1c6301c0", want);
	CHECK(std::memcmp(got, want, kSha256Bytes) == 0);
}

TEST(sha256_final_matches) {
	uint8_t want[kSha256Bytes];
	fromHex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want);
	Sha256 ctx;
	sha256Init(ctx);
	sha256Update(ctx, reinterpret_cast<const uint8_t *>("abc"), 3);
	CHECK(sha256FinalMatches(ctx, want));
	for (uint32_t i = 0; i < kSha256Bytes; i++) {
		want[i] ^= 0x01;
		sha256Init(ctx);
		sha256Update(ctx, reinterpret_cast<const uint8_t *>("abc"), 3);
		CHECK(!sha256FinalMatches(ctx, want));
		want[i] ^= 0x01;
	}
}
