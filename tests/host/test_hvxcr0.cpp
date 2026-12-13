// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// Criterion 4, guest XCR0 (ADR-0004 §4.10; addendum O14): masked to CPUID.(0xD,0).EAX & 0xE7 with the validity rules,
// starting at 1, an invalid write ignored, switched on every entry and exit. The validity cases are amdhv's
// (tests/fpu_state_test.cpp testXcr0 @ 627b9f1), changed to AppleHV's mask: PKRU is never allowed (amdhv accepted
// 7 | PKRU). amdhv's XSAVE round trip isn't taken (it runs XSAVE/XRSTOR on the host). M2a: written before the code
// (tests first); they fail against the stubs until M2b.

#include "check.h"
#include "../../src/model/HvXcr0.h"

using namespace RyzentoshCPUModel;

namespace {

// CPUID.(0xD,0).EAX of a Zen 3 (x87, SSE, AVX) and of a Zen 4 (plus AVX-512 and PKRU, bit 9).
constexpr uint32_t kZen3Eax = 0x7;
constexpr uint32_t kZen4Eax = 0x2e7;

} // namespace

TEST(hvxcr0_mask) {
	CHECK(hvGuestXcr0Mask(true, true, kZen3Eax) == 0x7);
	CHECK(hvGuestXcr0Mask(true, true, kZen4Eax) == 0xe7);   // PKRU (bit 9) never
	CHECK(hvGuestXcr0Mask(true, true, 0xffffffffu) == 0xe7);   // nor MPX (3, 4) or AMX (17, 18)
	CHECK(hvGuestXcr0Mask(false, true, kZen4Eax) == 0);   // FXSAVE only
	CHECK(hvGuestXcr0Mask(true, false, kZen4Eax) == 0);
	CHECK_EQ(kHvXcr0Initial, 1u);
}

TEST(hvxcr0_validity) {
	const uint64_t avx2 = hvGuestXcr0Mask(true, true, kZen3Eax);
	const uint64_t avx512 = hvGuestXcr0Mask(true, true, kZen4Eax);
	CHECK(hvGuestXcr0Valid(1, avx2));                                      // x87 only
	CHECK(hvGuestXcr0Valid(3, avx2));                                      // + SSE
	CHECK(hvGuestXcr0Valid(7, avx2));                                      // + AVX
	CHECK(!hvGuestXcr0Valid(0, avx2));                                     // x87 can't be off
	CHECK(!hvGuestXcr0Valid(2, avx2));
	CHECK(!hvGuestXcr0Valid(5, avx2));                                     // AVX needs SSE
	CHECK(!hvGuestXcr0Valid(7 | kXcr0Opmask, avx2));                       // beyond the mask
	CHECK(!hvGuestXcr0Valid(1ull << 63, avx2));
	CHECK(hvGuestXcr0Valid(7 | kXcr0Avx512, avx512));
	CHECK(!hvGuestXcr0Valid(7 | kXcr0Opmask, avx512));                     // AVX-512 states come as a set
	CHECK(!hvGuestXcr0Valid(7 | kXcr0Opmask | kXcr0ZmmHi256, avx512));
	CHECK(!hvGuestXcr0Valid(3 | kXcr0Avx512, avx512));                     // ...and need AVX (all of 0xe4)
	CHECK(!hvGuestXcr0Valid(7 | kXcr0Pkru, avx512));                       // PKRU is outside AppleHV's mask
	CHECK(!hvGuestXcr0Valid(3, 0));                                        // FXSAVE: nothing but the initial value
}

TEST(hvxcr0_invalid_write_is_ignored) {
	const uint64_t mask = hvGuestXcr0Mask(true, true, kZen4Eax);
	uint64_t x = kHvXcr0Initial;
	x = hvGuestXcr0Apply(x, 7, mask);
	CHECK(x == 7);
	x = hvGuestXcr0Apply(x, 5, mask);   // invalid: kept, no error
	CHECK(x == 7);
	x = hvGuestXcr0Apply(x, 7 | kXcr0Pkru, mask);
	CHECK(x == 7);
	x = hvGuestXcr0Apply(x, 7 | kXcr0Avx512, mask);
	CHECK(x == 0xe7);
	x = hvGuestXcr0Apply(x, 1, mask);
	CHECK(x == 1);
}

TEST(hvxcr0_xsave_header_after_a_write) {
	uint64_t bv = 0xe7, comp = 1ull << 63;
	hvGuestXsaveHeaderFix(&bv, &comp, 1, 2688);   // over 512 bytes: XSTATE_BV &= xcr0 | 2, XCOMP_BV = 0
	CHECK(bv == 3);
	CHECK(comp == 0);
	bv = 0xe7;
	comp = 5;
	hvGuestXsaveHeaderFix(&bv, &comp, 7, kHvFxsaveBytes);   // FXSAVE area: no header to fix
	CHECK(bv == 0xe7);
	CHECK(comp == 5);
}

TEST(hvxcr0_switched_on_every_entry_and_exit) {
	// Entry: guest | 2 for the XRSTOR of the guest's state, then the guest's value. Exit: the reverse.
	HvXcr0Switch s = hvXcr0OnEntry(0xe7, 1);
	CHECK(s.first == 3);
	CHECK(s.second == 1);
	s = hvXcr0OnExit(0xe7, 1);
	CHECK(s.first == 3);
	CHECK(s.second == 0xe7);
	// Every time, whatever the values: equal values still switch (the eager rule).
	s = hvXcr0OnEntry(7, 7);
	CHECK(s.first == 7);
	CHECK(s.second == 7);
	s = hvXcr0OnExit(7, 0xe7);
	CHECK(s.first == 0xe7);
	CHECK(s.second == 7);
}
