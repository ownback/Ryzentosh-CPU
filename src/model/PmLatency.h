// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The two global latency limits and the four dispatch-table setters and getters that own them
// (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.6, §12 item 7; H3). Pure logic, host-testable.
//
// Hot-path code: always inlined, one atomic store or load each, no lock, no call, no stack array. The kext's four
// C-callable dispatch fields wrap these around the limits line of the per-CPU block layout (PmGate.h).
//
// Facts (25G241 kernel, docs/LLMs/re/B1-pm-interfaces.md §3-§4):
//  - The setters are callable as soon as pmKextRegister stores the table, before initComplete, and concurrently: a CPU
//    at IF=0 in machine_idle's early-limit replay, and an IOService thread at IF=1 under IOService's latency lock.
//  - A value is a uint32_t ns from IOService, zero-extended to 64 bits. 0xFFFFFFFF means no restriction. DELAY_UNSET
//    (all ones, 64-bit) is never passed, but means none too.
//  - ml_get_maxbusdelay truncates the getter's result to 32 bits; ml_get_maxintdelay returns it as is.

#pragma once

#include <stdint.h>

#include "HotPath.h"
#include "IdleSelect.h"

namespace RyzentoshCPUModel {

// The setters store what they are given and the getters return it (§5.6); only MachineIdle normalizes, on every read.
struct PmLatencyLimits {
	uint64_t busNs;   // setMaxBusDelay
	uint64_t intNs;   // setMaxIntDelay
};

static_assert(__atomic_always_lock_free(sizeof(uint64_t), 0), "a 64-bit limit is one lock-free access");
static_assert(alignof(PmLatencyLimits) == sizeof(uint64_t), "each limit is naturally aligned");

// Before the table is registered (§5.3 step 10): no limit, as the kernel's DELAY_UNSET.
RCPU_HOT_INLINE void latencyInit(PmLatencyLimits &l) {
	__atomic_store_n(&l.busNs, kInitialLimitNs, __ATOMIC_RELAXED);
	__atomic_store_n(&l.intNs, kInitialLimitNs, __ATOMIC_RELAXED);
}

RCPU_HOT_INLINE void latencySetBus(PmLatencyLimits &l, uint64_t ns) { __atomic_store_n(&l.busNs, ns, __ATOMIC_RELAXED); }
RCPU_HOT_INLINE void latencySetInt(PmLatencyLimits &l, uint64_t ns) { __atomic_store_n(&l.intNs, ns, __ATOMIC_RELAXED); }
RCPU_HOT_INLINE uint64_t latencyGetBus(const PmLatencyLimits &l) { return __atomic_load_n(&l.busNs, __ATOMIC_RELAXED); }
RCPU_HOT_INLINE uint64_t latencyGetInt(const PmLatencyLimits &l) { return __atomic_load_n(&l.intNs, __ATOMIC_RELAXED); }

// MachineIdle's limit: min(bus, int), with 0xFFFFFFFF and DELAY_UNSET as none.
RCPU_HOT_INLINE uint64_t latencyLimitNs(const PmLatencyLimits &l) {
	return effectiveLimitNs(latencyGetBus(l), latencyGetInt(l));
}

} // namespace RyzentoshCPUModel
