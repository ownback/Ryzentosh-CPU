// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The PIO notifier block and the kernel-resolved PIO exit (HvPio.h).

#include "HvPio.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

uint64_t get64(const uint8_t *p) {
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--)
		v = (v << 8) | p[i];
	return v;
}

uint32_t get32(const uint8_t *p) {
	uint32_t v = 0;
	for (int i = 3; i >= 0; i--)
		v = (v << 8) | p[i];
	return v;
}

} // namespace

uint32_t hvDecodePioBlock(const uint8_t *block, uint32_t length, HvPioNotifier *out) {
	if (block == nullptr || length != kHvPioBlockBytes)
		return kHvError;   // the adapter's copy-in of exactly 0x24 bytes didn't happen (a fault is HV_ERROR, RE 2)
	HvPioNotifier n;
	n.addr = get64(block + 0x00);
	n.size = get64(block + 0x08);
	n.value = get64(block + 0x10);
	n.port = get32(block + 0x18);
	n.flags = get32(block + 0x1c);
	const uint32_t reserved = get32(block + 0x20);
	if (reserved != 0 || n.addr >= kHvPioAddrLimit || (n.flags & kHvIonFlagsRefused) != 0)
		return kHvBadArgument;
	if ((n.flags & kHvIonAnySize) == 0) {   // ANY_SIZE skips both the size and the value check (RE 2 item 3)
		if (n.size != 1 && n.size != 2 && n.size != 4)
			return kHvBadArgument;
		if ((n.flags & kHvIonAnyValue) == 0 && (n.value >> (8 * n.size)) != 0)
			return kHvBadArgument;
	}
	*out = n;
	return kHvSuccess;
}

bool hvPioNotifierEligible(bool in, bool string, bool rep) { return !in && !string && !rep; }

uint64_t hvPioNotifierValue(uint64_t guestRax) { return guestRax; }

bool hvPioNotifierMatches(const HvPioNotifier &n, uint64_t port, uint64_t size, uint64_t value) {
	return n.addr == port && ((n.flags & kHvIonAnySize) != 0 || n.size == size) &&
	       ((n.flags & kHvIonAnyValue) != 0 || n.value == value);
}

bool hvPioFireResolves(uint32_t matched, uint32_t failed) { return matched != 0 && failed == 0; }

bool hvPioSendFailed(HvPioSend send, uint32_t flags) {
	switch (send) {
	case HvPioSend::Sent:
		return false;
	case HvPioSend::QueueFull:
		return (flags & kHvIonExitFull) != 0;   // without EXIT_FULL the message is dropped but counts as handled
	case HvPioSend::Error:
		return true;
	}
	return true;
}

HvSvmIo hvSvmIoDecode(uint64_t exitInfo1) {
	HvSvmIo io = {};
	io.port = static_cast<uint16_t>(exitInfo1 >> 16);
	io.size = (exitInfo1 & 0x10) != 0 ? 1 : (exitInfo1 & 0x20) != 0 ? 2 : (exitInfo1 & 0x40) != 0 ? 4 : 0;
	io.in = (exitInfo1 & 1) != 0;
	io.string = (exitInfo1 & 4) != 0;
	io.rep = (exitInfo1 & 8) != 0;
	return io;
}

} // namespace RyzentoshCPUModel
