// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The idle-state choice MachineIdle makes on every entry, and the predictor it updates on every wake
// (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.5, §5.6). Pure logic, host-testable.
//
// This is MachineIdle's hot path. Everything here is header-only and always inlined, so the kext's MachineIdle calls
// nothing but cpu_number and mach_absolute_time (ADR-0002 §8 H7). It takes no locks, never allocates, uses no
// floating point and copies no structs (no compiler-generated memcpy/memset).
//
// Facts:
//  - xnu (25G241, ADR-0002 §3.2, §3.4): the time base is mach_absolute_time, nanoseconds on x86. rtcPop is the time
//    of the next timer pop, 0 when none is armed. The bus/interrupt delay limits are nanoseconds; DELAY_UNSET
//    (all ones, 64-bit) and 0xFFFFFFFF both mean "no limit".
//  - Target residency = 2 x exit latency (Linux's cpuidle latency_factor default, ADR-0002 §4.2).
//  - The predictor's constants (two 16-bit counters per state, halving every 32 wakes, step down while early > hit)
//    are B1's own (ADR-0002 §5.5 step 5).

#pragma once

#include <stdint.h>

#include "CStateTable.h"
#include "HotPath.h"

namespace RyzentoshCPUModel {

constexpr uint64_t kLimitNone = UINT64_MAX;
constexpr uint64_t kInitialLimitNs = kLimitNone;   // until a setter stores a limit
constexpr uint64_t kDelayUnset = UINT64_MAX;       // xnu's DELAY_UNSET
constexpr uint64_t kDelayUnset32 = 0xFFFFFFFFu;
constexpr uint64_t kResidencyFactor = 2;
constexpr uint8_t kPredictorWindow = 32;           // wakes between two halvings
constexpr uint16_t kCounterMax = 0xFFFF;

constexpr RCPU_HOT_INLINE uint64_t normalizedLimitNs(uint64_t v) {
	return (v == kDelayUnset || v == kDelayUnset32) ? kLimitNone : v;
}

// min(maxBusDelay, maxIntDelay), with "unset" as no limit.
constexpr RCPU_HOT_INLINE uint64_t effectiveLimitNs(uint64_t busNs, uint64_t intrNs) {
	uint64_t b = normalizedLimitNs(busNs);
	uint64_t i = normalizedLimitNs(intrNs);
	return b < i ? b : i;
}

// The time until the next timer pop: unbounded when none is armed, 0 when it is due.
constexpr RCPU_HOT_INLINE uint64_t idleBudgetNs(uint64_t rtcPop, uint64_t now) {
	if (rtcPop == 0)
		return kLimitNone;
	return rtcPop <= now ? 0 : rtcPop - now;
}

struct IdleState {
	uint8_t acpiType;
	uint64_t exitLatencyNs;
	uint64_t residencyNs;
};

// From a parsed (latency-sorted) table. Returns the number of states written. Not on the hot path.
inline uint32_t buildIdleStates(const CStateTable &table, IdleState (&out)[kMaxCStates]) {
	uint32_t n = table.count < kMaxCStates ? table.count : kMaxCStates;
	for (uint32_t i = 0; i < n; i++) {
		out[i].acpiType = table.states[i].acpiType;
		out[i].exitLatencyNs = static_cast<uint64_t>(table.states[i].latencyUs) * 1000;
		out[i].residencyNs = out[i].exitLatencyNs * kResidencyFactor;
	}
	return n;
}

struct Predictor {
	uint16_t hit[kMaxCStates];
	uint16_t early[kMaxCStates];
	uint8_t wakes;
};

// The index of the state to enter. `states` is sorted by exit latency (buildIdleStates over a parsed table), count
// >= 1. Index 0 is always allowed, whatever the limit and budget: the gate makes it a type-1 state (ensureHaltC1,
// ADR-0002 §12 item 31), what the kernel does without B1, so the maxType-2 re-run never returns type 3. Otherwise the
// deepest state with acpiType <= maxType, exit latency <= limit and target residency <= budget; then, while that is a
// type-2/3 state the predictor calls early (early > hit), the next shallower state with acpiType <= maxType.
// maxType is 3, or 2 for the re-run after BM_STS was seen set (ADR-0002 §5.5 step 6).
RCPU_HOT_INLINE uint32_t selectState(const IdleState *states, uint32_t count, uint64_t budgetNs, uint64_t limitNs,
                                     const Predictor &p, uint8_t maxType) {
	if (count > kMaxCStates)
		count = kMaxCStates;
	uint32_t c = 0;
	for (uint32_t i = count; i-- > 1;) {
		const IdleState &s = states[i];
		if (s.acpiType <= maxType && s.exitLatencyNs <= limitNs && s.residencyNs <= budgetNs) {
			c = i;
			break;
		}
	}
	while (c > 0 && states[c].acpiType >= 2 && p.early[c] > p.hit[c]) {
		do {
			c--;
		} while (c > 0 && states[c].acpiType > maxType);
	}
	return c;
}

// After a wake from state s that idled idleNs: early if it woke before the target residency, else a hit. Every
// kPredictorWindow wakes all counters are halved, so none reaches 2 * kPredictorWindow.
RCPU_HOT_INLINE void recordWake(Predictor &p, uint32_t s, uint64_t idleNs, const IdleState *states) {
	if (s >= kMaxCStates)
		return;
	uint16_t &counter = idleNs < states[s].residencyNs ? p.early[s] : p.hit[s];
	if (counter < kCounterMax)
		counter++;
	if (++p.wakes >= kPredictorWindow) {
		for (uint32_t k = 0; k < kMaxCStates; k++) {
			p.hit[k] = static_cast<uint16_t>(p.hit[k] >> 1);
			p.early[k] = static_cast<uint16_t>(p.early[k] >> 1);
		}
		p.wakes = 0;
	}
}

} // namespace RyzentoshCPUModel
