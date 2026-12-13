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
//    the binding's protection refuses -> Protection (exit 48 to user space); otherwise the page is entered in the NPT
//    from the binding made at map time -> Resolved. Pinning (wiring) and entering are separate (the 2b/2c rulings, PR
//    CPU#14): a page not yet owned by a pinned chunk first gets one, the chunk is wired whole, and only the faulting
//    4 KiB page is entered (the other pages of the chunk enter on their own first faults, so the exits stay Apple's).
//    The chunk (hvPinWindow): the chunkBytes-aligned GPA window holding the page, clipped to the binding and to the
//    run of pages around the faulting one that no chunk owns yet (a map that merged into a neighbour with chunks).
//    A chunk over the cap -> OverCap (the run returns HV_ERROR, criterion 6) and nothing is pinned; a chunk the
//    platform can't wire is retried as the single page (a hole in the task's range elsewhere in the chunk), and a
//    page that still fails -> Failed (HV_ERROR, Apple's "other kr" path). A page already entered (a vCPU race) ->
//    Resolved with nothing changed.
//  - hvMemUnmap, hvMemProtect and hvMemDestroy release every chunk that meets their range, whole (its pages outside
//    the range too: they enter again from a new chunk on their next fault, clipped to what is still bound, so the rest
//    of a cut chunk stays correct); protect's next fault pins again with the new protection. pinnedBytes counts the
//    wired bytes of the live chunks, exactly.
//  - Bindings (ruling 4 on the M2b checkpoint, PR CPU#14): a dynamic interval table, sorted by GPA, with no small
//    fixed capacity. Map makes one; unmap and protect of a sub-range cut it (design); map and protect merge
//    neighbours whose GPAs and task VAs are contiguous and whose protection, max protection and backing token agree,
//    so a client's per-page protect calls coalesce again. The table grows through the platform's allocator; an
//    allocation that fails, or a table that would pass maxBindings, answers HV_NO_RESOURCES (design: that bound
//    exists only against a DoS, kHvMaxBindings by default, and is far above what T4's QEMU guest needs). Protect over a
//    hole -> HV_ERROR (vm_protect's rule, M); unmap ignores holes (RE 2: the deallocation's result is ignored).
//    MAXPROT (RE 2 item 2): the max can only be lowered and the current protection never exceeds it, else HV_ERROR
//    (vm_protect's rule, M).
// The chunk is 64 KiB in the kernel (ruling 1 and the 2b/2c rulings: one descriptor per chunk, never per page; any
// power of two works here). The cap (D5, decided after RE 2 item 5): the kernel sets capBytes to UINT64_MAX and its
// pin hook checks each chunk with XNU's mach_vm_wire_level_monitor(pages in the chunk) first; a refusal makes the pin
// fail. Pins are not charged to the task's wire accounting, so the task's munlock can't drop them. Whatever the chunk,
// a pin never covers a GPA outside the binding (the exit-48 contract stays exact for unmapped GPAs and MMIO).

#pragma once

#include <stdint.h>

#include "HvMap.h"

namespace RyzentoshCPUModel {

enum class HvNpfResult : uint8_t { Resolved, NotMapped, Protection, OverCap, Failed };

// The access that faulted (NPF EXITINFO1, decoded).
constexpr uint8_t kHvAccessRead = 1, kHvAccessWrite = 2, kHvAccessExec = 4;

struct HvBinding {
	uint64_t gpa;
	uint64_t uva;    // the task VA at map time
	uint64_t size;
	uint64_t prot;   // kHvMemRead/Write/Exec/Uexec
	uint64_t maxProt;   // the max protection (HV_MEMORY_MAXPROT), kHvMemProtMask unless lowered
	uint64_t backing;   // the platform's token for what was bound (0: the task's own range); merges need it equal
};

// The DoS bound on one VM's binding table (design, ruling 4): 2^18 entries of 48 bytes (12 MiB of kernel memory).
constexpr uint32_t kHvMaxBindings = 1u << 18;

enum class HvBindResult : uint8_t { Ok, RemapFailed, ProtectFailed };

// A guest page's pin state in the platform's NPT bookkeeping.
enum class HvPageState : uint8_t { Free, Owned, Entered };

struct HvMemPlatform {
	void *ctx;
	// Share [uva, uva + size) at gpa with prot; wires nothing. ProtectFailed: the share stays (step g).
	HvBindResult (*bind)(void *ctx, const HvBinding &binding);
	void (*unbind)(void *ctx, uint64_t gpa, uint64_t size);
	// Wire the bound pages behind [gpa, gpa + bytes) (one chunk, named by `binding` as made at map time; no page of it
	// is owned yet) and make the chunk own them. Nothing is entered.
	bool (*pin)(void *ctx, const HvBinding &binding, uint64_t gpa, uint64_t bytes);
	// Enter the 4 KiB NPT leaf for the owned page at gpa, with the binding's protection.
	bool (*enter)(void *ctx, const HvBinding &binding, uint64_t gpa);
	HvPageState (*state)(void *ctx, uint64_t gpa);
	// Release every chunk that meets [gpa, gpa + size), whole: remove its leaves and unwire it; returns its bytes.
	uint64_t (*unpin)(void *ctx, uint64_t gpa, uint64_t size);
	// The binding table's storage: `count` entries, or NULL; and its release.
	HvBinding *(*allocBindings)(void *ctx, uint32_t count);
	void (*freeBindings)(void *ctx, HvBinding *bindings, uint32_t count);
};

// [lo, hi): GPAs.
struct HvGpaRange {
	uint64_t lo;
	uint64_t hi;
};

// The chunk window for the page at gpa: its chunkBytes-aligned window clipped to the binding. chunkBytes is a power
// of two >= 4 KiB; gpa lies in the binding.
HvGpaRange hvPinWindow(const HvBinding &binding, uint64_t gpa, uint64_t chunkBytes);

// One VM's guest memory (one address space). At creation: no table (NULL, count and capacity 0), maxBindings set.
struct HvGuestMem {
	HvBinding *bindings;   // sorted by gpa, disjoint; [0, count) in use, `capacity` allocated
	uint32_t count;
	uint32_t capacity;
	uint32_t maxBindings;  // kHvMaxBindings in the kernel
	uint64_t pinnedBytes;   // the wired bytes of the live chunks
	uint64_t capBytes;   // UINT64_MAX in the kernel (D5: XNU's wire limit, checked in the pin hook)
	uint64_t chunkBytes; // the wire chunk: 64 KiB in the kernel
};

// Step f-g of hv_vm_map for a plan that passed hvPlanMap: overlap with a binding -> HV_ERROR; no room for the binding
// (allocation failure or maxBindings) -> HV_NO_RESOURCES; RemapFailed -> HV_ERROR; ProtectFailed -> HV_ERROR with the
// binding kept.
uint32_t hvMemMap(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan);
// The same with HV_MEMORY_MAXPROT (HvMap.h hvMaxProtOf): a current protection above the new max -> HV_ERROR, the
// binding kept with the protection clipped to the max.
uint32_t hvMemMapMax(HvGuestMem &mem, const HvMemPlatform &platform, const HvMapPlan &plan, const HvMaxProt &max);
// Task trap 5 (gpa and size rounded as hv_vm_map's). Any sub-range of a binding; a cut that finds no room ->
// HV_NO_RESOURCES, nothing changed.
uint32_t hvMemUnmap(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size);
// Task trap 6. A cut that finds no room -> HV_NO_RESOURCES, nothing changed.
uint32_t hvMemProtect(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot);
uint32_t hvMemProtectMax(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint64_t size, uint64_t prot,
                         const HvMaxProt &max);
// The binding that holds gpa, or NULL.
const HvBinding *hvMemFind(const HvGuestMem &mem, uint64_t gpa);
// VM destroy and task_destroy: unpins and unbinds everything and frees the table.
void hvMemDestroy(HvGuestMem &mem, const HvMemPlatform &platform);
// An NPT fault at gpa with `access` (kHvAccess* bits).
HvNpfResult hvMemFault(HvGuestMem &mem, const HvMemPlatform &platform, uint64_t gpa, uint8_t access);

} // namespace RyzentoshCPUModel
