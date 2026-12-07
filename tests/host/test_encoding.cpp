// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Reference codes: the MacPro7,1 SMC dump (VirtualSMC Docs/SMCDumps/MacPro7,1.txt) has TC0P = 0x20A0 (32.625 °C)
// and TCXc = 0x24B8 (36.71875 °C); Apple's key reference lists 0x8000 / 0x8100 as -128 / -127.

#include "check.h"
#include "../../src/model/SmcEncoding.h"
#include "../../src/model/CpuIdentity.h"

using namespace RyzentoshCPUModel;

TEST(sp78_matches_real_mac_codes) {
	CHECK_EQ(encodeSp78(32625), 0x20A0);
	CHECK_EQ(encodeSp78(36719), 0x24B8);     // 36.71875 rounds to the same code
	CHECK_EQ(decodeSignedFixedMilli(0x24B8, 8), 36718);
	CHECK_EQ(decodeSignedFixedMilli(kSp78CantBeRead, 8), -128000);
	CHECK_EQ(decodeSignedFixedMilli(0x8100, 8), -127000);
}

TEST(sp78_negative_is_twos_complement) {
	CHECK_EQ(encodeSp78(-1000), 0xFF00);
	CHECK_EQ(encodeSp78(-127000), 0x8100);
}

TEST(sp78_saturates) {
	CHECK_EQ(encodeSp78(200000), 0x7FFF);
	CHECK_EQ(encodeSp78(-200000), 0x8000);
}

TEST(spa5_power_matches_real_mac_code) {
	// iMacPro1,1 dump: PCPT spa5 = 0x0690 = 52.5 W.
	CHECK_EQ(encodeSpa5(52500), 0x0690);
	CHECK_EQ(decodeSignedFixedMilli(0x0690, 5), 52500);
	CHECK_EQ(encodeSpa5(45000), 45 * 32);
	CHECK_EQ(encodeSpa5(0), 0);
	CHECK_EQ(encodeSpa5(1100000), 0x7FFF);   // 1023.97 W is the largest spa5
	CHECK_EQ(encodeSpa5(UINT64_MAX), 0x7FFF);
}

TEST(big_endian_store) {
	uint8_t b[2];
	storeBigEndian16(b, 0x24B8);
	CHECK_EQ(b[0], 0x24);
	CHECK_EQ(b[1], 0xB8);
}

TEST(cpu_identity_7900x3d) {
	// "AuthenticAMD", CPUID(1).EAX for family 19h model 61h stepping 2: ext family 0xA, ext model 6, base family 0xF,
	// base model 1.
	auto id = decodeCpuIdentity(0x68747541, 0x444D4163, 0x69746E65, 0x00A60F12);
	CHECK(id.amd);
	CHECK_EQ(id.family, 0x19u);
	CHECK_EQ(id.model, 0x61u);
	CHECK_EQ(id.stepping, 2u);
	CHECK(isZen(id));
	CHECK(isSupportedForSensors(id));
	CHECK_EQ(ccdTempOffset(id), 0x308u);
}

TEST(cpu_identity_other) {
	// GenuineIntel: not AMD, no CCD offset, not Zen.
	auto intel = decodeCpuIdentity(0x756E6547, 0x6C65746E, 0x49656E69, 0x000906EA);
	CHECK(!intel.amd);
	CHECK(!isZen(intel));
	CHECK_EQ(ccdTempOffset(intel), 0u);
	// Zen 3 Vermeer (19h model 21h): Zen, but no CCD offset listed in v0.1.
	auto zen3 = decodeCpuIdentity(0x68747541, 0x444D4163, 0x69746E65, 0x00A20F10);
	CHECK(isZen(zen3));
	CHECK_EQ(zen3.model, 0x21u);
	CHECK_EQ(ccdTempOffset(zen3), 0u);
	// Zen 1 (17h model 01h)
	auto zen1 = decodeCpuIdentity(0x68747541, 0x444D4163, 0x69746E65, 0x00800F11);
	CHECK_EQ(zen1.family, 0x17u);
	CHECK(isZen(zen1));
	CHECK(!isSupportedForSensors(zen1));   // family 17h: some parts have a Tctl offset
	CHECK(isSupportedForSensors(zen3));    // family 19h
	CHECK(!isSupportedForSensors(intel));
	// Zen 5 (1Ah): untested, not accepted.
	auto zen5 = decodeCpuIdentity(0x68747541, 0x444D4163, 0x69746E65, 0x00B40F40);
	CHECK_EQ(zen5.family, 0x1Au);
	CHECK(!isSupportedForSensors(zen5));
}
