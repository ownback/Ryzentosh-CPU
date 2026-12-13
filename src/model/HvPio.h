// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The PIO notifier block of task traps 8 and 9 (hv_vm_add/remove_pio_notifier; ADR-0004 §4.3; A0 Q1; A1 RE note Q3;
// criterion 4; PR-stage RE 2 item 3). Pure logic, host-testable, kernel-safe.
//
// Facts (Hypervisor.framework E6A1094A builds the block, AppleHV 3D8ED9BA checks it):
//  - exactly 0x24 bytes: +0x00 u64 addr, +0x08 u64 size, +0x10 u64 value, +0x18 u32 port name, +0x1c u32 flags,
//    +0x20 u32 reserved, which must be 0;
//  - a copy-in fault -> HV_ERROR; +0x20 != 0, addr >= 0x10000 (port I/O only) or flags & 0xFFFFFFF1 (only ANY_VALUE 2,
//    ANY_SIZE 4, EXIT_FULL 8) -> HV_BAD_ARGUMENT; ANY_SIZE skips both the size and the value check; otherwise size 1,
//    2 or 4 and the value fits in size bytes unless ANY_VALUE; then xnu's hv_io_notifier_grp_add / _remove.
//  - Kernel-resolved PIO (RE 2 item 3): only a non-string, non-REP OUT is offered to the notifiers
//    (hv_io_notifier_grp_fire); an IN to a notified port always exits to user space as exit 30, as do INS/OUTS and
//    REP. The value offered is the full 64-bit guest RAX, not masked to the access size. xnu matches addr == port,
//    (ANY_SIZE or the size matches) and (ANY_VALUE or the value matches) and sends with a zero timeout: a full queue
//    fails with EXIT_FULL, else the message is dropped but counts as handled. At least one match and no failure:
//    RIP advances and the guest resumes; otherwise exit 30 to user space with RIP unchanged.
// amdhv 627b9f1 copies in 0x28 bytes and takes flags from +0x20, so its flags are always 0 (RE note Q5 row 7).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvPioBlockBytes = 0x24;
constexpr uint32_t kHvPioAddrLimit = 0x10000;
constexpr uint32_t kHvIonAnyValue = 2;
constexpr uint32_t kHvIonAnySize = 4;
constexpr uint32_t kHvIonExitFull = 8;
constexpr uint32_t kHvIonFlagsRefused = 0xFFFFFFF1u;

struct HvPioNotifier {
	uint64_t addr;
	uint64_t size;
	uint64_t value;
	uint32_t port;    // the client's mach port name
	uint32_t flags;
};

// `block` is what was copied in, `length` bytes (the adapter copies exactly kHvPioBlockBytes).
uint32_t hvDecodePioBlock(const uint8_t *block, uint32_t length, HvPioNotifier *out);

// An I/O exit is offered to the notifiers only for a non-string, non-REP OUT.
bool hvPioNotifierEligible(bool in, bool string, bool rep);
// The value offered: the full guest RAX.
uint64_t hvPioNotifierValue(uint64_t guestRax);
// xnu's match rule (hv_io_notifier_grp_fire), for the tests and hvcheck's expectations.
bool hvPioNotifierMatches(const HvPioNotifier &n, uint64_t port, uint64_t size, uint64_t value);
enum class HvPioSend : uint8_t { Sent, QueueFull, Error };
// Whether one matching entry's send counts as a failure.
bool hvPioSendFailed(HvPioSend send, uint32_t flags);
// After the matching entries were sent: resume with RIP advanced (true) or exit 30 to user space.
bool hvPioFireResolves(uint32_t matched, uint32_t failed);

// An SVM IOIO exit's EXITINFO1 (AMD APM vol. 2 §15.10.2): TYPE bit 0 (1 IN), STR bit 2, REP bit 3, SZ8/16/32 bits
// 4-6, the port in bits 31:16. size is 1, 2 or 4 (0 if no size bit is set).
struct HvSvmIo {
	uint16_t port;
	uint8_t size;
	bool in;
	bool string;
	bool rep;
};
HvSvmIo hvSvmIoDecode(uint64_t exitInfo1);

} // namespace RyzentoshCPUModel
