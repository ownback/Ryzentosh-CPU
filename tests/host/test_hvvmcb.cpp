// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The VMCB layout (src/model/HvVmcb.h; AMD APM vol. 2 appendix B): the header's static_asserts hold on this host,
// and the segment attribute conversions round-trip. Added in M2b.

#include "check.h"
#include "../../src/model/HvVmcb.h"

using namespace RyzentoshCPUModel;

TEST(hvvmcb_layout_and_attributes) {
	CHECK_EQ(sizeof(vmcb::Vmcb), 4096u);
	CHECK_EQ(vmcb::segAttrib(0xC09B), 0xC9Bu);                // 64-bit code: G, D/B=0, L... -> VMCB 12-bit form
	CHECK_EQ(vmcb::segAccessRights(0xC9B), 0xC09Bu);
	CHECK_EQ(vmcb::segAccessRights(0x0000), 0x10000u);        // not present: unusable
	CHECK_EQ(vmcb::segAttrib(vmcb::segAccessRights(0x93)), 0x93u);
}
