// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H2: the idle-state choice as a pure function (ADR-0002 §5.5, §5.6).

#include <cstring>

#include "check.h"
#include "../../src/model/IdleSelect.h"
#include "../../src/model/PmGate.h"

using namespace RyzentoshCPUModel;

namespace {
constexpr uint64_t kUs = 1000;
constexpr uint64_t kXnuDelayUnset = 0xFFFFFFFFFFFFFFFFULL;   // xnu's DELAY_UNSET, independent of the header

// The BIOS 4005 table after the gate (§3.7, §12 item 36): C1 1 µs (FFH MWAIT in _CST, entered by HLT), C2 port 18 µs,
// C3 port 350 µs.
constexpr CStateTable kBench {{{1, CStateMethod::Halt, 0, 1, 0},
                               {2, CStateMethod::Port, 0x414, 18, 0},
                               {3, CStateMethod::Port, 0x415, 350, 0}},
                              3};

struct Bench {
	IdleState s[kMaxCStates];
	uint32_t n;
	Predictor p;
	Bench() {
		std::memset(this, 0, sizeof *this);
		n = buildIdleStates(kBench, s);
	}
	uint32_t pick(uint64_t budget, uint64_t limit = kLimitNone, uint8_t maxType = 3) const {
		return selectState(s, n, budget, limit, p, maxType);
	}
};
} // namespace

TEST(idle_build_states) {
	Bench b;
	CHECK_EQ(b.n, 3u);
	CHECK_EQ(b.s[0].acpiType, 1);
	CHECK_EQ(b.s[0].exitLatencyNs, 1 * kUs);
	CHECK_EQ(b.s[0].residencyNs, 2 * kUs);
	CHECK_EQ(b.s[1].exitLatencyNs, 18 * kUs);
	CHECK_EQ(b.s[1].residencyNs, 36 * kUs);
	CHECK_EQ(b.s[2].acpiType, 3);
	CHECK_EQ(b.s[2].exitLatencyNs, 350 * kUs);
	CHECK_EQ(b.s[2].residencyNs, 700 * kUs);
	// The largest _CST latency doesn't overflow.
	CStateTable big {{{2, CStateMethod::Port, 0x414, 0xFFFFFFFFu, 0}}, 1};
	IdleState s[kMaxCStates];
	CHECK_EQ(buildIdleStates(big, s), 1u);
	CHECK_EQ(s[0].exitLatencyNs, 0xFFFFFFFFULL * kUs);
	CHECK_EQ(s[0].residencyNs, 2 * 0xFFFFFFFFULL * kUs);
	// A count beyond the array is clamped.
	big.count = 99;
	CHECK_EQ(buildIdleStates(big, s), kMaxCStates);
}

TEST(idle_budget) {
	CHECK_EQ(idleBudgetNs(0, 12345), kLimitNone);     // no timer armed
	CHECK_EQ(idleBudgetNs(100, 200), 0u);             // in the past
	CHECK_EQ(idleBudgetNs(200, 200), 0u);             // now
	CHECK_EQ(idleBudgetNs(1000, 400), 600u);          // in the future
	CHECK_EQ(idleBudgetNs(kLimitNone, 0), kLimitNone - 0);
}

TEST(idle_limit) {
	CHECK_EQ(effectiveLimitNs(0xFFFFFFFFu, 0xFFFFFFFFu), kLimitNone);
	CHECK_EQ(effectiveLimitNs(kXnuDelayUnset, kXnuDelayUnset), kLimitNone);
	CHECK_EQ(effectiveLimitNs(0xFFFFFFFFu, kXnuDelayUnset), kLimitNone);
	CHECK_EQ(effectiveLimitNs(kXnuDelayUnset, 30 * kUs), 30 * kUs);
	CHECK_EQ(effectiveLimitNs(20 * kUs, 0xFFFFFFFFu), 20 * kUs);
	CHECK_EQ(effectiveLimitNs(50 * kUs, 30 * kUs), 30 * kUs);
	CHECK_EQ(effectiveLimitNs(30 * kUs, 50 * kUs), 30 * kUs);
	CHECK_EQ(effectiveLimitNs(0, 50 * kUs), 0u);
	// 0xFFFFFFFE is a real (if long) limit.
	CHECK_EQ(effectiveLimitNs(0xFFFFFFFEu, kXnuDelayUnset), 0xFFFFFFFEu);
	// The initial value is "none", the same as both setters unset.
	CHECK_EQ(kInitialLimitNs, kLimitNone);
}

TEST(idle_select_by_limit) {
	Bench b;
	CHECK_EQ(b.pick(kLimitNone, kInitialLimitNs), 2u);   // nothing set: C3
	CHECK_EQ(b.pick(kLimitNone, 500), 0u);                // below C1's 1 µs: C1 all the same
	CHECK_EQ(b.pick(kLimitNone, 0), 0u);
	CHECK_EQ(b.pick(kLimitNone, 20 * kUs), 1u);           // C2, not C3
	CHECK_EQ(b.pick(kLimitNone, 18 * kUs), 1u);           // at the exit latency: allowed
	CHECK_EQ(b.pick(kLimitNone, 18 * kUs - 1), 0u);
	CHECK_EQ(b.pick(kLimitNone, 350 * kUs), 2u);
	CHECK_EQ(b.pick(kLimitNone, 350 * kUs - 1), 1u);
	CHECK_EQ(b.pick(kLimitNone, effectiveLimitNs(0xFFFFFFFFu, kXnuDelayUnset)), 2u);
}

TEST(idle_select_by_budget) {
	Bench b;
	CHECK_EQ(b.pick(0), 0u);                // the timer is due: C1 all the same
	CHECK_EQ(b.pick(1), 0u);
	CHECK_EQ(b.pick(36 * kUs - 1), 0u);
	CHECK_EQ(b.pick(36 * kUs), 1u);         // C2's target residency
	CHECK_EQ(b.pick(700 * kUs - 1), 1u);
	CHECK_EQ(b.pick(700 * kUs), 2u);        // C3's target residency
	CHECK_EQ(b.pick(kLimitNone), 2u);
	CHECK_EQ(b.pick(idleBudgetNs(0, 5)), 2u);
	// Budget and limit together: the stricter wins.
	CHECK_EQ(b.pick(700 * kUs, 20 * kUs), 1u);
	CHECK_EQ(b.pick(40 * kUs, kLimitNone), 1u);
}

TEST(idle_select_single_state) {
	Bench b;
	b.n = 1;
	CHECK_EQ(b.pick(kLimitNone), 0u);
	CHECK_EQ(b.pick(0, 0), 0u);
	// No states at all: index 0, which the caller never uses with an empty table.
	CHECK_EQ(selectState(b.s, 0, kLimitNone, kLimitNone, b.p, 3), 0u);
}

TEST(idle_select_bm_rerun) {
	Bench b;
	CHECK_EQ(b.pick(kLimitNone, kLimitNone, 3), 2u);
	CHECK_EQ(b.pick(kLimitNone, kLimitNone, 2), 1u);   // BM_STS was set: over types 1 and 2 only
	CHECK_EQ(b.pick(kLimitNone, kLimitNone, 1), 0u);
	CHECK_EQ(b.pick(20 * kUs, kLimitNone, 2), 0u);     // the re-run still honours the budget
}

TEST(idle_candidate_cap) {
	// §5.7 BudgetCapped / LimitCapped: why the step-4 candidate isn't the deepest state.
	Bench b;
	uint32_t cap = 99;
	CHECK_EQ(candidateState(b.s, b.n, kLimitNone, kLimitNone, 3, cap), 2u);
	CHECK_EQ(cap, kCapNone);
	CHECK_EQ(candidateState(b.s, b.n, 700 * kUs - 1, kLimitNone, 3, cap), 1u);   // C3's residency over the budget
	CHECK_EQ(cap, kCapBudget);
	CHECK_EQ(candidateState(b.s, b.n, kLimitNone, 20 * kUs, 3, cap), 1u);        // C3's latency over the limit
	CHECK_EQ(cap, kCapLimit);
	// Both: the limit is checked first.
	CHECK_EQ(candidateState(b.s, b.n, 40 * kUs, 20 * kUs, 3, cap), 1u);
	CHECK_EQ(cap, kCapLimit);
	// Down to C1: the reason of the state just deeper than the candidate (C2 here).
	CHECK_EQ(candidateState(b.s, b.n, 10 * kUs, 20 * kUs, 3, cap), 0u);
	CHECK_EQ(cap, kCapBudget);
	CHECK_EQ(candidateState(b.s, b.n, kLimitNone, 10 * kUs, 3, cap), 0u);
	CHECK_EQ(cap, kCapLimit);
	// A state of an ineligible type is neither: in the maxType-2 re-run C2 is the deepest eligible state.
	CHECK_EQ(candidateState(b.s, b.n, kLimitNone, kLimitNone, 2, cap), 1u);
	CHECK_EQ(cap, kCapNone);
	CHECK_EQ(candidateState(b.s, 1, 0, 0, 3, cap), 0u);
	CHECK_EQ(cap, kCapNone);
}

TEST(idle_predictor_steps_down) {
	Bench b;
	b.p.miss[2] = 2;
	CHECK_EQ(b.pick(kLimitNone), 1u);
	b.p.miss[2] = 3;
	CHECK_EQ(b.pick(kLimitNone), 1u);
	// And on again while the next one misses too.
	b.p.miss[1] = 2;
	CHECK_EQ(b.pick(kLimitNone), 0u);
	// Never below C1, whatever miss[0] says (it is never used).
	b.p.miss[0] = 3;
	CHECK_EQ(b.pick(kLimitNone), 0u);
	// From a budget-capped candidate: only its counter and shallower ones matter.
	b.p.miss[1] = 0;
	CHECK_EQ(b.pick(40 * kUs), 1u);
	b.p.miss[1] = 2;
	CHECK_EQ(b.pick(40 * kUs), 0u);
}

TEST(idle_predictor_one_miss_does_not_step) {
	Bench b;
	b.p.miss[2] = 1;
	CHECK_EQ(b.pick(kLimitNone), 2u);
	// A missing C2 doesn't matter when C3 is the pick and isn't stepped over.
	b.p.miss[1] = 3;
	CHECK_EQ(b.pick(kLimitNone), 2u);
	CHECK_EQ(predictState(b.s, 2, b.p, 3), 2u);
	CHECK_EQ(predictState(b.s, kMaxCStates, b.p, 3), 0u);   // out of range: state 0
}

TEST(idle_predictor_with_bm_rerun) {
	Bench b;
	b.p.miss[1] = 2;
	CHECK_EQ(b.pick(kLimitNone, kLimitNone, 2), 0u);
}

TEST(idle_predictor_skips_ineligible_types) {
	// A firmware whose type-3 state is faster than its type-2 one. In the type-2 re-run, stepping down from the
	// type-2 state skips the type-3 state.
	IdleState s[3] = {{1, 1 * kUs, 2 * kUs}, {3, 10 * kUs, 20 * kUs}, {2, 20 * kUs, 40 * kUs}};
	Predictor p;
	std::memset(&p, 0, sizeof p);
	CHECK_EQ(selectState(s, 3, kLimitNone, kLimitNone, p, 2), 2u);
	p.miss[2] = 2;
	CHECK_EQ(selectState(s, 3, kLimitNone, kLimitNone, p, 2), 0u);
	CHECK_EQ(selectState(s, 3, kLimitNone, kLimitNone, p, 3), 1u);
}

TEST(idle_record_wake) {
	// Every state 1..c is judged on the idle time, entered or not; states deeper than c and state 0 are untouched.
	Bench b;
	recordWake(b.p, 2, 700 * kUs - 1, b.s);   // a miss for C3, a hit for C2
	CHECK_EQ(b.p.miss[2], 1);
	CHECK_EQ(b.p.miss[1], 0);
	recordWake(b.p, 2, 35 * kUs, b.s);        // a miss for both
	CHECK_EQ(b.p.miss[2], 2);
	CHECK_EQ(b.p.miss[1], 1);
	recordWake(b.p, 2, 700 * kUs, b.s);       // at C3's residency: a hit for both
	CHECK_EQ(b.p.miss[2], 1);
	CHECK_EQ(b.p.miss[1], 0);
	recordWake(b.p, 1, 0, b.s);               // candidate C2: C3 untouched
	CHECK_EQ(b.p.miss[2], 1);
	CHECK_EQ(b.p.miss[1], 1);
	recordWake(b.p, 0, 0, b.s);               // candidate C1: nothing to judge
	CHECK_EQ(b.p.miss[0], 0);
	CHECK_EQ(b.p.miss[1], 1);
	// Out of range: ignored.
	recordWake(b.p, kMaxCStates, 0, b.s);
	CHECK_EQ(b.p.miss[1], 1);
	CHECK_EQ(b.p.miss[2], 1);
}

TEST(idle_predictor_saturates) {
	// 0..kMissMax: misses stop at 3, hits at 0; from 3, two hits allow the state again.
	Bench b;
	for (uint32_t i = 0; i < 1000; i++)
		recordWake(b.p, 2, 0, b.s);
	CHECK_EQ(b.p.miss[1], kMissMax);
	CHECK_EQ(b.p.miss[2], kMissMax);
	CHECK_EQ(b.pick(kLimitNone), 0u);
	recordWake(b.p, 2, kLimitNone, b.s);
	CHECK_EQ(b.p.miss[2], 2);
	CHECK_EQ(b.pick(kLimitNone), 0u);
	recordWake(b.p, 2, kLimitNone, b.s);
	CHECK_EQ(b.p.miss[2], 1);
	CHECK_EQ(b.pick(kLimitNone), 2u);
	for (uint32_t i = 0; i < 1000; i++)
		recordWake(b.p, 2, kLimitNone, b.s);
	CHECK_EQ(b.p.miss[1], 0);
	CHECK_EQ(b.p.miss[2], 0);
	// Bounded under any mix.
	for (uint32_t i = 0; i < 10000; i++) {
		recordWake(b.p, i % 3, (i % 7 == 0) ? 0 : kLimitNone, b.s);
		for (uint32_t k = 0; k < kMaxCStates; k++)
			CHECK(b.p.miss[k] <= kMissMax);
	}
}

TEST(idle_bm_rerun_never_type3) {
	// The gate makes state 0 of every table type 1 (ADR-0002 §12 item 31). Then the BM_STS re-choice (maxType 2) never
	// returns a type-3 state, whatever the budget, the limit and the predictor say.
	const IdleState tables[3][3] = {
		{{1, 0, 0}, {3, 350 * kUs, 700 * kUs}, {0, 0, 0}},                              // C1, C3
		{{1, 1 * kUs, 2 * kUs}, {2, 18 * kUs, 36 * kUs}, {3, 350 * kUs, 700 * kUs}},   // the bench
		{{1, 0, 0}, {3, 10 * kUs, 20 * kUs}, {2, 20 * kUs, 40 * kUs}},                 // a type 3 faster than type 2
	};
	const uint32_t counts[3] = {2, 3, 3};
	const uint64_t budgets[6] = {0, 1 * kUs, 3 * kUs, 40 * kUs, 1000 * kUs, kLimitNone};
	const uint64_t limits[4] = {0, 1 * kUs, 20 * kUs, kLimitNone};
	uint32_t picks = 0;
	for (uint32_t t = 0; t < 3; t++)
		for (uint32_t miss = 0; miss < 8; miss++)   // every combination of "stepped over" over three states
			for (uint64_t budget : budgets)
				for (uint64_t limit : limits) {
					Predictor p;
					std::memset(&p, 0, sizeof p);
					for (uint32_t s = 0; s < 3; s++)
						p.miss[s] = (miss >> s) & 1u ? kMissStepDown : 0;
					const uint32_t c = selectState(tables[t], counts[t], budget, limit, p, 2);
					CHECK(c < counts[t]);
					CHECK(tables[t][c].acpiType <= 2);
					picks++;
				}
	CHECK_EQ(picks, 3u * 8u * 6u * 4u);
}

// ---- One MachineIdle entry: chooseIdleState, the sequence PmIdle.cpp runs (ADR-0002 §5.5 steps 3-6, §5.7) ----------

namespace {
// Step 6's BM_STS read: `set` as given, and how often it was asked.
struct FakeBm {
	bool set;
	uint32_t reads;
	bool operator()() {
		reads++;
		return set;
	}
};

struct Entry {
	IdleState s[kMaxCStates];
	uint32_t n;
	PmCpuCounters c;
	Entry(const IdleState *states = nullptr, uint32_t count = 0) {
		std::memset(this, 0, sizeof *this);
		if (states == nullptr) {
			n = buildIdleStates(kBench, s);
		} else {
			n = count;
			for (uint32_t i = 0; i < count; i++)
				s[i] = states[i];
		}
	}
	uint32_t choose(uint64_t budget, uint64_t limit, FakeBm &bm, uint32_t &cand) {
		return chooseIdleState(s, n, budget, limit, c, bm, cand);
	}
	uint64_t stepDownsTotal() const {
		uint64_t t = 0;
		for (uint32_t k = 0; k < kMaxCStates; k++)
			t += c.stepDowns[k];
		return t;
	}
};
} // namespace

TEST(idle_entry_cap_counters) {
	// Step 4's cap reason goes to its own counter: budget → BudgetCapped, limit → LimitCapped, none → neither.
	Entry e;
	FakeBm bm {false, 0};
	uint32_t cand = 99;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 2u);
	CHECK_EQ(cand, 2u);
	CHECK_EQ(e.c.budgetCapped, 0u);
	CHECK_EQ(e.c.limitCapped, 0u);
	CHECK_EQ(e.choose(700 * kUs - 1, kLimitNone, bm, cand), 1u);
	CHECK_EQ(cand, 1u);
	CHECK_EQ(e.c.budgetCapped, 1u);
	CHECK_EQ(e.c.limitCapped, 0u);
	CHECK_EQ(e.choose(kLimitNone, 20 * kUs, bm, cand), 1u);
	CHECK_EQ(e.c.budgetCapped, 1u);
	CHECK_EQ(e.c.limitCapped, 1u);
	CHECK_EQ(e.choose(40 * kUs, 20 * kUs, bm, cand), 1u);   // both: the limit wins
	CHECK_EQ(e.c.budgetCapped, 1u);
	CHECK_EQ(e.c.limitCapped, 2u);
	CHECK_EQ(e.choose(0, kLimitNone, bm, cand), 0u);
	CHECK_EQ(cand, 0u);
	CHECK_EQ(e.c.budgetCapped, 2u);
	CHECK_EQ(e.c.limitCapped, 2u);
	// The choice touches no other counter.
	CHECK_EQ(e.stepDownsTotal(), 0u);
	CHECK_EQ(e.c.bmDemotions, 0u);
	CHECK_EQ(e.c.usage[0] + e.c.usage[1] + e.c.usage[2] + e.c.timeNs[0], 0u);
	CHECK_EQ(bm.reads, 1u);   // BM_STS read only for the one type-3 choice
}

TEST(idle_entry_step_down_counters) {
	// Step 5: every state stepped over (candidate down to the state entered, eligible types only) is counted once.
	Entry e;
	FakeBm bm {false, 0};
	uint32_t cand;
	e.c.predictor.miss[2] = kMissStepDown;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 1u);
	CHECK_EQ(cand, 2u);   // the first candidate, for recordWake: C3, not the state entered
	CHECK_EQ(e.c.stepDowns[2], 1u);
	CHECK_EQ(e.c.stepDowns[1], 0u);
	e.c.predictor.miss[1] = kMissStepDown;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 0u);
	CHECK_EQ(e.c.stepDowns[2], 2u);
	CHECK_EQ(e.c.stepDowns[1], 1u);
	CHECK_EQ(e.c.stepDowns[0], 0u);   // never stepped over: state 0 is always allowed
	// A budget-capped candidate: only states up to it are stepped over.
	CHECK_EQ(e.choose(40 * kUs, kLimitNone, bm, cand), 0u);
	CHECK_EQ(e.c.stepDowns[2], 2u);
	CHECK_EQ(e.c.stepDowns[1], 2u);
	// The mask itself: (s, c], eligible types only.
	CHECK_EQ(stepDownMask(e.s, 2, 0, 3), 0x6u);
	CHECK_EQ(stepDownMask(e.s, 2, 0, 2), 0x2u);
	CHECK_EQ(stepDownMask(e.s, 2, 2, 3), 0u);
	CHECK_EQ(stepDownMask(e.s, kMaxCStates + 5, 0, 3), 0xFEu);   // a candidate beyond the array stops at its end
}

TEST(idle_entry_bm_demotion) {
	// Step 6: a type-3 choice with BM_STS set is counted in BMDemotions and re-chosen over types 1 and 2; BM_STS is
	// read only for a type-3 choice; cand stays the first candidate.
	Entry e;
	FakeBm bm {true, 0};
	uint32_t cand;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 1u);
	CHECK_EQ(cand, 2u);
	CHECK_EQ(bm.reads, 1u);
	CHECK_EQ(e.c.bmDemotions, 1u);
	CHECK_EQ(e.stepDownsTotal(), 0u);   // the BM re-choice isn't a predictor step-down
	// A C2 choice (budget) doesn't read BM_STS.
	CHECK_EQ(e.choose(40 * kUs, kLimitNone, bm, cand), 1u);
	CHECK_EQ(bm.reads, 1u);
	CHECK_EQ(e.c.bmDemotions, 1u);
	// BM_STS clear: C3, read once, nothing counted.
	bm.set = false;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 2u);
	CHECK_EQ(bm.reads, 2u);
	CHECK_EQ(e.c.bmDemotions, 1u);
	// The re-choice steps down too: C2 missing, so C1, with C2 counted.
	bm.set = true;
	e.c.predictor.miss[1] = kMissStepDown;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 0u);
	CHECK_EQ(cand, 2u);
	CHECK_EQ(e.c.bmDemotions, 2u);
	CHECK_EQ(e.c.stepDowns[1], 1u);
	CHECK_EQ(e.c.stepDowns[2], 0u);
}

TEST(idle_entry_step_down_counted_once) {
	// Review N1: a state stepped over in both the first choice and the BM_STS re-choice is counted once per entry. A
	// table whose type-3 state is faster than its type-2 one: C2 (index 2) missing, so the first choice steps from C2
	// to C3 (index 1); BM_STS is set, so the re-choice (types 1 and 2) steps from C2 again, to C1.
	const IdleState states[3] = {{1, 1 * kUs, 2 * kUs}, {3, 10 * kUs, 20 * kUs}, {2, 20 * kUs, 40 * kUs}};
	Entry e(states, 3);
	FakeBm bm {true, 0};
	uint32_t cand;
	e.c.predictor.miss[2] = kMissStepDown;
	CHECK_EQ(e.choose(kLimitNone, kLimitNone, bm, cand), 0u);
	CHECK_EQ(cand, 2u);
	CHECK_EQ(e.c.bmDemotions, 1u);
	CHECK_EQ(e.c.stepDowns[2], 1u);
	CHECK_EQ(e.c.stepDowns[1], 0u);
	CHECK_EQ(e.stepDownsTotal(), 1u);
}

// ---- The predictor in a closed loop (ADR-0002 §5.5 step 5, §12 item 35) -------------------------------------------
// Each sleep is one MachineIdle entry as PmIdle.cpp runs it: chooseIdleState (steps 3-6, BM_STS reading `bm`), "enter"
// the state for d, then recordWake with the first candidate.

namespace {
constexpr uint64_t kMs = 1000 * kUs;
constexpr uint64_t kS = 1000 * kMs;

struct Loop {
	Entry e;
	// One MachineIdle entry that idles for d with that budget and limit; BM_STS reads as set when bm. Returns the
	// state entered.
	uint32_t sleep(uint64_t d, uint64_t budget, uint64_t limit = kLimitNone, bool bm = false) {
		FakeBm probe {bm, 0};
		uint32_t cand;
		const uint32_t st = e.choose(budget, limit, probe, cand);
		recordWake(e.c.predictor, cand, d, e.s);
		return st;
	}
	// A timer sleep of d: the timer is armed 3 ms after it.
	uint32_t timerSleep(uint64_t d, uint64_t limit = kLimitNone) { return sleep(d, d + 3 * kMs, limit); }
	// Timer sleeps of d until one enters `want`: how many did not (at most `cap`).
	uint32_t sleepsUntil(uint32_t want, uint64_t d, uint64_t limit = kLimitNone, uint32_t cap = 1000) {
		uint32_t lost = 0;
		while (lost < cap && timerSleep(d, limit) != want)
			lost++;
		return lost;
	}
};
} // namespace

TEST(idle_loop_one_early_wake) {
	// D4 test 1: from the boot state, one 100 µs wake in C3 (an interrupt well before the 33 ms timer), then 30 ms
	// timer sleeps with a 33 ms budget and no limit: C3 by the 3rd sleep, and C3 from then on.
	Loop l;
	CHECK_EQ(l.sleep(100 * kUs, 33 * kMs), 2u);
	uint32_t first = 1000;
	for (uint32_t i = 0; i < 100; i++) {
		const uint32_t st = l.sleep(30 * kMs, 33 * kMs);
		if (st == 2 && first == 1000)
			first = i;
		if (first != 1000)
			CHECK_EQ(st, 2u);
	}
	CHECK(first <= 2);
}

TEST(idle_loop_burst_after_long_sleeps) {
	// D4 test 2: 500 x 5 s sleeps, then 32 interrupt wakes after 100 µs each, then 5 s sleeps: back in C3 within 2
	// sleeps (at most 2 out of C3, the 3rd in C3).
	Loop l;
	for (uint32_t i = 0; i < 500; i++)
		CHECK_EQ(l.timerSleep(5 * kS), 2u);
	uint32_t outOfC3 = 0;
	for (uint32_t i = 0; i < 32; i++)
		outOfC3 += l.sleep(100 * kUs, 5 * kS) != 2 ? 1u : 0u;
	CHECK(outOfC3 > 0);   // the burst does step C3 down
	CHECK(l.sleepsUntil(2, 5 * kS) <= 2);
	CHECK_EQ(l.timerSleep(5 * kS), 2u);
}

TEST(idle_loop_burst_c2_to_c1) {
	// D4 test 3: the same pattern one state shallower. A 20 µs latency limit makes C2 the deepest allowed state;
	// 32 wakes after 5 µs (below C2's 36 µs residency) step it down to C1; back in C2 within 2 sleeps.
	Loop l;
	const uint64_t limit = 20 * kUs;
	for (uint32_t i = 0; i < 500; i++)
		CHECK_EQ(l.timerSleep(5 * kS, limit), 1u);
	uint32_t inC1 = 0;
	for (uint32_t i = 0; i < 32; i++)
		inC1 += l.sleep(5 * kUs, 5 * kS, limit) == 0 ? 1u : 0u;
	CHECK(inC1 > 0);
	CHECK(l.sleepsUntil(1, 5 * kS, limit) <= 2);
	CHECK_EQ(l.timerSleep(5 * kS, limit), 1u);
}

TEST(idle_loop_burst_c3_and_c2_to_c1) {
	// D4 test 3, unlimited: the 5 µs wakes step both C3 and C2 down, to C1; back in C3 within 2 sleeps.
	Loop m;
	for (uint32_t i = 0; i < 500; i++)
		CHECK_EQ(m.timerSleep(5 * kS), 2u);
	uint32_t last = 2;
	for (uint32_t i = 0; i < 32; i++)
		last = m.sleep(5 * kUs, 5 * kS);
	CHECK_EQ(last, 0u);
	CHECK(m.sleepsUntil(2, 5 * kS) <= 2);
}

TEST(idle_loop_bm_sts_always_set) {
	// D4 test 4: BM_STS set before every entry: C2, never C3 (step 6 is unchanged). Once it reads clear, C3 at once.
	Loop l;
	for (uint32_t i = 0; i < 200; i++)
		CHECK_EQ(l.sleep(5 * kS, 5 * kS + 3 * kMs, kLimitNone, true), 1u);
	for (uint32_t i = 0; i < 50; i++)
		CHECK_EQ(l.sleep(30 * kMs, 33 * kMs, kLimitNone, true), 1u);
	CHECK_EQ(l.timerSleep(5 * kS), 2u);
}

TEST(idle_loop_short_sleeps_then_long) {
	// D4 test 5: a long run of short sleeps (10 µs, below C2's 36 µs residency) settles in C1; then long sleeps
	// return to C3 within 2.
	Loop l;
	uint32_t c1Tail = 0;
	for (uint32_t i = 0; i < 2000; i++) {
		const uint32_t st = l.sleep(10 * kUs, 5 * kS);
		if (i >= 1000)
			c1Tail += st == 0 ? 1u : 0u;
	}
	CHECK_EQ(c1Tail, 1000u);
	CHECK(l.sleepsUntil(2, 5 * kS) <= 2);
	CHECK_EQ(l.timerSleep(5 * kS), 2u);
}

TEST(idle_loop_wakes_not_time) {
	// Review S1 (ADR-0002 §12 item 36): the predictor counts wakes, not time. Two 10 µs interrupt wakes, then a 5 s
	// timer sleep, repeated: each cycle is two misses and one hit for C2 and C3, so their counters saturate and the 5 s
	// sleeps are spent in state 0. Nearly all idle time is in state 0. With state 0 entered by HLT (revision 5) that is
	// the kernel's own idle and power-neutral on the bench, so this documents the behaviour; it is not a defect check.
	Loop l;
	uint64_t timeIn[3] = {0, 0, 0};
	uint32_t longInState0 = 0;
	for (uint32_t i = 0; i < 100; i++) {
		timeIn[l.sleep(10 * kUs, 5 * kS)] += 10 * kUs;
		timeIn[l.sleep(10 * kUs, 5 * kS)] += 10 * kUs;
		const uint32_t st = l.timerSleep(5 * kS);
		timeIn[st] += 5 * kS;
		if (i >= 2)
			CHECK_EQ(st, 0u);   // from the third cycle on
		longInState0 += st == 0 ? 1u : 0u;
	}
	CHECK(longInState0 >= 98);
	CHECK(timeIn[0] > 0 && timeIn[2] < timeIn[0] / 50);   // under 2% of idle time in C3
	CHECK_EQ(l.e.c.predictor.miss[2], kMissMax - 1);   // each cycle ends 3 → 2, after its long sleep's hit
	// Without the short wakes, the next long sleep is still in state 0 (counter 2 → 1), the one after it in C3.
	CHECK_EQ(l.timerSleep(5 * kS), 0u);
	CHECK_EQ(l.timerSleep(5 * kS), 2u);
}
