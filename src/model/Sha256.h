// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// SHA-256 with a streaming API, for the build check's whole-function shape pins
// (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.3 steps 1 and 5). Pure, kernel-safe: no heap, no libc,
// no static initializers, no stack arrays. The pending block is kept as 16 big-endian words in the context and doubles
// as the message-schedule ring, so the kernel's default stack protector has nothing to guard.
//
// Facts: FIPS 180-4 §4.1.2 (functions), §4.2.2 (constants K), §5.1.1 (padding), §5.3.3 (initial hash), §6.2.2
// (computation). The length is a 64-bit byte count; the encoded bit count is exact below the standard's 2^64-bit limit.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kSha256Bytes = 32;
constexpr uint32_t kSha256BlockBytes = 64;

struct Sha256 {
	uint32_t state[8];
	uint32_t block[16];    // the pending block, big-endian words
	uint64_t totalBytes;
	uint32_t used;         // bytes waiting in block
};

void sha256Init(Sha256 &ctx);
// data may be null only when length is 0.
void sha256Update(Sha256 &ctx, const uint8_t *data, size_t length);
// Writes the digest; the context must be re-initialised before reuse.
void sha256Final(Sha256 &ctx, uint8_t digest[kSha256Bytes]);
// Finishes and compares with an expected digest, without a digest buffer on the stack.
bool sha256FinalMatches(Sha256 &ctx, const uint8_t expected[kSha256Bytes]);
void sha256(const uint8_t *data, size_t length, uint8_t digest[kSha256Bytes]);

} // namespace RyzentoshCPUModel
