// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The guest's own page walk, linear -> guest physical, for the instruction bytes at the guest's RIP (M2b item 2d4:
// VMCALL is #UD on AMD and is decoded from the #UD intercept, ruling 3 on the M2b checkpoint, PR CPU#14). Pure logic,
// host-testable, kernel-safe.
//
// Intel SDM vol. 3 §4 / AMD APM vol. 2 §5: no paging (CR0.PG 0: linear = physical, 32 bits outside long mode);
// 32-bit paging (CR4.PAE 0: two levels, 4 MiB pages with CR4.PSE; PSE-36 bits ignored); PAE paging (CR4.PAE 1,
// EFER.LMA 0: the four PDPTEs at CR3[31:5], 2 MiB pages); 4-level and, with CR4.LA57, 5-level paging (EFER.LMA 1;
// 1 GiB and 2 MiB pages). Only the present bit and the page-size bit are looked at: the CPU fetched these bytes a
// moment ago, so the rights were checked; a not-present entry (the guest changed its tables meanwhile) fails the walk.
// Every table read goes through the caller's read64, which answers false for a GPA it can't read.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

struct HvWalkRegs {
	uint64_t cr0;
	uint64_t cr3;
	uint64_t cr4;
	uint64_t efer;
};

using HvGpaRead64 = bool (*)(void *ctx, uint64_t gpa, uint64_t *out);

// False: a table entry wasn't present or couldn't be read.
bool hvGuestLinearToGpa(const HvWalkRegs &regs, uint64_t linear, void *ctx, HvGpaRead64 read64, uint64_t *gpa);

// The linear address of the instruction at RIP: CS.base + RIP, RIP truncated to 32 bits outside 64-bit code
// (EFER.LMA with CS.L).
uint64_t hvInstructionLinear(uint64_t csBase, uint64_t rip, bool longMode64);

} // namespace RyzentoshCPUModel
