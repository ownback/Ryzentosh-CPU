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
//  - The predictor's constants (a 2-bit saturating miss counter per state, step down while it is >= 2) are B1's own
//    (ADR-0002 §5.5 step 5, revision 4, §12 item 35).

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
constexpr uint8_t kMissMax = 3;                    // a 2-bit saturating counter
constexpr uint8_t kMissStepDown = 2;               // a state whose counter is at least this is stepped over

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

// Per CPU: one miss counter per state, 0..kMissMax. miss[0] is never used (state 0 is always allowed). All zero
// means "every state allowed", so a zeroed block is a valid boot state.
struct Predictor {
	uint8_t miss[kMaxCStates];
};

// Why the candidate isn't the deepest state (§5.7 BudgetCapped, LimitCapped).
constexpr uint32_t kCapNone = 0;     // the candidate is the deepest state of an eligible type
constexpr uint32_t kCapBudget = 1;   // the next deeper eligible state's target residency is over the budget
constexpr uint32_t kCapLimit = 2;    // the next deeper eligible state's exit latency is over the limit

// Step 4, the candidate: the index of the deepest state with acpiType <= maxType, exit latency <= limit and target
// residency <= budget. `states` is sorted by exit latency (buildIdleStates over a parsed table), count >= 1. Index 0
// is always allowed, whatever the limit and budget: the gate makes it a type-1 state not entered by MWAIT
// (ensureHaltC1, ADR-0002 §12 items 31 and 36), what the kernel does without B1. `cap` says why the next deeper state of an eligible type was passed over: its
// latency (kCapLimit, checked first) or its residency (kCapBudget); kCapNone if there is none. maxType is 3, or 2 for
// the re-run after BM_STS was seen set (ADR-0002 §5.5 step 6).
RCPU_HOT_INLINE uint32_t candidateState(const IdleState *states, uint32_t count, uint64_t budgetNs, uint64_t limitNs,
                                        uint8_t maxType, uint32_t &cap) {
	if (count > kMaxCStates)
		count = kMaxCStates;
	cap = kCapNone;
	for (uint32_t i = count; i-- > 1;) {
		const IdleState &s = states[i];
		if (s.acpiType > maxType)
			continue;
		if (s.exitLatencyNs > limitNs)
			cap = kCapLimit;
		else if (s.residencyNs > budgetNs)
			cap = kCapBudget;
		else
			return i;
	}
	return 0;
}

// Step 5: from candidate c, while the state's miss counter is >= kMissStepDown, the next shallower state with
// acpiType <= maxType; never below state 0. The states stepped over are (result, c] with acpiType <= maxType.
RCPU_HOT_INLINE uint32_t predictState(const IdleState *states, uint32_t c, const Predictor &p, uint8_t maxType) {
	uint32_t s = c < kMaxCStates ? c : 0;
	while (s > 0 && p.miss[s] >= kMissStepDown) {
		do {
			s--;
		} while (s > 0 && states[s].acpiType > maxType);
	}
	return s;
}

// Steps 4-5 together, for callers that don't need the candidate or the cap.
RCPU_HOT_INLINE uint32_t selectState(const IdleState *states, uint32_t count, uint64_t budgetNs, uint64_t limitNs,
                                     const Predictor &p, uint8_t maxType) {
	uint32_t cap;
	return predictState(states, candidateState(states, count, budgetNs, limitNs, maxType, cap), p, maxType);
}

// ---- One MachineIdle entry (§5.5 steps 4-6, §5.7 counters) ------------------------------------------------------

// A §5.7 counter: single writer (its own CPU), read with relaxed loads elsewhere, so a relaxed store of the sum keeps
// readers from ever seeing a torn value.
RCPU_HOT_INLINE void idleCounterAdd(uint64_t &counter, uint64_t v) {
	__atomic_store_n(&counter, __atomic_load_n(&counter, __ATOMIC_RELAXED) + v, __ATOMIC_RELAXED);
}

// The states step 5 stepped over going from candidate c down to s: (s, c] with acpiType <= maxType, as a bitmask
// (bit k = state k; a scalar, not a stack array, §12 item 6).
RCPU_HOT_INLINE uint32_t stepDownMask(const IdleState *states, uint32_t c, uint32_t s, uint8_t maxType) {
	uint32_t mask = 0;
	for (uint32_t k = s + 1; k <= c && k < kMaxCStates; k++)
		if (states[k].acpiType <= maxType)
			mask |= 1u << k;
	return mask;
}

// §5.7 PredictorStepDowns: one count for each state in mask.
template <typename Counters>
RCPU_HOT_INLINE void countStepDowns(Counters &c, uint32_t mask) {
	for (uint32_t k = 1; k < kMaxCStates; k++)
		if ((mask & (1u << k)) != 0)
			idleCounterAdd(c.stepDowns[k], 1);
}

// §5.7 BudgetCapped / LimitCapped, from step 4's cap reason.
template <typename Counters>
RCPU_HOT_INLINE void countCap(Counters &c, uint32_t cap) {
	if (cap == kCapBudget)
		idleCounterAdd(c.budgetCapped, 1);
	else if (cap == kCapLimit)
		idleCounterAdd(c.limitCapped, 1);
}

// The choice of one MachineIdle entry, in its order: the step-4 candidate over all types (its cap reason counted),
// the step-5 predictor step-down, and, where that lands on a type-3 state and bmActive() says BM_STS was set, step 6:
// bmDemotions counted and the choice re-run over types 1 and 2. Every state stepped over by either choice is counted
// once per entry (review N1). Returns the state to enter; cand is the first (maxType 3) candidate, which recordWake
// takes after the wake. `count` >= 1.
// Counters has stepDowns[kMaxCStates], budgetCapped, limitCapped, bmDemotions and predictor (PmCpuCounters, PmGate.h).
// BmActive is called at most once, only for a type-3 choice; in the kext it reads and clears BM_STS (PmIdle.cpp), so
// its operator() must be RCPU_HOT_INLINE too.
template <typename Counters, typename BmActive>
RCPU_HOT_INLINE uint32_t chooseIdleState(const IdleState *states, uint32_t count, uint64_t budgetNs, uint64_t limitNs,
                                         Counters &c, BmActive &bmActive, uint32_t &cand) {
	uint32_t cap;
	cand = candidateState(states, count, budgetNs, limitNs, 3, cap);   // steps 3-4
	countCap(c, cap);
	uint32_t s = predictState(states, cand, c.predictor, 3);           // step 5
	uint32_t stepped = stepDownMask(states, cand, s, 3);
	if (states[s].acpiType == 3 && bmActive()) {                         // step 6
		idleCounterAdd(c.bmDemotions, 1);
		const uint32_t cand2 = candidateState(states, count, budgetNs, limitNs, 2, cap);
		s = predictState(states, cand2, c.predictor, 2);
		stepped |= stepDownMask(states, cand2, s, 2);   // review N1: a state stepped over twice counts once
	}
	countStepDowns(c, stepped);
	return s;
}

// After a wake that idled idleNs, entered with step-4 candidate c (of the first, maxType-3 choice; not the state
// entered): every state 1..c is judged on idleNs, whether it was entered or not. A miss (idleNs below its target
// residency) counts up, a hit counts down, saturating at 0 and kMissMax.
RCPU_HOT_INLINE void recordWake(Predictor &p, uint32_t c, uint64_t idleNs, const IdleState *states) {
	if (c >= kMaxCStates)
		return;
	for (uint32_t s = 1; s <= c; s++) {
		uint8_t m = p.miss[s];
		if (idleNs < states[s].residencyNs) {
			if (m < kMissMax)
				m++;
		} else if (m > 0) {
			m--;
		}
		p.miss[s] = m;
	}
}

} // namespace RyzentoshCPUModel
