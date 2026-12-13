// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Guest memory: bind at hv_vm_map, pin on the first NPT fault, unpin on unmap, protect and destroy, under a cap
// (ADR-0004 §4.7, §8; addendum O17; PR-stage RE items 1 and 3, RE 2 items 2 and 5; Architect rulings 7, D4 and D5;
// criterion 6). Pure logic over an abstract platform, host-testable, kernel-safe.
//
// The model:
//  - hvMemMap binds: the task's pages at [uva, uva + size) are shared at [gpa, gpa + size) as mach_vm_remap with
//    copy = FALSE does (no copy-on-write), and nothing is wired. Later host changes to the task's mapping don't change
//    what the binding names (O17: Apple binds at map time).
//  - hvMemFault on an NPT fault: a GPA in no binding -> NotMapped (exit 48 to user space, nothing pinned); an access
//    the binding's protection refuses -> Protection (exit 48 to user space); otherwise the page is pinned from the
//    binding made at map time and entered in the NPT -> Resolved. If that would take the pinned bytes over the cap ->
//    OverCap (the run returns HV_ERROR, criterion 6) and nothing is pinned; a platform failure -> Failed (HV_ERROR,
//    Apple's "other kr" path).
//  - hvMemUnmap, hvMemProtect and hvMemDestroy unpin every pinned page in their range (protect: the next fault pins
//    again with the new protection).
//  - A fault on a unit that is already (partly) pinned releases those pages first and pins the unit again, so the
//    count stays exact whatever the unit (the kernel's NPT never faults on a present page but for a vCPU race).
//  - Bindings: map makes one; unmap and protect of a sub-range cut it (design); protect merges neighbours that name
//    contiguous task memory with the same protection. A cut that needs a slot the table doesn't have -> HV_ERROR
//    (design: the table's capacity). Protect over a hole -> HV_ERROR (vm_protect's rule, M); unmap ignores holes
//    (RE 2: the deallocation's result is ignored). MAXPROT (RE 2 item 2): the max can only be lowered and the
//    current protection never exceeds it, else HV_ERROR (vm_protect's rule, M).
// The pin unit is 4 KiB in the kernel (ruling 5 on PR CPU#14; any unit works here). The cap (D5, decided after RE 2
// item 5): the kernel sets capBytes to UINT64_MAX and its pin hook checks each pin with XNU's
// mach_vm_wire_level_monitor(pages) first; a refusal makes the pin fail (Failed: the run returns HV_ERROR). Pins are
// not charged to the task's wire accounting, so the task's munlock can't drop them. Whatever the unit, a pin never
// covers a GPA outside the binding (the exit-48 contract stays exact for unmapped GPAs and MMIO).

#pragma once

#include <stdint.h>

#include "HvMap.h"

namespace RyzentoshCPUModel {

enum class HvNpfResult : uint8_t { Resolved, NotMapped, Protection, OverCap, Failed };

// The access that faulted (NPF EXITINFO1, decoded).
constexpr uint8_t kHvAccessRead = 1, kHvAccessWrite = 2, kHvAccessExec = 4;

struct HvBinding {
	bool used;
	uint64_t gpa;
	uint64_t uva;    // the task VA at map time
	uint64_t size;
	uint64_t prot;   // kHvMemRead/Write/Exec/Uexec
	uint64_t maxProt;   // the max protection (HV_MEMORY_MAXPROT), kHvMemProtMask unless lowered
};

enum class HvBindResult : uint8_t { Ok, RemapFailed, ProtectFailed };

struct HvMemPlatform {
	void *ctx;
	// Share [uva, uva + size) at gpa with prot; wires nothing. ProtectFailed: the share stays (step g).
	HvBindResult (*bind)(void *ctx, const HvBinding &binding);
	void (*unbind)(void *ctx, uint64_t gpa, uint64_t size);
	// Wire the bound pages behind [gpa, gpa + bytes) (named by `binding`, as made at map time) and enter NPT leaves.
	bool (*pin)(void *ctx, const HvBinding &binding, uint64_t gpa, uint64_t bytes);
	// Remove the NPT leaves in [gpa, gpa + size) and unwire them; returns the bytes that were pinned there.
	uint64_t (*unpin)(void *ctx, uint64_t gpa, uint64_t size);
};

// One VM's guest memory (one address space). Zero pinnedBytes and unused bindings at VM creation.
struct HvGuestMem {
	HvBinding *bindings;
	uint32_t capacity;
	uint64_t pinnedBytes;
	uint64_t capBytes;   // UINT64_MAX in the kernel (D5: XNU's wire limit, checked in the pin hook)
	uint64_t pinUnit;    // 4 KiB in the kernel
};

// Step f-g of hv_vm_map for a plan that passed hvPlanMap: overlap with a binding -> HV_ERROR; RemapFailed -> HV_ERROR;
// ProtectFailed -> HV_ERROR with the binding kept; no free binding -> HV_ERROR.
uint32_t hvMemMap(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan);
// The same with HV_MEMORY_MAXPROT (HvMap.h hvMaxProtOf): a current protection above the new max -> HV_ERROR, the
// binding kept with the protection clipped to the max.
uint32_t hvMemMapMax(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan, const HvMaxProt &max);
// Task trap 5 (gpa and size rounded as hv_vm_map's). Any sub-range of a binding.
uint32_t hvMemUnmap(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size);
// Task trap 6.
uint32_t hvMemProtect(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot);
uint32_t hvMemProtectMax(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot,
                         const HvMaxProt &max);
// The binding that holds gpa, or NULL.
const HvBinding *hvMemFind(const HvGuestMem &mem, uint64_t gpa);
// VM destroy and task_destroy.
void hvMemDestroy(HvGuestMem &mem, const HvMemPlatform &platform);
// An NPT fault at gpa with `access` (kHvAccess* bits).
HvNpfResult hvMemFault(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint8_t access);

} // namespace RyzentoshCPUModel
