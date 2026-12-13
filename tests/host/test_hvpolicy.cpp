// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Criterion 4 (ADR-0004 §4.3, §4.12; A0 Q1, Q3; A1 RE note Q3; addendum O13): vm_create's client policy in AppleHV's
// order, the limits (256 VMs, 64 vCPUs per VM, one vCPU per thread, 64 spaces per VM) and the APIC answers before A2.
// M2a: written before the code (tests first); they fail against the stubs until M2b.

#include <cstring>

#include "check.h"
#include "../../src/model/HvClientPolicy.h"
#include "../../src/model/HvLimits.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

// A fake calling task. Every hook counts its calls; the defaults are an entitled, unsandboxed 64-bit client on a
// current SDK with kern.hv_disable 0 and no VM yet.
struct Client {
	bool proc = true;
	bool ent[static_cast<int>(HvEntitlement::Count)] = {true, false, false, false};
	uint32_t sdk = 0x001a0000u;   // a macOS 26 SDK
	bool sandboxed = false;
	int32_t hvDisable = 0;
	bool is64 = true;
	bool copyinOk = true;
	HvVmCreateArgs args = {0, 0x7000};
	bool hasVm = false;
	int copyins = 0;
	int is64Calls = 0;
	int hvDisableCalls = 0;
};

Client *cl(void *c) { return static_cast<Client *>(c); }
bool hProc(void *c) { return cl(c)->proc; }
bool hEnt(void *c, HvEntitlement e) { return cl(c)->ent[static_cast<int>(e)]; }
uint32_t hSdk(void *c) { return cl(c)->sdk; }
bool hSandboxed(void *c) { return cl(c)->sandboxed; }
int32_t hHvDisable(void *c) {
	cl(c)->hvDisableCalls++;
	return cl(c)->hvDisable;
}
bool hIs64(void *c) {
	cl(c)->is64Calls++;
	return cl(c)->is64;
}
bool hCopyin(void *c, HvVmCreateArgs *out) {
	cl(c)->copyins++;
	if (!cl(c)->copyinOk)
		return false;
	*out = cl(c)->args;
	return true;
}
bool hHasVm(void *c) { return cl(c)->hasVm; }

uint32_t create(Client &c, HvVmCreateArgs *out = nullptr) {
	const HvVmCreatePlatform p = {&c, hProc, hEnt, hSdk, hSandboxed, hHvDisable, hIs64, hCopyin, hHasVm};
	HvVmCreateArgs args = {~0ull, ~0ull};
	const uint32_t r = hvVmCreateCheck(p, &args);
	if (out != nullptr)
		*out = args;
	return r;
}

void noEntitlements(Client &c) {
	for (bool &e : c.ent)
		e = false;
}

} // namespace

// ---- vm_create's policy (§4.12) ----------------------------------------------------------------------------------

TEST(hvpolicy_entitled_client_creates) {
	Client c;
	HvVmCreateArgs a = {};
	CHECK(create(c, &a) == kHvSuccess);
	CHECK(a.flags == 0);
	CHECK(a.infoUptr == 0x7000);
	CHECK_EQ(c.copyins, 1);
}

TEST(hvpolicy_entitlement_names) {
	CHECK(std::strcmp(hvEntitlementName(HvEntitlement::Hypervisor), "com.apple.security.hypervisor") == 0);
	CHECK(std::strcmp(hvEntitlementName(HvEntitlement::VmHypervisor), "com.apple.vm.hypervisor") == 0);
	CHECK(std::strcmp(hvEntitlementName(HvEntitlement::VmDeviceAccess), "com.apple.vm.device-access") == 0);
	CHECK(std::strcmp(hvEntitlementName(HvEntitlement::VmNetworking), "com.apple.vm.networking") == 0);
}

TEST(hvpolicy_current_sdk_needs_security_hypervisor) {
	// SDK > 0x000a0fff: only com.apple.security.hypervisor; unsandboxed or the vm.* keys don't count.
	static const uint32_t kSdks[] = {0x000a1000u, 0x000b0000u, 0x001a0000u};
	for (uint32_t sdk : kSdks) {
		for (int legacy = 0; legacy < 4; legacy++) {
			Client c;
			noEntitlements(c);
			c.sdk = sdk;
			if (legacy == 0)
				c.sandboxed = false;
			else
				c.ent[legacy] = true;   // vm.hypervisor, vm.device-access, vm.networking
			CHECK(create(c) == kHvDenied);
			CHECK_EQ(c.copyins, 0);
		}
	}
}

TEST(hvpolicy_legacy_sdk_rule) {
	// SDK <= 0x000a0fff: security.hypervisor, or unsandboxed, or one of the vm.* keys.
	static const uint32_t kSdks[] = {0x000a0fffu, 0x000a0000u, 0x00090000u};
	for (uint32_t sdk : kSdks) {
		Client unsandboxed;
		noEntitlements(unsandboxed);
		unsandboxed.sdk = sdk;
		unsandboxed.sandboxed = false;
		CHECK(create(unsandboxed) == kHvSuccess);
		for (int k = 1; k < 4; k++) {
			Client keyed;
			noEntitlements(keyed);
			keyed.sdk = sdk;
			keyed.sandboxed = true;
			keyed.ent[k] = true;
			CHECK(create(keyed) == kHvSuccess);
		}
		Client entitled;
		entitled.sdk = sdk;
		entitled.sandboxed = true;
		CHECK(create(entitled) == kHvSuccess);
		Client none;
		noEntitlements(none);
		none.sdk = sdk;
		none.sandboxed = true;
		CHECK(create(none) == kHvDenied);
		CHECK_EQ(none.copyins, 0);
	}
}

TEST(hvpolicy_hv_disable_denies) {
	Client c;
	c.hvDisable = 1;
	CHECK(create(c) == kHvDenied);
	CHECK_EQ(c.copyins, 0);
	Client d;
	d.hvDisable = -1;   // any value but 0
	CHECK(create(d) == kHvDenied);
}

TEST(hvpolicy_no_proc_is_hv_error) {
	Client c;
	c.proc = false;
	c.hvDisable = 1;   // step 1 comes first
	CHECK(create(c) == kHvError);
	CHECK_EQ(c.copyins, 0);
}

TEST(hvpolicy_order_denied_before_32bit) {
	// A0 Q3 and the RE note: not allowed / hv_disable (HV_DENIED) is checked before proc_is64bit (HV_ERROR).
	Client c;
	c.hvDisable = 1;
	c.is64 = false;
	CHECK(create(c) == kHvDenied);
	Client d;
	noEntitlements(d);
	d.is64 = false;
	CHECK(create(d) == kHvDenied);
	CHECK_EQ(d.is64Calls, 0);
}

TEST(hvpolicy_32bit_is_hv_error_before_copyin) {
	Client c;
	c.is64 = false;
	c.copyinOk = false;
	CHECK(create(c) == kHvError);
	CHECK_EQ(c.copyins, 0);
}

TEST(hvpolicy_copyin_fault_is_hv_fault) {
	Client c;
	c.copyinOk = false;
	CHECK(create(c) == kHvFault);
	CHECK_EQ(c.copyins, 1);
	c = Client();
	c.copyinOk = false;
	c.hasVm = true;   // the copyin comes before the one-VM rule
	CHECK(create(c) == kHvFault);
}

TEST(hvpolicy_second_vm_in_a_task_is_hv_error) {
	Client c;
	c.hasVm = true;
	CHECK(create(c) == kHvError);   // not amdhv's HV_BUSY (RE note Q5 row 2)
	CHECK_EQ(c.copyins, 1);
}

TEST(hvpolicy_accel_apic_is_hv_error_until_a2) {
	Client c;
	c.args.flags = kHvVmAccelApic;
	CHECK(create(c) == kHvError);   // never HV_UNSUPPORTED: Apple's vm_create doesn't return it (O13)
	Client d;
	d.args.flags = kHvVmAccelApic;
	d.hvDisable = 1;                // the policy comes first
	CHECK(create(d) == kHvDenied);
	Client e;
	e.args.flags = 0;               // HV_VM_DEFAULT, as VZ creates its VMs
	CHECK(create(e) == kHvSuccess);
}

TEST(hvpolicy_no_root_check) {
	// The platform has no uid hook: a non-root client that is entitled creates (§4.12).
	Client c;
	CHECK(create(c) == kHvSuccess);
}

// ---- Limits ------------------------------------------------------------------------------------------------------

TEST(hvlimits_256_vms_system_wide) {
	CHECK_EQ(kHvMaxVms, 256u);
	static HvVmTable t;
	t = HvVmTable();
	bool inOrder = true;   // one check for the loop, so a broken table fails once, not 256 times
	for (uint32_t i = 0; i < kHvMaxVms && inOrder; i++) {
		uint32_t id = 999;
		inOrder = hvVmTableAlloc(t, &id) == kHvSuccess && id == i;
	}
	CHECK(inOrder);
	CHECK_EQ(hvVmTableCount(t), kHvMaxVms);
	uint32_t id = 999;
	CHECK(hvVmTableAlloc(t, &id) == kHvError);   // the 257th
	hvVmTableFree(t, 17);
	CHECK_EQ(hvVmTableCount(t), kHvMaxVms - 1);
	CHECK(hvVmTableAlloc(t, &id) == kHvSuccess);
	CHECK_EQ(id, 17u);
}

TEST(hvlimits_64_vcpus_per_vm) {
	CHECK_EQ(kHvMaxVcpus, 64u);
	uint64_t used = 0;
	const HvVcpuCreateFacts ok = {true, 0, false};
	bool inOrder = true;
	for (uint32_t i = 0; i < kHvMaxVcpus && inOrder; i++) {
		uint32_t id = 999;
		inOrder = hvVcpuSlotAlloc(&used, ok, &id) == kHvSuccess && id == i;
	}
	CHECK(inOrder);
	CHECK(used == ~0ull);
	uint32_t id = 999;
	CHECK(hvVcpuSlotAlloc(&used, ok, &id) == kHvNoDevice);   // the 65th (A0)
	hvVcpuSlotFree(&used, 5);
	CHECK(hvVcpuSlotAlloc(&used, ok, &id) == kHvSuccess);
	CHECK_EQ(id, 5u);
}

TEST(hvlimits_vcpu_create_order) {
	uint64_t used = 0;
	uint32_t id = 999;
	// copyin fault (HV_ERROR) before the options check (HV_BAD_ARGUMENT).
	CHECK(hvVcpuSlotAlloc(&used, {false, 7, false}, &id) == kHvError);
	CHECK(used == 0);
	CHECK(hvVcpuSlotAlloc(&used, {true, 4, true}, &id) == kHvBadArgument);   // options > 3 before the thread rule
	for (uint64_t opt = 0; opt <= kHvVcpuOptionsMax; opt++) {
		uint64_t u = 0;
		CHECK(hvVcpuSlotAlloc(&u, {true, opt, false}, &id) == kHvSuccess);   // ACCEL_RDPMC 1, TSC_RELATIVE 2
	}
	uint64_t full = ~0ull;
	CHECK(hvVcpuSlotAlloc(&full, {true, 0, true}, &id) == kHvError);   // the thread rule before the full check
}

TEST(hvlimits_one_vcpu_per_thread) {
	uint64_t used = 0;
	uint32_t id = 999;
	CHECK(hvVcpuSlotAlloc(&used, {true, 2, true}, &id) == kHvError);
	CHECK(used == 0);
}

TEST(hvlimits_64_spaces_per_vm) {
	CHECK_EQ(kHvMaxSpaces, 64u);
	uint64_t freeMask = kHvSpaceFreeInit;
	CHECK(hvSpaceValid(freeMask, 0));   // the default space always exists
	CHECK(!hvSpaceValid(freeMask, 1));
	bool inOrder = true;   // spaces 1..63, the lowest free first
	for (uint32_t i = 1; i < kHvMaxSpaces && inOrder; i++) {
		uint32_t id = 999;
		inOrder = hvSpaceCreate(&freeMask, &id) == kHvSuccess && id == i && hvSpaceValid(freeMask, id);
	}
	CHECK(inOrder);
	uint32_t id = 999;
	CHECK(hvSpaceCreate(&freeMask, &id) == kHvNoResources);   // 64 exist
	CHECK(!hvSpaceValid(freeMask, 64));
	CHECK(!hvSpaceValid(freeMask, ~0ull));
}

TEST(hvlimits_space_destroy) {
	uint64_t freeMask = kHvSpaceFreeInit;
	uint32_t id = 0;
	CHECK(hvSpaceCreate(&freeMask, &id) == kHvSuccess);
	CHECK(hvSpaceDestroy(&freeMask, 0, false) == kHvBadArgument);    // the default space
	CHECK(hvSpaceDestroy(&freeMask, 64, false) == kHvBadArgument);
	CHECK(hvSpaceDestroy(&freeMask, 2, false) == kHvError);          // not allocated
	CHECK(hvSpaceDestroy(&freeMask, id, true) == kHvBusy);           // a vCPU's space
	CHECK(hvSpaceValid(freeMask, id));
	CHECK(hvSpaceDestroy(&freeMask, id, false) == kHvSuccess);
	CHECK(!hvSpaceValid(freeMask, id));
	CHECK(freeMask == kHvSpaceFreeInit);
}

// The 2b/2c security ruling: space_create reserves, copies out, then commits or aborts; nothing is valid before commit.
TEST(hvlimits_space_create_is_two_phase) {
	uint64_t freeMask = kHvSpaceFreeInit, reserved = 0;
	uint32_t a = 999, b = 999;
	CHECK(hvSpaceReserve(freeMask, &reserved, &a) == kHvSuccess);
	CHECK_EQ(a, 1u);
	CHECK(!hvSpaceValid(freeMask, a));                             // map and set_space refuse it before commit
	uint64_t f2 = freeMask;
	CHECK(hvSpaceDestroy(&f2, a, false) == kHvError);              // a racing destroy can't free it
	CHECK(f2 == freeMask);
	CHECK(hvSpaceReserve(freeMask, &reserved, &b) == kHvSuccess);
	CHECK_EQ(b, 2u);                                                // a racing create gets another id
	hvSpaceAbort(&reserved, b);                                     // its copyout failed
	CHECK(!hvSpaceValid(freeMask, b));
	CHECK(freeMask == kHvSpaceFreeInit);
	hvSpaceCommit(&freeMask, &reserved, a);                         // copyout done: now it exists
	CHECK(hvSpaceValid(freeMask, a));
	CHECK(reserved == 0);
	CHECK(hvSpaceReserve(freeMask, &reserved, &b) == kHvSuccess);
	CHECK_EQ(b, 2u);                                                // the aborted id is back in the pool
	hvSpaceCommit(&freeMask, &reserved, b);
	hvSpaceCommit(&freeMask, &reserved, 7);                         // not reserved: no effect
	CHECK(!hvSpaceValid(freeMask, 7));
}

TEST(hvlimits_space_reserve_counts_reserved_ids) {
	uint64_t freeMask = kHvSpaceFreeInit, reserved = 0;
	bool ok = true;
	for (uint32_t i = 1; i < kHvMaxSpaces && ok; i++) {
		uint32_t id = 999;
		ok = hvSpaceReserve(freeMask, &reserved, &id) == kHvSuccess && id == i;
	}
	CHECK(ok);
	uint32_t id = 999;
	CHECK(hvSpaceReserve(freeMask, &reserved, &id) == kHvNoResources);   // all 63 are reserved
	hvSpaceAbort(&reserved, 40);
	CHECK(hvSpaceReserve(freeMask, &reserved, &id) == kHvSuccess);
	CHECK_EQ(id, 40u);
}

// ---- APIC calls before A2 (O13) ----------------------------------------------------------------------------------

TEST(hvlimits_apic_traps_on_a_non_apic_vm) {
	const HvTrapVerdict t10 = hvCheckApicTrap(HvTrapKind::Task, 10, false);
	const HvTrapVerdict t11 = hvCheckApicTrap(HvTrapKind::Task, 11, false);
	const HvTrapVerdict th13 = hvCheckApicTrap(HvTrapKind::Thread, 13, false);
	CHECK(!t10.proceed && t10.result == kHvNoDevice);
	CHECK(!t11.proceed && t11.result == kHvNoDevice);
	CHECK(!th13.proceed && th13.result == kHvNoDevice);
	// Every other trap is untouched by the APIC rule.
	for (uint32_t i = 0; i < kHvTrapCount; i++) {
		if (i != 10 && i != 11)
			CHECK(hvCheckApicTrap(HvTrapKind::Task, i, false).proceed);
		if (i != 13)
			CHECK(hvCheckApicTrap(HvTrapKind::Thread, i, false).proceed);
	}
	// Task trap 13 (hv_vcpu_interrupt) works on a non-APIC VM: it sets the kick bit (O13).
	CHECK(hvCheckApicTrap(HvTrapKind::Task, 13, false).proceed);
}

// ---- M2b item 2b: the rest of vm_create and vm_destroy ------------------------------------------------------------

TEST(hvpolicy_info_copyout_fault_is_hv_fault) {
	CHECK_EQ(hvVmCreateCopyoutResult(false), kHvFault);   // A0 Q1: 0x08 (amdhv answers HV_ERROR)
	CHECK_EQ(hvVmCreateCopyoutResult(true), kHvSuccess);
}

TEST(hvpolicy_vm_destroy_with_vcpus_is_hv_error) {
	CHECK_EQ(hvVmDestroyCheck(1), kHvError);   // A0 Q1 (amdhv answers HV_BUSY)
	CHECK_EQ(hvVmDestroyCheck(64), kHvError);
	CHECK_EQ(hvVmDestroyCheck(0), kHvSuccess);
}
