// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The PIO notifier block of task traps 8 and 9 (hv_vm_add/remove_pio_notifier; ADR-0004 §4.3; A0 Q1; A1 RE note Q3;
// criterion 4). Pure logic, host-testable, kernel-safe. M2a (PR CPU#14): declarations and a deliberately wrong stub;
// the host tests (test_hvpio.cpp) fail until M2b.
//
// Facts (Hypervisor.framework E6A1094A builds the block, AppleHV 3D8ED9BA checks it):
//  - exactly 0x24 bytes: +0x00 u64 addr, +0x08 u64 size, +0x10 u64 value, +0x18 u32 port name, +0x1c u32 flags,
//    +0x20 u32 reserved, which must be 0;
//  - addr < 0x10000 (port I/O only); size 1, 2 or 4 unless ANY_SIZE; value fits in size bytes unless ANY_VALUE;
//    flags only ANY_VALUE 2, ANY_SIZE 4, EXIT_FULL 8;
//  - any field out of range -> HV_BAD_ARGUMENT; then xnu's hv_io_notifier_grp_add / _remove.
// amdhv 627b9f1 copies in 0x28 bytes and takes flags from +0x20, so its flags are always 0 (RE note Q5 row 7).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvPioBlockBytes = 0x24;
constexpr uint32_t kHvPioAddrLimit = 0x10000;
constexpr uint32_t kHvIonAnyValue = 2;
constexpr uint32_t kHvIonAnySize = 4;
constexpr uint32_t kHvIonExitFull = 8;

struct HvPioNotifier {
	uint64_t addr;
	uint64_t size;
	uint64_t value;
	uint32_t port;    // the client's mach port name
	uint32_t flags;
};

// `block` is what was copied in, `length` bytes (the adapter copies exactly kHvPioBlockBytes).
uint32_t hvDecodePioBlock(const uint8_t *block, uint32_t length, HvPioNotifier *out);

} // namespace RyzentoshCPUModel
