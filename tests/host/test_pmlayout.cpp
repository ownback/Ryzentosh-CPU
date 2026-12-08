// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H3 (ADR-0002 §8): the dispatch-table audit. Exactly the five fields of §5.4 are set; the struct sizes and offsets
// match the 25G241 DWARF (static_asserts in PmLayout.h against the generated KernelPins25G241.h); the x86_lcpu fields
// MachineIdle reads through GetLCPU are the ones setPop writes (§5.3 step 5). Plus the generated pins themselves.

#include <cstring>

#include "check.h"
#include "../../src/model/PmLayout.h"

using namespace RyzentoshCPUModel;

namespace {
uint64_t fakeIdle(uint64_t) { return 0; }
void fakeSetBus(uint64_t) {}
uint64_t fakeGetBus() { return 1; }
void fakeSetInt(uint64_t) {}
uint64_t fakeGetInt() { return 2; }

constexpr PmDispatchTable kTable = makeDispatchTable(fakeIdle, fakeSetBus, fakeGetBus, fakeSetInt, fakeGetInt);

uintptr_t slotAt(const PmDispatchTable &t, uint32_t offset) {
	uintptr_t v;
	std::memcpy(&v, reinterpret_cast<const uint8_t *>(&t) + offset, sizeof v);
	return v;
}
} // namespace

TEST(pmlayout_exactly_five_slots) {
	static_assert(sizeof(PmDispatchTable) == 0xe8, "pmDispatch_t is 0xe8 bytes on 25G241");
	static_assert(sizeof(PmCallbacks) == 0xd8, "pmCallBacks_t is 0xd8 bytes on 25G241");
	uint32_t set = 0;
	for (uint32_t off = 0; off < sizeof(PmDispatchTable); off += sizeof(void *))
		if (slotAt(kTable, off) != 0)
			set++;
	CHECK_EQ(set, 5u);
	CHECK(slotAt(kTable, 0x10) == reinterpret_cast<uintptr_t>(&fakeIdle));
	CHECK(slotAt(kTable, 0x58) == reinterpret_cast<uintptr_t>(&fakeSetBus));
	CHECK(slotAt(kTable, 0x60) == reinterpret_cast<uintptr_t>(&fakeGetBus));
	CHECK(slotAt(kTable, 0x68) == reinterpret_cast<uintptr_t>(&fakeSetInt));
	CHECK(slotAt(kTable, 0x70) == reinterpret_cast<uintptr_t>(&fakeGetInt));
	CHECK(slotAt(kTable, 0x40) == 0);   // pmCPUControl stays NULL: the kernel returns -1 as today
	CHECK(slotAt(kTable, 0x98) == 0);   // exitHaltToOff stays NULL: KERN_SUCCESS before sleep
	CHECK(kTable.getMaxBusDelay() == 1);
	CHECK(kTable.getMaxIntDelay() == 2);
}

TEST(pmlayout_identities) {
	CHECK_EQ(kPmDispatchVersion, 102u);
	CHECK_EQ(kCpuDataLcpu + kLcpuRtcPop, 0x15f0u);
	CHECK_EQ(kCpuDataLcpu + kLcpuRtcDeadline, 0x15f8u);
	CHECK_EQ(kSetPopRtcPopDisp, 0x15f0u);
	CHECK_EQ(kSetPopRtcDeadlineDisp, 0x15f8u);
	CHECK_EQ(kGetLcpuDisp, 0x1590u);
	CHECK_EQ(offsetof(PmCallbacks, getLcpu), 0x18u);
	CHECK_EQ(offsetof(PmCallbacks, getMyLcpu), 0x38u);
	CHECK_EQ(offsetof(PmCallbacks, initComplete), 0x10u);
	CHECK_EQ(offsetof(PmCallbacks, setRtcPop), 0x00u);
}

TEST(pmlayout_lcpu_readers) {
	alignas(8) uint8_t lcpu[kLcpuSize];
	std::memset(lcpu, 0xee, sizeof lcpu);
	const uint32_t cpu = 17;
	const uint64_t pop = 0x0123456789abcdefull;
	std::memcpy(lcpu + 0x44, &cpu, sizeof cpu);
	std::memcpy(lcpu + 0x60, &pop, sizeof pop);
	uintptr_t at = reinterpret_cast<uintptr_t>(lcpu);
	CHECK_EQ(lcpuCpuNum(at), 17u);
	CHECK(lcpuRtcPop(at) == pop);
	const uint64_t none = 0;
	std::memcpy(lcpu + 0x60, &none, sizeof none);
	CHECK(lcpuRtcPop(at) == 0);   // no timer armed
	CHECK_EQ(kLcpuSize, 0x98u);
}

TEST(pmlayout_generated_pins) {
	const ShapePin *pins[] = {&kPinPmKextRegister, &kPinPmCPUControl, &kPinSetPop, &kPinPmGetLogicalCPU,
	                          &kPinPmInitComplete};
	const uint32_t lengths[] = {493, 35, 108, 34, 57};   // DWARF extents (ADR-0002 §5.3 steps 1 and 5)
	for (uint32_t i = 0; i < 5; i++) {
		CHECK(pinWellFormed(*pins[i]));
		CHECK_EQ(pins[i]->length, lengths[i]);
	}
	CHECK_EQ(kPinPmCPUControl.maskCount, 1u);
	const ShapeMask &dispatch = kPinPmCPUControl.masks[kPmCPUControlDispatchMask];
	CHECK(dispatch.kind == ShapeMaskKind::RipDisp32);
	CHECK_EQ(dispatch.offset, 7u);
	CHECK_EQ(dispatch.nextIp, 11u);
	CHECK_EQ(kPmInitCompleteDispatchMask, 0u);
	CHECK_EQ(kPmInitCompleteInitDoneMask, kPinPmInitComplete.maskCount - 1);
	CHECK(kPinPmInitComplete.masks[kPmInitCompleteDispatchMask].kind == ShapeMaskKind::RipDisp32);
	CHECK(kPinPmInitComplete.masks[kPmInitCompleteInitDoneMask].kind == ShapeMaskKind::RipDisp32);
	CHECK(std::strlen(kPinnedKernelUuid) == 36);
}
