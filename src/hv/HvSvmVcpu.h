// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A vCPU on SVM: its kernel objects and the run loop behind thread traps 0 and 1 (ADR-0004 §4.8-§4.10; criterion 4;
// M2b items 2d2 and 2d3). HvCore.cpp owns the vCPU and calls these; HvSvmVcpu.cpp's header comment has the rules.

#pragma once

#include <stdint.h>

#include "HvObjects.h"

namespace RcpuHv {

// start(): the CPU facts the run loop needs and the global all-ones I/O permission map. False: this CPU can't run a
// guest here (no NPT, NRIP save or XSAVE, or no memory); vm_create then answers HV_ERROR (svmRunReady).
bool svmRunInit(uint64_t tscHz);
bool svmRunReady();
void svmRunFree();

// The vCPU's SVM objects: the guest and host VMCB pages, the MSR permission map (every MSR intercepted until thread
// trap 10), the host and guest XSAVE areas (64-byte aligned, never on the stack), the deadline thread_call. Built
// before the vCPU is published; NULL: no memory, nothing left behind. Writes the initial FP image into the vCPU's RW
// and RO FP areas and the initial MSR cache (HvMsrCache.h) into its RW and RO slots.
HvSvmState *svmStateAlloc(HvVcpu *v);
// Cancels the thread_call, waiting out a callout already running, then frees everything. Interrupts on; never from
// the run loop.
void svmStateFree(HvSvmState *s);

// Thread traps 0 (until false) and 1 (until true, deadline: absolute mach time). The caller pinned the VM.
uint32_t svmRun(HvVcpu *v, bool until, uint64_t deadline);

// Thread traps 3 and 4 (managed MSR on/off) and 10 (set_msr_access): the model's answer (HvMsr.h, HvMsrCache.h),
// then the index's MSR permission bits. On the vCPU's own thread, never during its run.
uint32_t svmMsrTrap(HvVcpu *v, uint32_t index, uint64_t arg);

// Task trap 13: the vCPUs in `mask` whose kick bits the caller just set, and that are in guest mode, take an IPI
// (mp_cpus_kick). The caller holds vm->lock.
void svmKick(HvVm *vm, uint64_t mask);

} // namespace RcpuHv
