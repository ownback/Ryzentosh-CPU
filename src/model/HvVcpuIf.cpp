// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The vCPU interface (HvVcpuIf.h). The slot table's numbers were read from AppleHV 3D8ED9BA (vmcs_rlut, file offset
// 0x13260, 149 u16) and match amdhv memory/HvSlots.hpp @ 627b9f1 everywhere but slot 0 (PROVENANCE.md).

#include "HvVcpuIf.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint16_t kSlotField[kHvSlotCount] = {
	0x6d00, 0x4000, 0x4002, 0x401e, 0x4012, 0x400c, 0x2802, 0x2806, 0x4826, 0x2032, 0x6000, 0x6800, 0x6002, 0x6804,
	0x4004, 0x0800, 0x0802, 0x0804, 0x0806, 0x0808, 0x080a, 0x080c, 0x080e, 0x280a, 0x280c, 0x280e, 0x2810, 0x4006,
	0x4008, 0x400a, 0x4016, 0x4018, 0x401a, 0x401c, 0x4020, 0x4022, 0x4800, 0x4802, 0x4804, 0x4806, 0x4808, 0x480a,
	0x480c, 0x480e, 0x4810, 0x4812, 0x4814, 0x4816, 0x4818, 0x481a, 0x481c, 0x481e, 0x4820, 0x4822, 0x4824, 0x482a,
	0x482e, 0x6004, 0x6006, 0x6008, 0x600a, 0x600c, 0x600e, 0x6802, 0x6806, 0x6808, 0x680a, 0x680c, 0x680e, 0x6810,
	0x6812, 0x6814, 0x6816, 0x6818, 0x681a, 0x681c, 0x681e, 0x6820, 0x6822, 0x6824, 0x6826, 0x2400, 0x4400, 0x4402,
	0x4404, 0x4406, 0x4408, 0x440a, 0x440c, 0x440e, 0x6400, 0x640a, 0x2010, 0x2014, 0x202e, 0x201a, 0x0004, 0x2024,
	0x200c, 0x2000, 0x2002, 0x2004, 0x200e, 0x2012, 0x202a, 0x200a, 0x4014, 0x2008, 0x4010, 0x2006, 0x400e, 0x2018,
	0x2026, 0x2028, 0x202c, 0x0812, 0x2812, 0x2804, 0x2808, 0x2800, 0x4828, 0x6c00, 0x6c02, 0x6c04, 0x0c02, 0x0c06,
	0x0c00, 0x0c08, 0x6c06, 0x6c0c, 0x0c0a, 0x6c08, 0x2c02, 0x2c00, 0x2c04, 0x4c00, 0x6c12, 0x6c10, 0x6c0e, 0x6c16,
	0x6c14, 0x0c04, 0x0c0c, 0x6c0a, 0x0000, 0x6402, 0x6404, 0x6406, 0x6408,
};

constexpr uint64_t pageRound(uint64_t v) { return (v + 0xFFF) & ~0xFFFull; }

// B9: configurable (both halves) keeps the hardware's value (an Intel CPU that has the control: allowed-1 only);
// high half only is forced; neither is the legacy default-1 value (both halves) or 0.
constexpr uint64_t restrict(uint64_t constraint, uint32_t default1, uint32_t notImplemented) {
	const uint32_t h = static_cast<uint32_t>(constraint >> 32), l = static_cast<uint32_t>(constraint);
	const uint32_t forced = h & ~l, configurable = h & l & ~notImplemented, pinned = default1 & ~h;
	const uint32_t allowed0 = forced | pinned, allowed1 = forced | configurable | pinned;
	return static_cast<uint64_t>(allowed1) << 32 | allowed0;
}

constexpr uint64_t kPin = restrict(kHvB9Pin, kHvDefault1Pin, 0);
constexpr uint64_t kProc = restrict(kHvB9Proc, kHvDefault1Proc, kHvNotImplProc);
constexpr uint64_t kProc2 = restrict(kHvB9Proc2, 0, kHvNotImplProc2);
constexpr uint64_t kExit = restrict(kHvB9Exit, kHvDefault1Exit, kHvNotImplExit);
constexpr uint64_t kEntry = restrict(kHvB9Entry, kHvDefault1Entry, kHvNotImplEntry);

constexpr uint64_t kBasic = 1ull | 0x1000ull << 32 | 6ull << 50 | 1ull << 55;
constexpr uint64_t kMisc = kHvPreemptionTimerRate | 1u << 5;   // no HLT activity state (bit 6): HvVmcsState.h
constexpr uint64_t kEptVpid = 1u << 6 | 1u << 14;

} // namespace

HvSlotClass hvSlotClass(uint32_t slot) {
	if (slot == 0 || slot >= kHvSlotCount)
		return HvSlotClass::None;
	if (slot <= kHvSlotControlLast)
		return HvSlotClass::Control;
	if (slot <= kHvSlotGuestLast)
		return HvSlotClass::Guest;
	if (slot <= kHvSlotExitLast)
		return HvSlotClass::ExitInfo;
	return HvSlotClass::Kernel;
}

uint16_t hvSlotField(uint32_t slot) { return slot < kHvSlotCount ? kSlotField[slot] : 0; }

uint32_t hvFieldSlot(uint32_t field) {
	for (uint32_t s = 1; s < kHvSlotCount; s++)
		if (kSlotField[s] == field && field != 0)
			return s;
	return 0;
}

HvVcpuIfLayout hvVcpuIfLayout(bool xsave, uint32_t cpuidD0Ecx) {
	HvVcpuIfLayout l = {};
	l.fpSize = xsave ? (cpuidD0Ecx + 0x3Fu) & ~0x3Fu : kHvFxsaveAreaBytes;
	l.rwBytes = pageRound(kHvRwSlotsBytes + static_cast<uint64_t>(kHvVcpuMax) * l.fpSize);
	l.roPagesOffset = pageRound(kHvRoSlotsBytes + static_cast<uint64_t>(kHvVcpuMax) * l.fpSize);
	l.roBytes = l.roPagesOffset + static_cast<uint64_t>(kHvVcpuMax) * kHvRoPageBytes;
	return l;
}

uint64_t hvRwSlotOffset(uint32_t id) { return static_cast<uint64_t>(id) * kHvRwSlotBytes; }
uint64_t hvRwFpOffset(const HvVcpuIfLayout &l, uint32_t id) {
	return kHvRwSlotsBytes + static_cast<uint64_t>(id) * l.fpSize;
}
uint64_t hvRoSlotOffset(uint32_t id) { return static_cast<uint64_t>(id) * kHvRoSlotBytes; }
uint64_t hvRoFpOffset(const HvVcpuIfLayout &l, uint32_t id) {
	return kHvRoSlotsBytes + static_cast<uint64_t>(id) * l.fpSize;
}
uint64_t hvRoPageOffset(const HvVcpuIfLayout &l, uint32_t id) {
	return l.roPagesOffset + static_cast<uint64_t>(id) * kHvRoPageBytes;
}

void hvVmxCapWords(uint64_t out[kHvCapCount]) {
	out[kHvCapPin] = kPin;
	out[kHvCapProc] = kProc;
	out[kHvCapProc2] = kProc2;
	out[kHvCapEntry] = kEntry;
	out[kHvCapExit] = kExit;
	out[kHvCapBasic] = kBasic;
	out[kHvCapTruePin] = kPin;
	out[kHvCapTrueProc] = kProc;
	out[kHvCapTrueEntry] = kEntry;
	out[kHvCapTrueExit] = kExit;
	out[kHvCapMisc] = kMisc;
	out[kHvCapCr0Fixed0] = 0x20;
	out[kHvCapCr0Fixed1] = 0xFFFFFFFFull;
	out[kHvCapCr4Fixed0] = 0;
	out[kHvCapCr4Fixed1] = 0x00FFFFFFull & ~(1ull << 13);
	out[kHvCapVmcsEnum] = 0x2e << 1;
	out[kHvCapEptVpid] = kEptVpid;
}

uint64_t hvPreemptionTimerHz(uint64_t tscHz) { return tscHz >> kHvPreemptionTimerRate; }

void hvInfoBlock(uint64_t out[kHvInfoWords], const HvVcpuIfLayout &layout, const uint64_t caps[kHvCapCount],
                 uint64_t timerHz, uint64_t rwUva, uint64_t roUva, uint64_t commpageUva) {
	for (uint32_t i = 0; i < kHvInfoWords; i++)
		out[i] = 0;
	out[0x00 / 8] = kHvRwSlotsBytes;
	out[0x08 / 8] = kHvRoSlotsBytes;
	out[0x10 / 8] = layout.fpSize;
	out[0x18 / 8] = layout.roPagesOffset;
	out[0x20 / 8] = kHvRoPageBytes;
	for (uint32_t i = 0; i < kHvCapCount; i++)
		out[0x28 / 8 + i] = caps[i];
	out[0xb0 / 8] = timerHz;
	out[0x100 / 8] = rwUva;
	out[0x108 / 8] = roUva;
	out[0x110 / 8] = commpageUva;
}

uint32_t hvCapWriteAnswer(uint64_t slot, const uint64_t caps[kHvCapCount], HvCapAnswer *out) {
	if (slot == 0 || slot > kHvSlotExitLast)
		return kHvBadArgument;
	int cap = -1;
	switch (kSlotField[slot]) {
	case 0x4000:
		cap = kHvCapPin;
		break;
	case 0x4002:
		cap = kHvCapProc;
		break;
	case 0x401e:
		cap = kHvCapProc2;
		break;
	case 0x4012:
		cap = kHvCapEntry;
		break;
	case 0x400c:
		cap = kHvCapExit;
		break;
	default:
		break;
	}
	if (cap < 0) {
		*out = {0, ~0ull};
	} else {
		const uint64_t w = caps[cap];
		*out = {w & 0xFFFFFFFFull, w >> 32};
	}
	return kHvSuccess;
}

uint32_t hvReadSlotCheck(uint64_t slot) { return slot == 0 || slot > kHvSlotExitLast ? kHvBadArgument : kHvSuccess; }

bool hvControlAllowed(uint64_t cap, uint64_t value) {
	const uint64_t allowed0 = cap & 0xFFFFFFFFull, allowed1 = cap >> 32;
	return (value & allowed0) == allowed0 && (value & ~allowed1) == 0;
}

} // namespace RyzentoshCPUModel
