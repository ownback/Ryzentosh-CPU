// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The MSR value transport between Hypervisor.framework and the kernel (M2b 2e; ADR-0004 §4.10). Pure logic,
// host-testable, kernel-safe. Derived from amdhv kext/Source/core/Frontend.cpp @ 627b9f1 (msrValWord/msrValidWord,
// managedOn, managedOff, the pending-0x4 apply loop and the post-run list refresh; PROVENANCE.md). The layout and what
// it means are HvVcpuIf.h's constants (evidence: amdhv, M; AppleHV RE pending).
//
// The framework's side (amdhv, M): hv_vcpu_write_msr puts the value at rw+0x7d0 + index * 8, sets the index's bit in
// rw+0xc50 and pending 0x4; hv_vcpu_read_msr reads the RO store list at the index's ro+0x58 position when the index is
// managed, else the cache while its valid bit is set.
// The kernel's side:
//  - The values it holds: the cache-type indices this backend has in msr_all_ids, 1..7 (STAR, LSTAR, CSTAR, SFMASK,
//    KERNEL_GS_BASE, TSC_AUX, SPEC_CTRL). Indices 0x90..0x99 travel through VMCS slots or have no state (amdhv's
//    slotMsr); the framework's alias of 0x97..0x99 onto RFLAGS/RAX/RCX (RE 2 item 1) is not reproduced.
//  - Pending 0x4: every valid cache value of a held index is taken, in index order (hvMsrCacheTake). amdhv also skips
//    a value equal to the one last applied; here the values are plain stores, so equal values change nothing.
//  - Going to user space (and at vcpu_create): a managed index's value goes to its store-list entry and its valid bit
//    is cleared; every other held index's value goes to the cache with its valid bit set (hvMsrCachePublish). So a
//    read never misses: thread trap 7's argument for an MSR miss is not recorded (OPEN, Architect; AppleHV RE pending)
//    and the kernel never needs it.
//  - Thread trap 3 (hvMsrManageSlots): the index takes the lowest free store-list position, its entry {msr, value} is
//    written and its valid bit cleared (amdhv: the value read from the core; positions never reused, which with trap 4
//    lowering the count would walk past 0xFD: not taken; AppleHV's compaction on trap 4 is OPEN). Trap 4: the list
//    value goes back to the cache with its valid bit set, the position byte to 0xff, the entry zeroed (amdhv
//    managedOff).
// Design, not amdhv (amdhv stores any value; it masks only TSC_AUX to 32 bits): a client value that WRMSR or VMLOAD
// could #GP on, with GIF clear in the host, is refused (hvMsrValueLoadable): LSTAR, CSTAR and KERNEL_GS_BASE must be
// canonical, TSC_AUX and SFMASK fit 32 bits, SPEC_CTRL only the bits the CPU has. The run then fails VM entry as VMX
// does for its MSR-load list (exit 0x80000022), with the values before it taken (OPEN, Architect).

#pragma once

#include <stdint.h>

#include "HvMsr.h"
#include "HvVcpuIf.h"

namespace RyzentoshCPUModel {

constexpr uint32_t kHvMsrHeldFirst = 1, kHvMsrHeldLast = 7;
constexpr uint32_t kHvVmxEntryMsrLoad = 34;   // VM-entry failure due to MSR loading (Intel SDM vol. 3 §27.4)

// The values of indices 1..7 (value[0] unused).
struct HvMsrHeld {
	uint64_t value[kHvMsrHeldLast + 1];
};

struct HvMsrLoadRules {
	uint32_t vaBits;         // hvVirtualAddressBits
	uint64_t specCtrlMask;   // hvSpecCtrlMask
};
bool hvMsrValueLoadable(uint32_t msr, uint64_t value, const HvMsrLoadRules &rules);

// Pending 0x4: the valid cache values of the held indices in `ids` into `held`, in index order. 0, or the first index
// whose value isn't loadable (that one and the later ones aren't taken). Each word of the client's slot is read once.
uint32_t hvMsrCacheTake(const uint8_t *rwSlot, const HvMsrAllIds &ids, const HvMsrLoadRules &rules, HvMsrHeld &held);

// To user space: the store list for managed indices, the cache and its valid bits for the others.
void hvMsrCachePublish(uint8_t *rwSlot, const uint8_t *roSlot, uint8_t *roPage, const HvMsrAllIds &ids,
                       const HvMsrHeld &held);

// vcpu_create: no index managed, the valid bitmap cleared, then hvMsrCachePublish.
void hvMsrCacheInit(uint8_t *rwSlot, uint8_t *roSlot, uint8_t *roPage, const HvMsrAllIds &ids, const HvMsrHeld &held);

// Thread traps 3 (enable) and 4: hvMsrManage, then the RO position, the store list and the cache.
uint32_t hvMsrManageSlots(HvMsrState &state, const HvMsrAllIds &ids, uint64_t arg, bool enable, uint8_t *rwSlot,
                          uint8_t *roSlot, uint8_t *roPage, const HvMsrHeld &held);

} // namespace RyzentoshCPUModel
