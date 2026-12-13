// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The kernel side of the B1 gate: the PmPlatform hooks over IOKit, IOACPIFamily and the kernel KPIs
// (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.2-§5.3, §5.7, §7, §12), and the worker that runs
// runPmGate with them. The gate's logic stays in src/model/PmGate.*, host-tested; this file only makes the calls.

#pragma once

#include <IOKit/IOService.h>

namespace RcpuPm {

// start() (§5.2): the single-instance claim, CStatesPhase, then retain + kernel_thread_start(worker) +
// thread_deallocate. False only when another instance holds the claim; a thread that can't start is a published
// refusal and still returns true.
bool startPm(IOService *service, thread_continue_t worker);

// The worker's body (§5.2-§5.3, §7): allocates its workspace, runs the gate, publishes the report, registers the
// sysctl subtree after a registration, and releases every object it took. The caller releases the service's retain.
void runPmWorker(IOService *service);

// CStates for ioreg (§5.7), built from the published blocks when asked; NULL before §5.3 step 10 or without memory.
OSDictionary *copyCStatesDictionary();

// machdep.ryzentosh.cpu.cstate (§5.7). Only after registration; never unregistered. The parent machdep.ryzentosh.cpu
// is the main kext's (../kext/SysctlParents.h): registered when its RyzentoshCPUSysctl service is published, now or
// later, never if it isn't (fail closed, one log line). Doesn't block.
void registerPmSysctls();

} // namespace RcpuPm
