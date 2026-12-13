// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The guest's XCR0 (ADR-0004 §4.10; addendum O14; criterion 4). Pure logic, host-testable, kernel-safe. M2a (PR
// CPU#14): declarations and deliberately wrong stubs; the host tests (test_hvxcr0.cpp) fail until M2b.
//
// Facts (AppleHV `static_init`, `prepare_misc`, `load_guest_fp_state`, `load_host_fp_state`, 25G241):
//  - With XSAVE and OSXSAVE, the guest may set CPUID.(0xD,0).EAX & 0xE7 (x87, SSE, AVX, the three AVX-512 states;
//    never MPX, PKRU or AMX). Without them the area is FXSAVE's 512 bytes and no XCR0 value but the initial one exists.
//  - A guest XCR0 write (the RW slot at +0xe10, pending flag 0x20) is valid when: bit 0 is set; bit 2 needs bit 1;
//    any of bits 5-7 needs all of 0xe4; it is a subset of the mask. An invalid value is ignored: the previous one
//    stays, with no error (M). The initial value is 1.
//  - A valid value over a 512-byte area: guest XSTATE_BV &= xcr0 | 2 and XCOMP_BV = 0.
//  - The switch runs on every entry and every exit, whatever the values: entry saves the host state, sets XCR0 to
//    guest | 2, restores the guest state, sets XCR0 to guest; exit reverses it (guest | 2 to save the guest state,
//    then host). No masking against the host's XCR0 beyond the CPUID mask.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint64_t kHvXcr0Initial = 1;
constexpr uint32_t kHvXcr0CpuidMask = 0xE7;
constexpr uint64_t kXcr0X87 = 1ull << 0, kXcr0Sse = 1ull << 1, kXcr0Avx = 1ull << 2;
constexpr uint64_t kXcr0Opmask = 1ull << 5, kXcr0ZmmHi256 = 1ull << 6, kXcr0Hi16Zmm = 1ull << 7;
constexpr uint64_t kXcr0Pkru = 1ull << 9;
constexpr uint64_t kXcr0Avx512 = kXcr0Opmask | kXcr0ZmmHi256 | kXcr0Hi16Zmm;
constexpr uint32_t kHvFxsaveBytes = 512;

uint64_t hvGuestXcr0Mask(bool xsave, bool osxsave, uint32_t cpuidD0Eax);
bool hvGuestXcr0Valid(uint64_t value, uint64_t mask);
// The guest's XCR0 after a write of `requested`: requested if valid, else current.
uint64_t hvGuestXcr0Apply(uint64_t current, uint64_t requested, uint64_t mask);
// After a valid write: the XSAVE header of the guest's area (areaBytes long).
void hvGuestXsaveHeaderFix(uint64_t *xstateBv, uint64_t *xcompBv, uint64_t xcr0, uint32_t areaBytes);

// The two XCR0 values written, in order.
struct HvXcr0Switch {
	uint64_t first;    // for the XRSTOR (entry) or XSAVE (exit) of the guest's state
	uint64_t second;   // the value left in XCR0
};
HvXcr0Switch hvXcr0OnEntry(uint64_t hostXcr0, uint64_t guestXcr0);
HvXcr0Switch hvXcr0OnExit(uint64_t hostXcr0, uint64_t guestXcr0);

} // namespace RyzentoshCPUModel
