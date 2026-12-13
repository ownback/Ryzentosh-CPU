// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// hv_vm_map's argument checks (task trap 4), in AppleHV's order (ADR-0004 §4.3; PR-stage RE item 3, table a-g; O21;
// criterion 4). Pure logic, host-testable, kernel-safe. M2a (PR CPU#14): declarations and a deliberately wrong stub;
// the host tests (test_hvmap.cpp) fail until M2b.
//
// The order (the framework checks nothing and traps at once):
//  a. no VM, or the VM is inactive                                 -> HV_NO_DEVICE (hvCheckTrap for a NULL target)
//  b. the 0x28-byte {u64 space; u64 uva; u64 gpa; u64 size; u64 flags} copyin faults -> HV_ERROR (not HV_FAULT)
//  c. space id >= 64 or not allocated                              -> HV_BAD_ARGUMENT
//  d. uva + size overflows; gpa + size > 2^48 or wraps; uva + size > 2^47 -> HV_BAD_ARGUMENT. On the raw values; a
//     sum equal to the limit is allowed; the limits are fixed, not the CPU's address widths.
//  e. HV_MEMORY_UEXEC (8) without MBE                              -> HV_BAD_ARGUMENT
//  f. the remap (HvGuestMem.h hvMemMap): size 0 -> HV_ERROR. No alignment error exists: an unaligned gpa is rounded
//     down to its page; an unaligned uva is rounded down and the size rounded up to cover [uva, uva + size).
//     A gpa range already mapped -> HV_ERROR (M), and a failed remap -> HV_ERROR.
//  g. the protection (HvGuestMem.h) fails -> HV_ERROR, and step f's binding stays.
// Unknown flag bits are ignored. MBE: on AMD the backend reports it as the capability word says (a parameter here).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvMapItemBytes = 0x28;
constexpr uint64_t kHvGpaLimit = 1ull << 48;
constexpr uint64_t kHvUvaLimit = 1ull << 47;
constexpr uint64_t kHvPageBytes = 0x1000;
constexpr uint64_t kHvMemRead = 1, kHvMemWrite = 2, kHvMemExec = 4, kHvMemUexec = 8;

struct HvMapItem {
	uint64_t space;
	uint64_t uva;
	uint64_t gpa;
	uint64_t size;
	uint64_t flags;
};

struct HvMapFacts {
	bool vmActive;
	bool copyinOk;
	uint64_t spaceFreeMask;   // HvLimits.h: kHvSpaceFreeInit when only space 0 exists
	bool mbe;
};

// result kHvSuccess: map [gpa, gpa + size) to [uva, uva + size) with prot (R/W/X/UEXEC bits of flags), all rounded.
struct HvMapPlan {
	uint32_t result;
	uint64_t space;
	uint64_t uva;
	uint64_t gpa;
	uint64_t size;
	uint64_t prot;
};

// Steps a-e, then step f's size-0 answer and rounding.
HvMapPlan hvPlanMap(const HvMapItem &item, const HvMapFacts &facts);

} // namespace RyzentoshCPUModel
