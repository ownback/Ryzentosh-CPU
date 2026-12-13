// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Criterion 5 (ADR-0004 §4.6; A1 RE note Q3; Architect decision 2 at M0): SVM is on while a VM exists (a global
// refcount over VM lifetime), and EFER.SVME and VM_HSAVE_PA are ensured before every VMRUN, each read and written only
// if it differs. Criterion 4, TPR (ADR-0004 §4.8; RE note Q4): the backend owns V_TPR/CR8. M2a: written before the
// code (tests first); they fail against the stubs until M2b.

#include "check.h"
#include "../../src/model/HvSvmEnable.h"
#include "../../src/model/HvTpr.h"

using namespace RyzentoshCPUModel;

// ---- The refcount ------------------------------------------------------------------------------------------------

TEST(hvsvm_enable_at_first_vm_disable_after_last) {
	HvSvmRefcount r = {};
	CHECK(hvSvmVmCreated(r) == HvSvmChange::EnableAll);
	CHECK(hvSvmVmCreated(r) == HvSvmChange::None);
	CHECK(hvSvmVmCreated(r) == HvSvmChange::None);
	CHECK_EQ(r.vms, 3u);
	CHECK(hvSvmVmDestroyed(r) == HvSvmChange::None);
	CHECK(hvSvmVmDestroyed(r) == HvSvmChange::None);
	CHECK(hvSvmVmDestroyed(r) == HvSvmChange::DisableAll);
	CHECK_EQ(r.vms, 0u);
	// Again from zero.
	CHECK(hvSvmVmCreated(r) == HvSvmChange::EnableAll);
	CHECK(hvSvmVmDestroyed(r) == HvSvmChange::DisableAll);
}

TEST(hvsvm_destroy_without_a_vm_changes_nothing) {
	HvSvmRefcount r = {};
	CHECK(hvSvmVmDestroyed(r) == HvSvmChange::None);
	CHECK_EQ(r.vms, 0u);
	CHECK(hvSvmVmCreated(r) == HvSvmChange::EnableAll);   // no underflow hid the first VM
}

TEST(hvsvm_disable_clears_only_svme) {
	const uint64_t efer = 0xd01 | kHvEferSvme;   // SCE, LME, LMA, NXE and SVME
	CHECK(hvSvmDisabledEfer(efer) == 0xd01);
	CHECK(hvSvmDisabledEfer(0xd01) == 0xd01);
}

// ---- Before every VMRUN ------------------------------------------------------------------------------------------

TEST(hvsvm_ensure_writes_only_what_differs) {
	const uint64_t hsave = 0x12345000;
	HvSvmEnsure e = hvSvmEnsure(0xd01 | kHvEferSvme, hsave, hsave);
	CHECK(!e.writeEfer);
	CHECK(!e.writeHsave);
	e = hvSvmEnsure(0xd01, hsave, hsave);   // a CPU that came online without SVME
	CHECK(e.writeEfer);
	CHECK(e.efer == (0xd01 | kHvEferSvme));
	CHECK(!e.writeHsave);
	e = hvSvmEnsure(0xd01 | kHvEferSvme, 0, hsave);
	CHECK(!e.writeEfer);
	CHECK(e.writeHsave);
	CHECK(e.hsave == hsave);
	e = hvSvmEnsure(0xd01, 0x999000, hsave);
	CHECK(e.writeEfer && e.writeHsave);
	CHECK(e.efer == (0xd01 | kHvEferSvme));
	CHECK(e.hsave == hsave);
}

// ---- TPR ---------------------------------------------------------------------------------------------------------

TEST(hvtpr_backend_owns_cr8) {
	const HvTprControls c = hvTprControls();
	CHECK(!c.interceptCr8Read);
	CHECK(!c.interceptCr8Write);
	CHECK(c.vIntrMasking);
}

TEST(hvtpr_register_and_v_tpr) {
	CHECK_EQ(hvVTprForEntry(0x00), 0u);
	CHECK_EQ(hvVTprForEntry(0x30), 3u);
	CHECK_EQ(hvVTprForEntry(0xf5), 0xfu);
	CHECK_EQ(hvVTprForEntry(0x1f0), 0xfu);   // the APIC TPR is 8 bits
	// The guest didn't change the class: the client's byte survives, sub-class included.
	CHECK(hvTprAfterExit(0x35, 3) == 0x35);
	// The guest wrote CR8: the class it wrote, sub-class 0.
	CHECK(hvTprAfterExit(0x35, 9) == 0x90);
	CHECK(hvTprAfterExit(0x00, 0) == 0x00);
	CHECK(hvTprAfterExit(0x20, 0) == 0x00);
}

TEST(hvtpr_threshold_rule) {
	CHECK(!hvTprBelowThreshold(0x00, 0));    // threshold 0 never exits (VZ)
	CHECK(hvTprBelowThreshold(0x20, 3));     // class 2 < 3
	CHECK(!hvTprBelowThreshold(0x3F, 3));    // class 3, the low nibble ignored
	CHECK(!hvTprBelowThreshold(0xF0, 0xF));
	CHECK(hvTprBelowThreshold(0x10, 0xF2));  // only threshold bits 3:0 count
	CHECK_EQ(hvTprFromCr8(0x5), 0x50u);
	CHECK_EQ(hvTprFromCr8(0xFFFFFFFFFFFFFFF7ull), 0x70u);
}
