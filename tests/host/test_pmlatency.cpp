// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H3 (ADR-0002 §8), the latency half: the four setters and getters and MachineIdle's limit (§5.6, §12 item 7). One
// atomic store or load each; the setters store what IOService passes (a uint32_t ns, zero-extended), the getters
// return it, and only the reader normalizes 0xFFFFFFFF and DELAY_UNSET to "none".

#include <cstring>

#include "check.h"
#include "../../src/model/PmLatency.h"
#include "../../src/model/PmLayout.h"

using namespace RyzentoshCPUModel;

namespace {
PmLatencyLimits gLimits;   // as in the kext: one global line, written only by the setters

void setBus(uint64_t ns) { latencySetBus(gLimits, ns); }
uint64_t getBus() { return latencyGetBus(gLimits); }
void setInt(uint64_t ns) { latencySetInt(gLimits, ns); }
uint64_t getInt() { return latencyGetInt(gLimits); }
uint64_t idle(uint64_t) { return 0; }

constexpr PmDispatchTable kTable = makeDispatchTable(idle, setBus, getBus, setInt, getInt);

// The kernel's view of a 32-bit value from IOService.
uint64_t zext(uint32_t ns) { return ns; }
} // namespace

TEST(latency_initial_none) {
	std::memset(&gLimits, 0x5a, sizeof gLimits);
	latencyInit(gLimits);
	CHECK(kTable.getMaxBusDelay() == kDelayUnset);
	CHECK(kTable.getMaxIntDelay() == kDelayUnset);
	CHECK(latencyLimitNs(gLimits) == kLimitNone);
	// What ml_get_maxbusdelay makes of it (it truncates to 32 bits): "no restriction".
	CHECK(static_cast<uint32_t>(kTable.getMaxBusDelay()) == 0xFFFFFFFFu);
}

TEST(latency_store_and_return_as_given) {
	latencyInit(gLimits);
	kTable.setMaxBusDelay(zext(100000));   // AppleUSBXHCIPCI-style bus-stall limit, 100 µs
	CHECK(kTable.getMaxBusDelay() == 100000);
	CHECK(kTable.getMaxIntDelay() == kDelayUnset);
	CHECK(latencyLimitNs(gLimits) == 100000);
	kTable.setMaxIntDelay(zext(30000));
	CHECK(kTable.getMaxIntDelay() == 30000);
	CHECK(latencyLimitNs(gLimits) == 30000);   // the minimum of the two
	kTable.setMaxIntDelay(zext(500000));
	CHECK(latencyLimitNs(gLimits) == 100000);
	// A limit of 0 is a value, not "none".
	kTable.setMaxBusDelay(0);
	CHECK(kTable.getMaxBusDelay() == 0);
	CHECK(latencyLimitNs(gLimits) == 0);
}

TEST(latency_ffffffff_means_none_but_is_returned) {
	latencyInit(gLimits);
	kTable.setMaxBusDelay(zext(0xFFFFFFFFu));   // IOService's "no restriction"
	CHECK(kTable.getMaxBusDelay() == 0xFFFFFFFFu);   // returned as stored, not as UINT64_MAX
	CHECK(latencyLimitNs(gLimits) == kLimitNone);
	kTable.setMaxIntDelay(zext(0xFFFFFFFFu));
	CHECK(kTable.getMaxIntDelay() == 0xFFFFFFFFu);
	CHECK(latencyLimitNs(gLimits) == kLimitNone);
	// One side none, the other a value: the value.
	kTable.setMaxIntDelay(zext(350000));
	CHECK(latencyLimitNs(gLimits) == 350000);
}

TEST(latency_delay_unset_means_none) {
	latencyInit(gLimits);
	kTable.setMaxBusDelay(20000);
	kTable.setMaxBusDelay(kDelayUnset);   // never passed by the kernel, but still none
	CHECK(kTable.getMaxBusDelay() == kDelayUnset);
	CHECK(latencyLimitNs(gLimits) == kLimitNone);
	kTable.setMaxIntDelay(kDelayUnset);
	CHECK(latencyLimitNs(gLimits) == kLimitNone);
}

TEST(latency_last_writer_wins) {
	// The replay at IF=0 and an IOService call can overlap; each is one store, so the result is one of the two values,
	// never a mix (xnu's last-writer race is inherited, §12 item 7).
	latencyInit(gLimits);
	kTable.setMaxBusDelay(zext(200000));   // IOService
	kTable.setMaxBusDelay(zext(50000));    // the replay of an early value
	CHECK(kTable.getMaxBusDelay() == 50000);
	CHECK(latencyLimitNs(gLimits) == 50000);
	static_assert(sizeof(PmLatencyLimits) == 16, "two limits, one line");
	static_assert(__atomic_always_lock_free(sizeof gLimits.busNs, &gLimits.busNs), "one lock-free access each");
	CHECK(reinterpret_cast<uintptr_t>(&gLimits.busNs) % 8 == 0);
	CHECK(reinterpret_cast<uintptr_t>(&gLimits.intNs) % 8 == 0);
}

TEST(latency_dispatch_offsets) {
	// The four fields the kernel calls (docs/LLMs/re/B1-pm-interfaces.md §3).
	CHECK_EQ(offsetof(PmDispatchTable, setMaxBusDelay), 0x58u);
	CHECK_EQ(offsetof(PmDispatchTable, getMaxBusDelay), 0x60u);
	CHECK_EQ(offsetof(PmDispatchTable, setMaxIntDelay), 0x68u);
	CHECK_EQ(offsetof(PmDispatchTable, getMaxIntDelay), 0x70u);
	CHECK_EQ(offsetof(PmDispatchTable, machineIdle), 0x10u);
	// Every other pointer-sized slot is NULL.
	const uint32_t set[5] = {0x10, 0x58, 0x60, 0x68, 0x70};
	uint32_t nulls = 0;
	for (uint32_t off = 0; off < sizeof(PmDispatchTable); off += sizeof(void *)) {
		bool isSet = false;
		for (uint32_t s : set)
			isSet = isSet || s == off;
		uintptr_t v;
		std::memcpy(&v, reinterpret_cast<const uint8_t *>(&kTable) + off, sizeof v);
		if (isSet)
			CHECK(v != 0);
		else if (v == 0)
			nulls++;
	}
	CHECK_EQ(nulls, 24u);
}
