// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// O26 (ADR-0004 §4.11, §4.13; A0b B7, B8; PR-stage RE 2 item 6): the two mitigation words with AppleHV's formula,
// and vm_create's flag bits with the disable-mitigations rule. Added in M2b.

#include "check.h"
#include "../../src/model/HvMitigations.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

constexpr uint32_t kEdx26 = 1u << 26, kEdx27 = 1u << 27, kEdx28 = 1u << 28, kEdx29 = 1u << 29;

} // namespace

TEST(hvmit_bench_reads_1_and_0x21) {
	// EDX[28] (inferred on the bench), no ARCH_CAPABILITIES: 1 / 0x21, as the M1 baseline read under AppleHV.
	const uint32_t d = hvMitigationsDetected({kEdx28, 0});
	CHECK_EQ(hvMitigationsDefault(d), 1u);
	CHECK_EQ(hvMitigationsSupported(d), 0x21u);
}

TEST(hvmit_detected_bits) {
	CHECK_EQ(hvMitigationsDetected({0, 0}), 0u);
	CHECK_EQ(hvMitigationsDetected({kEdx26, 0}), 0x0Au);
	CHECK_EQ(hvMitigationsDetected({kEdx27, 0}), 0x04u);
	// ARCH_CAPABILITIES counts only when EDX[29] says it exists.
	CHECK_EQ(hvMitigationsDetected({kEdx28, 1u << 3}), 1u);
	CHECK_EQ(hvMitigationsDetected({kEdx28 | kEdx29, 1u << 3}), 0u);   // SKIP_L1DFL_VMENTRY
	CHECK_EQ(hvMitigationsDetected({kEdx29, 1u << 1}), 0x10u);
	CHECK_EQ(hvMitigationsDetected({0, 1u << 1}), 0u);
	CHECK(!hvArchCapabilitiesPresent(kEdx28));
	CHECK(hvArchCapabilitiesPresent(kEdx29));
	const uint32_t all = hvMitigationsDetected({kEdx26 | kEdx27 | kEdx28 | kEdx29, 1u << 1});
	CHECK_EQ(all, 0x1Fu);
	CHECK_EQ(hvMitigationsDefault(all), 0x17u);    // IBRS (0x08) and no-SMT (0x20) off by default
	CHECK_EQ(hvMitigationsSupported(all), 0x3Fu);
}

TEST(hvmit_vm_create_flags) {
	const uint32_t supported = 0x21, global = 0x01;
	uint32_t out = 999;
	CHECK(hvVmMitigations(0, supported, global, false, &out) == kHvSuccess);   // bit 0 clear: the global word
	CHECK_EQ(out, global);
	// Bit 0 set: (flags >> 1) & supported & 0x2F.
	CHECK(hvVmMitigations(1 | (0x21u << 1), supported, global, false, &out) == kHvSuccess);
	CHECK_EQ(out, 0x21u);
	CHECK(hvVmMitigations(1 | (0x3Fu << 1), supported, global, false, &out) == kHvSuccess);
	CHECK_EQ(out, 0x21u);
	// Turning off the enforced A (0x01) needs the entitlement.
	out = 999;
	CHECK(hvVmMitigations(1 | (0x20u << 1), supported, global, false, &out) == kHvError);
	CHECK_EQ(out, 999u);
	CHECK(hvVmMitigations(1 | (0x20u << 1), supported, global, true, &out) == kHvSuccess);
	CHECK_EQ(out, 0x20u);
	// 0x10 (informational) is never the VM's and never needs the entitlement.
	CHECK(hvVmMitigations(1 | (0x11u << 1), 0x31, 0x11, false, &out) == kHvSuccess);
	CHECK_EQ(out, 0x01u);
}
