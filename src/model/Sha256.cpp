// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Written from FIPS 180-4; the facts are listed in Sha256.h.

#include "Sha256.h"

namespace RyzentoshCPUModel {

namespace {
constexpr uint32_t kK[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
constexpr uint32_t kInitial[8] = {
	0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};
constexpr uint32_t kLengthOffset = kSha256BlockBytes - 8;   // where the 64-bit bit count goes

constexpr uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

// One 64-byte block. The block's 16 words are the rolling message schedule, so the function has no stack array
// (on Darwin, LLVM's stack protector guards any stack array of 8 bytes or more). Clears the block for the next one.
void compress(uint32_t state[8], uint32_t w[16]) {
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
	for (uint32_t t = 0; t < 64; t++) {
		uint32_t wt;
		if (t < 16) {
			wt = w[t];
		} else {
			uint32_t w15 = w[(t - 15) & 15], w2 = w[(t - 2) & 15];
			uint32_t s0 = rotr(w15, 7) ^ rotr(w15, 18) ^ (w15 >> 3);
			uint32_t s1 = rotr(w2, 17) ^ rotr(w2, 19) ^ (w2 >> 10);
			wt = w[t & 15] + s0 + w[(t - 7) & 15] + s1;
			w[t & 15] = wt;
		}
		uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[t] + wt;
		uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
	state[5] += f;
	state[6] += g;
	state[7] += h;
	for (uint32_t i = 0; i < 16; i++)
		w[i] = 0;
}

// Appends one byte to the pending block (big-endian within each word), compressing a full block.
inline void pushByte(Sha256 &ctx, uint8_t byte) {
	ctx.block[ctx.used >> 2] |= static_cast<uint32_t>(byte) << (24 - 8 * (ctx.used & 3));
	if (++ctx.used == kSha256BlockBytes) {
		compress(ctx.state, ctx.block);
		ctx.used = 0;
	}
}

// Padding and length (FIPS 180-4 §5.1.1); ctx.state is then the digest.
void finish(Sha256 &ctx) {
	const uint64_t bits = ctx.totalBytes << 3;
	pushByte(ctx, 0x80);
	if (ctx.used > kLengthOffset) {
		compress(ctx.state, ctx.block);   // the rest of this block is already zero
		ctx.used = 0;
	}
	ctx.block[14] = static_cast<uint32_t>(bits >> 32);
	ctx.block[15] = static_cast<uint32_t>(bits);
	compress(ctx.state, ctx.block);
	ctx.used = 0;
}

inline uint8_t digestByte(const Sha256 &ctx, uint32_t i) {
	return static_cast<uint8_t>(ctx.state[i >> 2] >> (24 - 8 * (i & 3)));
}
} // namespace

void sha256Init(Sha256 &ctx) {
	for (uint32_t i = 0; i < 8; i++)
		ctx.state[i] = kInitial[i];
	for (uint32_t i = 0; i < 16; i++)
		ctx.block[i] = 0;
	ctx.totalBytes = 0;
	ctx.used = 0;
}

void sha256Update(Sha256 &ctx, const uint8_t *data, size_t length) {
	if (data == nullptr || length == 0)
		return;
	ctx.totalBytes += length;
	for (size_t i = 0; i < length; i++)
		pushByte(ctx, data[i]);
}

void sha256Final(Sha256 &ctx, uint8_t digest[kSha256Bytes]) {
	finish(ctx);
	for (uint32_t i = 0; i < kSha256Bytes; i++)
		digest[i] = digestByte(ctx, i);
}

bool sha256FinalMatches(Sha256 &ctx, const uint8_t expected[kSha256Bytes]) {
	finish(ctx);
	uint8_t diff = 0;
	for (uint32_t i = 0; i < kSha256Bytes; i++)
		diff = static_cast<uint8_t>(diff | (digestByte(ctx, i) ^ expected[i]));
	return diff == 0;
}

void sha256(const uint8_t *data, size_t length, uint8_t digest[kSha256Bytes]) {
	Sha256 ctx;
	sha256Init(ctx);
	sha256Update(ctx, data, length);
	sha256Final(ctx, digest);
}

} // namespace RyzentoshCPUModel
