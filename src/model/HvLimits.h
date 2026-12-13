// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// AppleHV's limits and the APIC answer before A2 (ADR-0004 §4.3, §4.5; A0 Q1; A1 RE note Q3; addendum O13;
// criterion 4). Pure logic, host-testable, kernel-safe.
//
// Facts (25G241):
//  - 256 VMs system-wide (AppleHV `vm_alloc`): a full table makes vm_create answer HV_ERROR.
//  - vcpu_create (task trap 12): the 16-byte {u64 id out uptr; u64 options} copyin faults -> HV_ERROR; options > 3
//    (bit 0 ACCEL_RDPMC, bit 1 TSC_RELATIVE) -> HV_BAD_ARGUMENT; the calling thread already owns a vCPU -> HV_ERROR;
//    the lowest free of 64 slots, none free -> HV_NO_DEVICE. (No VM is hvCheckTrap's NULL-target answer.)
//  - Address spaces (task traps 2, 3): a free mask that starts at ~1, so space 0 (the default) always exists and 63
//    more can be created, the lowest free first; none free -> HV_NO_RESOURCES. Destroy: an id outside 1..63 ->
//    HV_BAD_ARGUMENT, not allocated -> HV_ERROR, still the space of a vCPU -> HV_BUSY.
//  - O13: on a VM without the in-kernel APIC, task traps 10 (vm_request) and 11 (vm_intr_msi) and thread trap 13
//    (vcpu_request) answer HV_NO_DEVICE before any copyin. Until A2 every VM is such a VM (vm_create refuses
//    HV_VM_ACCEL_APIC, HvClientPolicy.h).

#pragma once

#include <stdint.h>

#include "HvTraps.h"

namespace RyzentoshCPUModel {

constexpr uint32_t kHvMaxVms = 256;
constexpr uint32_t kHvMaxVcpus = 64;
constexpr uint32_t kHvMaxSpaces = 64;
constexpr uint64_t kHvVcpuOptionsMax = 3;
constexpr uint64_t kHvSpaceFreeInit = ~1ull;

// The system-wide VM table, zero-initialized: empty.
struct HvVmTable {
	uint64_t used[kHvMaxVms / 64];
};
// The lowest free slot -> *id, kHvSuccess; full -> HV_ERROR.
uint32_t hvVmTableAlloc(HvVmTable &table, uint32_t *id);
void hvVmTableFree(HvVmTable &table, uint32_t id);
uint32_t hvVmTableCount(const HvVmTable &table);

struct HvVcpuCreateFacts {
	bool copyinOk;
	uint64_t options;
	bool threadHasVcpu;
};
// *usedMask: the VM's vCPU slots. kHvSuccess: the lowest free slot is now used and is *id.
uint32_t hvVcpuSlotAlloc(uint64_t *usedMask, const HvVcpuCreateFacts &facts, uint32_t *id);
void hvVcpuSlotFree(uint64_t *usedMask, uint32_t id);

// *freeMask starts at kHvSpaceFreeInit.
uint32_t hvSpaceCreate(uint64_t *freeMask, uint32_t *id);
uint32_t hvSpaceDestroy(uint64_t *freeMask, uint64_t id, bool referenced);
// vm_map step c (HvMap.h): id < 64 and allocated (space 0 always is).
bool hvSpaceValid(uint64_t freeMask, uint64_t id);

// Two-phase space_create (the 2b/2c security ruling, PR CPU#14): the trap reserves an id, copies it out, and only then
// commits it (the id becomes valid and the space is published under the VM's lock) or aborts (the private space is
// destroyed). A reserved id is not valid (map, set_space and destroy refuse it) and no other create gets it.
// *reserved starts at 0. Reserve: the lowest id free and not reserved; none -> HV_NO_RESOURCES.
uint32_t hvSpaceReserve(uint64_t freeMask, uint64_t *reserved, uint32_t *id);
void hvSpaceCommit(uint64_t *freeMask, uint64_t *reserved, uint32_t id);
void hvSpaceAbort(uint64_t *reserved, uint32_t id);

// vm_destroy (task trap 1, A0 Q1): a VM that still has vCPUs -> HV_ERROR (no VM is hvCheckTrap's HV_NO_DEVICE).
uint32_t hvVmDestroyCheck(uint32_t liveVcpus);

// O13, checked after hvCheckTrap: proceed, or HV_NO_DEVICE for task traps 10 and 11 and thread trap 13 on a non-APIC VM.
HvTrapVerdict hvCheckApicTrap(HvTrapKind kind, uint32_t index, bool apicVm);

} // namespace RyzentoshCPUModel
