// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// B1's hot path in the kext (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.4-§5.6, §12 items 6-7, 13):
// the dispatch table B1 registers, MachineIdle, the four latency setters and getters, and the published block layout
// they work on. No IOKit here: this file and PmIdle.cpp include only the model, so their freestanding build can be
// checked anywhere.
//
// Facts (25G241, docs/LLMs/re/B1-pm-interfaces.md §3-§4, §7):
//  - machine_idle calls MachineIdle with IF=0 and ignores its return value; MachineIdle must return with IF=0.
//  - The setters are live from pmKextRegister on, before initComplete, and may run concurrently (one at IF=0 in
//    machine_idle's early-limit replay, one at IF=1 under IOService's latency lock).
//  - cpu_number reads %gs:0x20; mach_absolute_time is a tail jump into the lock-free __rtc_nanotime_read (its seqlock
//    retry loop has no iteration bound, but is bounded in practice by one writer section).

#pragma once

#include <stdint.h>

#include "../model/PmGate.h"

namespace RcpuPm {

// The block layout of §5.3 step 10. Filled once by publishPmBlocks, which only the gate's publishBlocks hook calls
// (ADR-0002 §12 item 32), before step 12 makes the setters reachable, and read-only afterwards (the counters and the
// limits live in the blocks, not here).
extern RyzentoshCPUModel::PmBlocks gPmBlocks;

// Copies the layout field by field (no struct copy, so no memcpy) and marks it published (release).
void publishPmBlocks(const RyzentoshCPUModel::PmBlocks &blocks);
// True once publishPmBlocks ran (acquire): the tables and counters may be read.
bool pmBlocksPublished();

// The registered table (§5.4): MachineIdle and the four setters/getters, every other field NULL. A constant object in
// the kext's wired data.
const RyzentoshCPUModel::PmDispatchTable &pmDispatchTable();

// One CPU's counters (§5.7), as readCpuCounters copies them.
struct PmCpuSnapshot {
	uint64_t usage[RyzentoshCPUModel::kMaxCStates];
	uint64_t timeNs[RyzentoshCPUModel::kMaxCStates];
	uint64_t stepDowns[RyzentoshCPUModel::kMaxCStates];
	uint64_t budgetCapped;
	uint64_t limitCapped;
	uint64_t bmDemotions;
};

// The counters of one CPU, read with relaxed loads (each is written only by its own CPU); all zero before the blocks
// are published or for a CPU beyond them. Outside the hot path.
void readCpuCounters(uint32_t cpu, PmCpuSnapshot &out);

} // namespace RcpuPm

// The five dispatch fields. C linkage, so the H7 audit (round C) finds them by name.
extern "C" {
uint64_t rcpu_pm_machine_idle(uint64_t maxIdleDurationNs);
void rcpu_pm_set_max_bus_delay(uint64_t ns);
uint64_t rcpu_pm_get_max_bus_delay(void);
void rcpu_pm_set_max_int_delay(uint64_t ns);
uint64_t rcpu_pm_get_max_int_delay(void);
}
