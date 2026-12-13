// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The backend behind the trap tables and the callbacks (ADR-0004 §4.3-§4.5, §4.11, §4.12): the VM and vCPU objects,
// the vCPU interface regions, and the traps. HvAdapter.cpp registers the tables and calls coreTrap once hvCheckTrap let a
// trap proceed.

#pragma once

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <os/log.h>

#include "../model/HvTraps.h"

namespace RcpuHv {

// start(): the registries and the global mitigation words. False: nothing is left allocated.
bool coreAlloc();
void coreFree();

// One trap, after hvCheckTrap (target may be NULL only for task trap 0).
uint32_t coreTrap(RyzentoshCPUModel::HvTrapKind kind, uint32_t index, void *target, uint64_t arg);

// The callbacks (§4.4). suspend and resume run on the boot CPU with every other CPU off: no lock is taken.
void coreThreadDestroy(void *vcpu);
void coreTaskDestroy(void *vm);
void coreVolatileState(void *vcpu, int state);
void coreSuspend();
void coreResume();

// The adapter's: the clock commpage (mapped read-only into every VM task; not retained for the caller) and the log.
__attribute__((os_returns_not_retained)) IOBufferMemoryDescriptor *commpageDescriptor();
// The commpage's tsc_base and tsc_clock_last, read consistently (hv_tsc_clock() = rdtsc - tsc_base + tsc_clock_last).
// False: no page yet, or it kept changing; the caller then uses 0 and 0 (hv_tsc_clock() = rdtsc). Any context.
bool clockRead(uint64_t *tscBase, uint64_t *clockLast);
os_log_t logHandle();

} // namespace RcpuHv
