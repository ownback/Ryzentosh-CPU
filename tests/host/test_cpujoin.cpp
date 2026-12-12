// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H4 (ADR-0002 §8): the CPU-set check (§5.3 step 3) and the per-CPU _CST source (§5.2 step 3), over a model of the
// bench's nubs (§3.5):
//  - providers PR00-PR0B (nub index 0-11) are the even CPUs, PR0C-PR17 (12-23) the odd ones;
//  - processor-number = processor-id (the MADT UID); processor-lapic = number below 12, number + 4 from 12 on;
//  - ACPI0007 devices C000-C017 (device index 0-23), Integer _UID = index, each with a _CST.
// Devices are named by index: their names are hex, so UID 12 is C00C.

#include <cstring>

#include "check.h"
#include "../../src/model/CpuJoin.h"

using namespace RyzentoshCPUModel;

namespace {
constexpr uint32_t kBenchCpus = 24;

uint32_t benchLapic(uint32_t n) { return n < 12 ? n : n + 4; }

struct Bench {
	CpuNub nubs[kBenchCpus];
	AcpiProcDevice devices[kBenchCpus];
	uint32_t apicIdOf[kBenchCpus];
	uint32_t nubOfCpu[kMaxCpus];
};

// Static, so the tests' frames stay small; slot 1 and 2 serve tests that need a second or third bench.
Bench &bench(uint32_t slot = 0) {
	static Bench slots[3];
	Bench &b = slots[slot];
	std::memset(&b, 0, sizeof b);
	for (uint32_t i = 0; i < kBenchCpus; i++) {
		uint32_t n = i < 12 ? 2 * i : 2 * (i - 12) + 1;
		b.nubs[i] = {true, n, n, benchLapic(n), false};
		b.devices[i] = {true, i, true};
		b.apicIdOf[i] = benchLapic(i);
	}
	return b;
}

CpuSetCheck checkSet(Bench &b, uint32_t nubCount = kBenchCpus, uint32_t realNcpus = kBenchCpus) {
	return checkCpuSet(b.nubs, nubCount, realNcpus, b.apicIdOf, b.nubOfCpu);
}

CstChoice cstOf(const Bench &b, uint32_t cpu, uint32_t deviceCount = kBenchCpus) {
	return chooseCstSource(b.nubs[b.nubOfCpu[cpu]], b.devices, deviceCount);
}
} // namespace

TEST(cpujoin_bench_set_ok) {
	Bench &b = bench();
	CpuSetCheck r = checkSet(b);
	CHECK(r.failure == CpuSetFailure::None);
	CHECK_EQ(r.nub, kNoIndex);
	CHECK_EQ(b.nubOfCpu[0], 0u);    // PR00
	CHECK_EQ(b.nubOfCpu[2], 1u);    // PR01
	CHECK_EQ(b.nubOfCpu[1], 12u);   // PR0C
	CHECK_EQ(b.nubOfCpu[12], 6u);   // PR06, APIC 16
	CHECK_EQ(b.nubOfCpu[22], 11u);  // PR0B, APIC 26
	CHECK_EQ(b.nubOfCpu[13], 18u);  // PR12, APIC 17
	CHECK_EQ(b.nubOfCpu[23], 23u);  // PR17, APIC 27
	for (uint32_t n = 0; n < kBenchCpus; n++)
		CHECK_EQ(b.nubs[b.nubOfCpu[n]].number, n);
	for (uint32_t n = kBenchCpus; n < kMaxCpus; n++)
		CHECK_EQ(b.nubOfCpu[n], kNoIndex);
}

TEST(cpujoin_bench_devices_by_uid) {
	Bench &b = bench();
	CHECK(checkSet(b).failure == CpuSetFailure::None);
	CstChoice c2 = cstOf(b, 2);   // PR01, processor-id 2 -> C002, not C001
	CHECK(c2.source == CstSource::Device);
	CHECK(c2.reason == CstHaltReason::None);
	CHECK_EQ(c2.device, 2u);
	CHECK_EQ(c2.matches, 1u);
	CstChoice c1 = cstOf(b, 1);   // PR0C -> C001
	CHECK(c1.source == CstSource::Device);
	CHECK_EQ(c1.device, 1u);
	CstChoice c12 = cstOf(b, 12);   // PR06, APIC 16 -> C00C
	CHECK(c12.source == CstSource::Device);
	CHECK_EQ(c12.device, 12u);
	for (uint32_t n = 0; n < kBenchCpus; n++) {
		CstChoice c = cstOf(b, n);
		CHECK(c.source == CstSource::Device);
		CHECK_EQ(c.device, n);
	}
}

TEST(cpujoin_provider_cst_wins) {
	Bench &b = bench();
	b.nubs[1].hasOwnCst = true;   // PR01
	CHECK(checkSet(b).failure == CpuSetFailure::None);
	CstChoice c = cstOf(b, 2);
	CHECK(c.source == CstSource::Provider);
	CHECK(c.reason == CstHaltReason::None);
	CHECK_EQ(c.device, kNoIndex);
	// Even with no device list at all.
	CHECK(chooseCstSource(b.nubs[1], nullptr, 0).source == CstSource::Provider);
	// Its neighbours still use their devices.
	CHECK(cstOf(b, 0).source == CstSource::Device);
	CHECK(cstOf(b, 4).source == CstSource::Device);
}

TEST(cpujoin_no_device_is_halt) {
	Bench &b = bench();
	CHECK(checkSet(b).failure == CpuSetFailure::None);
	b.devices[5].uid = 99;
	CstChoice c = cstOf(b, 5);
	CHECK(c.source == CstSource::Halt);
	CHECK(c.reason == CstHaltReason::NoDevice);
	CHECK_EQ(c.matches, 0u);
	CHECK_EQ(c.device, kNoIndex);
	CstChoice none = chooseCstSource(b.nubs[0], b.devices, 0);
	CHECK(none.source == CstSource::Halt);
	CHECK(none.reason == CstHaltReason::NoDevice);
}

TEST(cpujoin_two_devices_is_ambiguous) {
	Bench &b = bench();
	CHECK(checkSet(b).failure == CpuSetFailure::None);
	b.devices[7].uid = 3;   // two devices with _UID 3
	CstChoice c = cstOf(b, 3);
	CHECK(c.source == CstSource::Halt);
	CHECK(c.reason == CstHaltReason::Ambiguous);
	CHECK_EQ(c.matches, 2u);
	CHECK_EQ(c.device, kNoIndex);
	CHECK(cstOf(b, 7).reason == CstHaltReason::NoDevice);   // nothing has _UID 7 any more
}

TEST(cpujoin_non_integer_uid_never_matches) {
	Bench &b = bench();
	CHECK(checkSet(b).failure == CpuSetFailure::None);
	b.devices[9].uidIsInteger = false;   // uid still holds 9
	CstChoice c = cstOf(b, 9);
	CHECK(c.source == CstSource::Halt);
	CHECK(c.reason == CstHaltReason::NoDevice);
	// A non-Integer twin doesn't make an Integer match ambiguous.
	b.devices[10].uidIsInteger = false;
	b.devices[10].uid = 4;
	CstChoice c4 = cstOf(b, 4);
	CHECK(c4.source == CstSource::Device);
	CHECK_EQ(c4.device, 4u);
}

TEST(cpujoin_matched_device_without_cst) {
	Bench &b = bench();
	CHECK(checkSet(b).failure == CpuSetFailure::None);
	b.devices[6].hasCst = false;
	CstChoice c = cstOf(b, 6);
	CHECK(c.source == CstSource::Halt);
	CHECK(c.reason == CstHaltReason::DeviceHasNoCst);
	CHECK_EQ(c.device, 6u);
	CHECK_EQ(c.matches, 1u);
}

TEST(cpujoin_device_list_invalid) {
	Bench &b = bench();
	CHECK(chooseCstSource(b.nubs[0], nullptr, 3).reason == CstHaltReason::DeviceListInvalid);
	static AcpiProcDevice many[kMaxAcpiProcDevices + 1];
	CHECK(chooseCstSource(b.nubs[0], many, kMaxAcpiProcDevices + 1).reason == CstHaltReason::DeviceListInvalid);
	many[kMaxAcpiProcDevices - 1] = {true, 0, true};
	CstChoice c = chooseCstSource(b.nubs[0], many, kMaxAcpiProcDevices);
	CHECK(c.source == CstSource::Device);
	CHECK_EQ(c.device, kMaxAcpiProcDevices - 1);
}

TEST(cpujoin_set_gap_and_count) {
	Bench &b = bench();
	// A gap: one CPU's nub is missing.
	b.nubs[5] = b.nubs[23];
	CpuSetCheck r = checkSet(b, kBenchCpus - 1);
	CHECK(r.failure == CpuSetFailure::Count);
	CHECK_EQ(r.nub, kNoIndex);
	// One nub too many.
	Bench &extra = bench(1);
	r = checkSet(extra, kBenchCpus, kBenchCpus - 1);
	CHECK(r.failure == CpuSetFailure::Count);
	// real_ncpus out of the supported range.
	Bench &z = bench(2);
	CHECK(checkSet(z, 0, 0).failure == CpuSetFailure::Count);
	CHECK(checkCpuSet(z.nubs, kMaxCpus + 1, kMaxCpus + 1, z.apicIdOf, z.nubOfCpu).failure == CpuSetFailure::Count);
	CHECK(checkCpuSet(nullptr, kBenchCpus, kBenchCpus, z.apicIdOf, z.nubOfCpu).failure == CpuSetFailure::Count);
	CHECK(checkCpuSet(z.nubs, kBenchCpus, kBenchCpus, nullptr, z.nubOfCpu).failure == CpuSetFailure::Count);
}

TEST(cpujoin_set_duplicate) {
	Bench &b = bench();
	b.nubs[13] = b.nubs[12];   // PR0D claims CPU 1 too, CPU 3 has no nub
	CpuSetCheck r = checkSet(b);
	CHECK(r.failure == CpuSetFailure::Duplicate);
	CHECK_EQ(r.nub, 13u);
}

TEST(cpujoin_set_out_of_range) {
	Bench &b = bench();
	b.nubs[20].number = kBenchCpus;   // a gap at 17, plus 24
	CpuSetCheck r = checkSet(b);
	CHECK(r.failure == CpuSetFailure::OutOfRange);
	CHECK_EQ(r.nub, 20u);
	Bench &h = bench(1);
	h.nubs[3].number = UINT32_MAX;
	CHECK(checkSet(h).failure == CpuSetFailure::OutOfRange);
}

TEST(cpujoin_set_apic_mismatch) {
	Bench &b = bench();
	b.nubs[6].lapic = 12;   // PR06 is CPU 12, whose APIC ID is 16
	CpuSetCheck r = checkSet(b);
	CHECK(r.failure == CpuSetFailure::ApicMismatch);
	CHECK_EQ(r.nub, 6u);
	// The kernel's view changes instead.
	Bench &k = bench(1);
	k.apicIdOf[1] = 3;
	r = checkSet(k);
	CHECK(r.failure == CpuSetFailure::ApicMismatch);
	CHECK_EQ(r.nub, 12u);   // PR0C
}

TEST(cpujoin_set_missing_properties) {
	Bench &b = bench();
	b.nubs[17].propsOk = false;
	CpuSetCheck r = checkSet(b);
	CHECK(r.failure == CpuSetFailure::MissingProperties);
	CHECK_EQ(r.nub, 17u);
}
