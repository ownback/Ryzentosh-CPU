// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// MachineIdle and the latency setters (ADR-0002 §5.4-§5.6). The rules of §5.5, which the H7 audit checks on the
// binary: IF=0 on entry and on return; no lock, no allocation, no log; no call but cpu_number and mach_absolute_time;
// no stack array (§12 item 6: the stack protector would add ___stack_chk_fail); no struct copy or zeroing (no
// compiler-generated memcpy/memset). Every model helper used here is RCPU_HOT_INLINE.
//
// Facts (besides PmIdle.h's):
//  - HLT with interrupts: `sti; hlt; cli`, exactly the kernel's own default in machine_idle (RE note §4).
//  - MONITOR (EAX = address, ECX = 0, EDX = 0), then MWAIT (EAX = hint, ECX bit 0 = treat masked interrupts as break
//    events) (Intel SDM vol. 2, MONITOR/MWAIT; AMD APM vol. 3). With IF=0 and ECX = 1, a pending interrupt ends
//    MWAIT and is taken at machine_idle's own sti.
//  - An ACPI SystemIO C-state is entered by a byte read of its port (ACPI 6.5 §8.4.2.1; ADR-0002 §4.2).
//  - PM1 status is a 16-bit register; BM_STS is bit 4 and is write-1-to-clear (ACPI 6.5 §4.8.3.1).

#include "PmIdle.h"

extern "C" int cpu_number(void);
extern "C" uint64_t mach_absolute_time(void);

using namespace RyzentoshCPUModel;

namespace RcpuPm {

PmBlocks gPmBlocks;   // zero until published: constant-initialized, no static initializer
namespace {
bool gPublished;
} // namespace

void publishPmBlocks(const PmBlocks &b) {
	gPmBlocks.limits = b.limits;
	gPmBlocks.tables = b.tables;
	gPmBlocks.tableCount = b.tableCount;
	gPmBlocks.firstBlock = b.firstBlock;
	gPmBlocks.blockStride = b.blockStride;
	gPmBlocks.lineBytes = b.lineBytes;
	gPmBlocks.cpuCount = b.cpuCount;
	gPmBlocks.bytesUsed = b.bytesUsed;
	__atomic_store_n(&gPublished, true, __ATOMIC_RELEASE);
}

bool pmBlocksPublished() { return __atomic_load_n(&gPublished, __ATOMIC_ACQUIRE); }

void readCpuCounters(uint32_t cpu, PmCpuSnapshot &out) {
	for (uint32_t s = 0; s < kMaxCStates; s++)
		out.usage[s] = out.timeNs[s] = out.stepDowns[s] = 0;
	out.budgetCapped = out.limitCapped = out.bmDemotions = 0;
	if (!pmBlocksPublished() || cpu >= gPmBlocks.cpuCount)
		return;
	const PmCpuCounters *c = pmCpuCounters(gPmBlocks, cpu);
	for (uint32_t s = 0; s < kMaxCStates; s++) {
		out.usage[s] = __atomic_load_n(&c->usage[s], __ATOMIC_RELAXED);
		out.timeNs[s] = __atomic_load_n(&c->timeNs[s], __ATOMIC_RELAXED);
		out.stepDowns[s] = __atomic_load_n(&c->stepDowns[s], __ATOMIC_RELAXED);
	}
	out.budgetCapped = __atomic_load_n(&c->budgetCapped, __ATOMIC_RELAXED);
	out.limitCapped = __atomic_load_n(&c->limitCapped, __ATOMIC_RELAXED);
	out.bmDemotions = __atomic_load_n(&c->bmDemotions, __ATOMIC_RELAXED);
}

namespace {

// ---- The instructions (each one asm statement; nothing here calls) ----------------------------------------------

RCPU_HOT_INLINE void haltWithInterrupts() { asm volatile("sti; hlt; cli" ::: "memory"); }

RCPU_HOT_INLINE void monitorLine(const void *line) {
	asm volatile("monitor" : : "a"(line), "c"(0u), "d"(0u) : "memory");
}

RCPU_HOT_INLINE void mwaitHint(uint32_t hint) { asm volatile("mwait" : : "a"(hint), "c"(1u) : "memory"); }

RCPU_HOT_INLINE uint8_t inByte(uint16_t port) {
	uint8_t v;
	asm volatile("inb %w1, %b0" : "=a"(v) : "Nd"(port) : "memory");
	return v;
}

RCPU_HOT_INLINE uint16_t inWord(uint16_t port) {
	uint16_t v;
	asm volatile("inw %w1, %w0" : "=a"(v) : "Nd"(port) : "memory");
	return v;
}

RCPU_HOT_INLINE void outWord(uint16_t port, uint16_t v) {
	asm volatile("outw %w0, %w1" : : "a"(v), "Nd"(port) : "memory");
}

// ---- The steps of §5.5 ----------------------------------------------------------------------------------------------

constexpr uint16_t kBmSts = 1u << 4;

// Step 6, type 3 only: BM_STS on PM1a, and PM1b if present. Where it is set, it is cleared by writing 1 to bit 4
// alone (write-1-to-clear: the other status bits are untouched).
RCPU_HOT_INLINE bool busMasterActive(const PmIdleTable &t) {
	bool active = false;
	if (t.bmStatusPortA != 0 && (inWord(t.bmStatusPortA) & kBmSts) != 0) {
		outWord(t.bmStatusPortA, kBmSts);
		active = true;
	}
	if (t.bmStatusPortB != 0 && (inWord(t.bmStatusPortB) & kBmSts) != 0) {
		outWord(t.bmStatusPortB, kBmSts);
		active = true;
	}
	return active;
}

// "Entering it", IF=0 throughout except HLT's own sti/cli window.
RCPU_HOT_INLINE void enterState(const CState &s, const void *monitor) {
	switch (s.method) {
	case CStateMethod::Mwait:
		monitorLine(monitor);
		mwaitHint(static_cast<uint32_t>(s.address));   // the parser keeps only hints that fit 32 bits
		break;
	case CStateMethod::Port:
		(void)inByte(static_cast<uint16_t>(s.address));   // the parser keeps only ports 1..0xFFFF
		break;
	case CStateMethod::Halt:
	default:
		haltWithInterrupts();
		break;
	}
}

// Single writer (its own CPU); a relaxed store so that the readers' relaxed loads never see a torn value.
RCPU_HOT_INLINE void counterAdd(uint64_t &counter, uint64_t v) {
	__atomic_store_n(&counter, __atomic_load_n(&counter, __ATOMIC_RELAXED) + v, __ATOMIC_RELAXED);
}

// §5.7 PredictorStepDowns: one count for each state step 5 stepped over going from candidate cand to s.
RCPU_HOT_INLINE void countStepDowns(PmCpuCounters &c, const PmIdleTable &t, uint32_t cand, uint32_t s,
                                    uint8_t maxType) {
	for (uint32_t k = s + 1; k <= cand && k < kMaxCStates; k++)
		if (t.idle[k].acpiType <= maxType)
			counterAdd(c.stepDowns[k], 1);
}

} // namespace

} // namespace RcpuPm

using namespace RcpuPm;

extern "C" uint64_t rcpu_pm_machine_idle(uint64_t maxIdleDurationNs) {
	(void)maxIdleDurationNs;   // always 0x7FFFFFFFFFFFFFFF from machine_idle; the budget comes from rtcPop
	const PmBlocks &b = gPmBlocks;
	const uint32_t cpu = static_cast<uint32_t>(cpu_number());
	if (cpu >= b.cpuCount) {   // not a CPU the gate saw: the kernel's own default
		haltWithInterrupts();
		return 0;
	}
	const PmCpuHeader *h = pmCpuHeader(b, cpu);
	PmCpuCounters *c = pmCpuCounters(b, cpu);
	const PmIdleTable *t = h->table;
	const uint64_t start = mach_absolute_time();
	uint32_t s = 0;
	uint32_t cand = 0;   // the step-4 candidate of the first choice: the predictor is updated up to it
	if (t == nullptr) {
		// No usable _CST for this CPU (§12 item 12): the kernel's hlt, counted as state 0.
		haltWithInterrupts();
	} else {
		const uint64_t budget = idleBudgetNs(lcpuRtcPop(h->lcpu), start);   // step 1
		const uint64_t limit = latencyLimitNs(*b.limits);                    // step 2
		uint32_t cap;
		cand = candidateState(t->idle, t->count, budget, limit, 3, cap);     // steps 3-4
		if (cap == kCapBudget)
			counterAdd(c->budgetCapped, 1);
		else if (cap == kCapLimit)
			counterAdd(c->limitCapped, 1);
		s = predictState(t->idle, cand, c->predictor, 3);                     // step 5
		countStepDowns(*c, *t, cand, s, 3);
		if (t->idle[s].acpiType == 3 && busMasterActive(*t)) {                // step 6
			counterAdd(c->bmDemotions, 1);
			const uint32_t cand2 = candidateState(t->idle, t->count, budget, limit, 2, cap);
			s = predictState(t->idle, cand2, c->predictor, 2);
			countStepDowns(*c, *t, cand2, s, 2);
		}
		enterState(t->states[s], pmMonitorLine(b, cpu));
	}
	const uint64_t end = mach_absolute_time();
	const uint64_t idleNs = end > start ? end - start : 0;
	counterAdd(c->usage[s], 1);
	counterAdd(c->timeNs[s], idleNs);
	if (t != nullptr)
		recordWake(c->predictor, cand, idleNs, t->idle);
	return 0;
}

// §5.6, §12 item 7: one atomic store or load each, on the limits line step 10 initialised to "none".
extern "C" void rcpu_pm_set_max_bus_delay(uint64_t ns) { latencySetBus(*gPmBlocks.limits, ns); }
extern "C" uint64_t rcpu_pm_get_max_bus_delay(void) { return latencyGetBus(*gPmBlocks.limits); }
extern "C" void rcpu_pm_set_max_int_delay(uint64_t ns) { latencySetInt(*gPmBlocks.limits, ns); }
extern "C" uint64_t rcpu_pm_get_max_int_delay(void) { return latencyGetInt(*gPmBlocks.limits); }

namespace RcpuPm {

namespace {
constexpr PmDispatchTable kPmDispatch =
	makeDispatchTable(rcpu_pm_machine_idle, rcpu_pm_set_max_bus_delay, rcpu_pm_get_max_bus_delay,
	                  rcpu_pm_set_max_int_delay, rcpu_pm_get_max_int_delay);
} // namespace

const PmDispatchTable &pmDispatchTable() { return kPmDispatch; }

} // namespace RcpuPm
