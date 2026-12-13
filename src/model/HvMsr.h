// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The MSR traps and the MSR permission map (ADR-0004 §4.3, §4.10; A0 Q1, Q5; A1 RE note Q4; addendum O16;
// criterion 4). Pure logic, host-testable, kernel-safe. M2a (PR CPU#14): declarations and deliberately wrong stubs;
// the host tests (test_hvmsr.cpp) fail until M2b.
//
// Facts:
//  - Thread traps 3 and 4 (managed MSR on/off) take the framework's MSR index (msr_addr_to_id(msr) >> 16), not the MSR
//    number; AppleHV accepts an index <= 0x99. Thread trap 10 (set_msr_access) takes (flags << 32) | index, with
//    READ (1) and WRITE (2) separate bits. hv_vcpu_enable_native_msr(msr, true) is thread trap 3, then thread trap 10
//    with flags 3; false is thread trap 4 (RE note Q4).
//  - The index -> MSR table is AppleHV's msr_rlut order (A0 Q5), numbers only (PROVENANCE.md). Indices 1..6 are
//    STAR, LSTAR, CSTAR, SFMASK, KERNEL_GS_BASE, TSC_AUX (A0 Q5, agreeing with amdhv's re-derived table). The order
//    of the entries after 0xda0 (TSC, SYSENTER_CS/ESP/EIP, FS/GS base, DEBUGCTL, 0x10a, 0x49, 0x10b) is A0's listing
//    order, not yet confirmed index by index: the tests check only that each has an index and maps back.
//  - VZ makes exactly these native (O16): 0xc0000081-84, 0xc0000100-102, 0x174-176 and 0x10.
//  - MSRPM (AMD APM vol. 2 §15.11): 8 KiB, two bits per MSR (read intercept, then write intercept) in three 2 KiB
//    ranges: 0000_0000-0000_1FFF at 0x000, C000_0000-C000_1FFF at 0x800, C001_0000-C001_1FFF at 0x1000.
//  - SVM applies TSC_OFFSET to reads only, so a guest WRMSR to the TSC that isn't intercepted would write the host's
//    TSC: a TSC write stays intercepted even when the client makes the TSC native (host safety). EFER is always
//    intercepted (the VMCB holds the guest's).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvMsrIndexMax = 0x99;
constexpr uint32_t kHvMsrAccessRead = 1;
constexpr uint32_t kHvMsrAccessWrite = 2;
constexpr uint32_t kHvMsrpmBytes = 0x2000;

constexpr uint32_t kMsrTsc = 0x10;
constexpr uint32_t kMsrSysenterCs = 0x174, kMsrSysenterEsp = 0x175, kMsrSysenterEip = 0x176;
constexpr uint32_t kMsrEfer = 0xC0000080u;
constexpr uint32_t kMsrStar = 0xC0000081u, kMsrLstar = 0xC0000082u, kMsrCstar = 0xC0000083u;
constexpr uint32_t kMsrSfmask = 0xC0000084u;
constexpr uint32_t kMsrFsBase = 0xC0000100u, kMsrGsBase = 0xC0000101u, kMsrKernelGsBase = 0xC0000102u;
constexpr uint32_t kMsrTscAux = 0xC0000103u;

// The framework's index -> MSR number; 0 for an index without one or above kHvMsrIndexMax.
uint32_t hvMsrNumber(uint32_t index);
// MSR number -> the framework's index; false if it has none.
bool hvMsrIndexOf(uint32_t msr, uint32_t *index);

// Thread traps 3 and 4: kHvSuccess and *index, or a refusal for an index above 0x99 (code not recorded, O25 style).
uint32_t hvDecodeManagedMsr(uint64_t arg, uint32_t *index);

struct HvMsrAccess {
	uint32_t index;
	bool read;    // READ: guest RDMSR passes through
	bool write;   // WRITE: guest WRMSR passes through
};
// Thread trap 10.
uint32_t hvDecodeMsrAccess(uint64_t arg, HvMsrAccess *out);

// The MSRPM byte and the read-intercept bit of `msr` (the write-intercept bit is *bit + 1); false outside the ranges.
bool hvMsrpmBit(uint32_t msr, uint32_t *byteOffset, uint32_t *bit);

// What the backend applies for a client's pass-through request (host safety above).
struct HvMsrPassthrough {
	bool readNative;
	bool writeNative;
};
HvMsrPassthrough hvMsrPassthrough(uint32_t msr, bool wantRead, bool wantWrite);

// Applies hvMsrPassthrough to an MSRPM (a set bit intercepts). False if the MSR is outside the map.
bool hvMsrpmApply(uint8_t *msrpm, uint32_t msr, bool wantRead, bool wantWrite);

} // namespace RyzentoshCPUModel
