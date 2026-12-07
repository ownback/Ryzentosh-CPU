// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Expected values are computed by hand from the register layout in ZenThermal.h, not taken from any driver's output.

#include "check.h"
#include "../../src/model/ZenThermal.h"

using namespace RyzentoshCPUModel;

namespace {
uint32_t tctlReg(uint32_t eighthsC, bool rangeSel = false, uint32_t tjSel = 0) {
	return (eighthsC << 21) | (rangeSel ? (1u << 19) : 0) | ((tjSel & 3) << 16);
}
} // namespace

TEST(tctl_plain_reading) {
	auto r = decodeTctl(tctlReg(45 * 8));       // 45.000 °C, no range offset
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 45000);
	r = decodeTctl(tctlReg(45 * 8 + 3));        // +0.375 °C
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 45375);
}

TEST(tctl_range_select_subtracts_49) {
	auto r = decodeTctl(tctlReg((49 + 38) * 8, true));
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 38000);
}

TEST(tctl_tjsel_3_subtracts_49) {
	auto r = decodeTctl(tctlReg((49 + 60) * 8, false, 3));
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 60000);
	// TJ_SEL 1 or 2 alone doesn't apply the offset.
	r = decodeTctl(tctlReg(60 * 8, false, 1));
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 60000);
}

TEST(tctl_error_responses_are_invalid) {
	CHECK(!decodeTctl(0xFFFFFFFFu).valid);  // PCI error response
	CHECK(!decodeTctl(0).valid);            // read-as-zero
}

TEST(tctl_implausible_values_are_invalid) {
	CHECK(!decodeTctl(tctlReg(2000)).valid);          // 250 °C
	CHECK(!decodeTctl(tctlReg(0, true)).valid);       // -49 °C
	CHECK(decodeTctl(tctlReg(130 * 8)).valid);        // upper bound inclusive
	CHECK(!decodeTctl(tctlReg(130 * 8 + 1)).valid);
	auto r = decodeTctl(tctlReg((49 - 20) * 8, true)); // -20 °C, lower bound inclusive
	CHECK(r.valid);
	CHECK_EQ(r.milliC, -20000);
}

TEST(ccd_valid_reading) {
	uint32_t reg = (1u << 11) | ((49 + 52) * 8 + 4);   // 52.5 °C
	auto r = decodeCcd(reg);
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 52500);
	// Upper bits outside the 11-bit field are ignored.
	r = decodeCcd(reg | 0xABC00000u);
	CHECK(r.valid);
	CHECK_EQ(r.milliC, 52500);
}

TEST(ccd_invalid_cases) {
	CHECK(!decodeCcd(0).valid);                         // absent CCD reads zero
	CHECK(!decodeCcd((49 + 52) * 8).valid);             // valid bit clear
	CHECK(!decodeCcd(0xFFFFFFFFu).valid);               // error response has the valid bit set but is rejected
	CHECK(!decodeCcd((1u << 11) | 0).valid);            // -49 °C: implausible
}

TEST(ccd_addresses_zen4) {
	CHECK_EQ(ccdTempAddress(kSmnCcdOffsetZen4, 0), 0x00059B08u);
	CHECK_EQ(ccdTempAddress(kSmnCcdOffsetZen4, 1), 0x00059B0Cu);
}
