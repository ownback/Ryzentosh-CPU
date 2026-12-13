// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2b item 2d4: the guest's page walk for the bytes at RIP (VMCALL decoded from #UD, ruling 3; src/model/HvGuestWalk.h).
// Written before the code.

#include "check.h"
#include "../../src/model/HvGuestWalk.h"

#include <cstring>

using namespace RyzentoshCPUModel;

namespace {

// 64 KiB of guest physical memory at GPA 0.
constexpr uint32_t kMemBytes = 0x10000;
uint8_t gMem[kMemBytes];
uint32_t gReads;

bool rd(void *, uint64_t gpa, uint64_t *out) {
	gReads++;
	if (gpa + 8 > kMemBytes)
		return false;
	std::memcpy(out, gMem + gpa, 8);
	return true;
}

void put64(uint64_t gpa, uint64_t v) { std::memcpy(gMem + gpa, &v, 8); }
void put32(uint64_t gpa, uint32_t v) { std::memcpy(gMem + gpa, &v, 4); }

void reset() {
	std::memset(gMem, 0, sizeof gMem);
	gReads = 0;
}

constexpr uint64_t kPg = 1ull << 31, kPe = 1, kPae = 1ull << 5, kPse = 1ull << 4, kLma = 1ull << 10;
constexpr uint64_t kLme = 1ull << 8;

} // namespace

TEST(hvwalk_no_paging_is_identity) {
	reset();
	uint64_t gpa = 0;
	CHECK(hvGuestLinearToGpa({kPe, 0, 0, 0}, 0x1234567890ull, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x34567890ull);   // 32 bits outside long mode
	CHECK_EQ(gReads, 0u);
}

TEST(hvwalk_four_level_4k_and_2m) {
	reset();
	// CR3 0x1000 -> PML4[0] 0x2000 -> PDPT[0] 0x3000 -> PD[0] 0x4000 (PT), PD[1] a 2 MiB page at 0x200000.
	put64(0x1000, 0x2000 | 3);
	put64(0x2000, 0x3000 | 3);
	put64(0x3000, 0x4000 | 3);
	put64(0x3008, 0x200000 | 0x83);
	put64(0x4000 + 5 * 8, 0x7000 | 3);   // linear 0x5000 -> 0x7000
	const HvWalkRegs r = {kPg | kPe, 0x1000, kPae, kLme | kLma};
	uint64_t gpa = 0;
	CHECK(hvGuestLinearToGpa(r, 0x5123, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x7123u);
	CHECK(hvGuestLinearToGpa(r, 0x212345, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x212345u);
	CHECK(!hvGuestLinearToGpa(r, 0x6000, nullptr, rd, &gpa));   // PT entry 6 not present
}

TEST(hvwalk_one_gib_page_and_la57) {
	reset();
	put64(0x1000, 0x2000 | 3);
	put64(0x2000 + 1 * 8, 0x40000000ull | 0x83);   // PDPT[1]: 1 GiB at 1 GiB
	uint64_t gpa = 0;
	CHECK(hvGuestLinearToGpa({kPg | kPe, 0x1000, kPae, kLma}, 0x40001234ull, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x40001234ull);
	// LA57: one more level on top (PML5 at 0x8000 -> the same PML4).
	put64(0x8000, 0x1000 | 3);
	CHECK(hvGuestLinearToGpa({kPg | kPe, 0x8000, kPae | (1ull << 12), kLma}, 0x40001234ull, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x40001234ull);
}

TEST(hvwalk_pae_three_levels) {
	reset();
	// CR3 0x1020 (32-byte aligned): PDPTE[3] -> PD 0x3000; PD[0x1ff] -> PT 0x4000; PT[0x1ff] -> 0x9000.
	put64(0x1020 + 3 * 8, 0x3000 | 1);
	put64(0x3000 + 0x1ff * 8, 0x4000 | 3);
	put64(0x4000 + 0x1ff * 8, 0x9000 | 3);
	uint64_t gpa = 0;
	CHECK(hvGuestLinearToGpa({kPg | kPe, 0x1020, kPae, 0}, 0xFFFFFABCull, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x9ABCu);
}

TEST(hvwalk_32bit_paging_4k_and_4m) {
	reset();
	// CR3 0x1000: PDE[0] -> PT 0x2000, PDE[1] a 4 MiB page (with PSE) at 0x800000.
	put32(0x1000, 0x2000 | 3);
	put32(0x1004, 0x800000 | 0x83);
	put32(0x2000 + 3 * 4, 0x5000 | 3);
	uint64_t gpa = 0;
	CHECK(hvGuestLinearToGpa({kPg | kPe, 0x1000, kPse, 0}, 0x3456, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x5456u);
	CHECK(hvGuestLinearToGpa({kPg | kPe, 0x1000, kPse, 0}, 0x412345, nullptr, rd, &gpa));
	CHECK_EQ(gpa, 0x812345u);
}

TEST(hvwalk_unreadable_table_fails) {
	reset();
	put64(0x1000, 0x80000000ull | 3);   // PML4[0] points outside the readable memory
	uint64_t gpa = 0;
	CHECK(!hvGuestLinearToGpa({kPg | kPe, 0x1000, kPae, kLma}, 0x1000, nullptr, rd, &gpa));
}

TEST(hvwalk_instruction_linear) {
	CHECK_EQ(hvInstructionLinear(0xF0000, 0xFFF0, false), 0xFFFF0u);             // real mode reset vector
	CHECK_EQ(hvInstructionLinear(0x1000, 0xFFFFFFFF00001000ull, false), 0x2000u);   // 32 bits outside 64-bit code
	CHECK_EQ(hvInstructionLinear(0x1000, 0xFFFF800000001000ull, true), 0xFFFF800000001000ull);
}
