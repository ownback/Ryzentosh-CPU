// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Guest memory: bind at hv_vm_map, pin on the first NPT fault, unpin on unmap, protect and destroy, under a cap
// (ADR-0004 §4.7, §8; addendum O17; PR-stage RE items 1 and 3; Architect rulings 7 and D4/D5; criterion 6). Pure
// logic over an abstract platform, host-testable, kernel-safe. M2a (PR CPU#14): declarations and deliberately wrong
// stubs; the host tests (test_hvmem.cpp) fail until M2b.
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
// Open parameters (the tests hold for any value): the cap's value and accounting (O19, D5, ruling 7), and the pin
// unit, 4 KiB or 2 MiB (decided in M2b, D4). Whatever the unit, a pin never covers a GPA outside the binding (the
// exit-48 contract stays exact for unmapped GPAs and MMIO) and every pinned byte counts against the cap.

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
	uint64_t capBytes;   // open (O19)
	uint64_t pinUnit;    // open: 4 KiB or 2 MiB (M2b)
};

// Step f-g of hv_vm_map for a plan that passed hvPlanMap: overlap with a binding -> HV_ERROR; RemapFailed -> HV_ERROR;
// ProtectFailed -> HV_ERROR with the binding kept; no free binding -> HV_ERROR.
uint32_t hvMemMap(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan);
// Task trap 5 (gpa and size rounded as hv_vm_map's). Any sub-range of a binding.
uint32_t hvMemUnmap(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size);
// Task trap 6.
uint32_t hvMemProtect(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot);
// VM destroy and task_destroy.
void hvMemDestroy(HvGuestMem &mem, const HvMemPlatform &platform);
// An NPT fault at gpa with `access` (kHvAccess* bits).
HvNpfResult hvMemFault(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint8_t access);

} // namespace RyzentoshCPUModel
