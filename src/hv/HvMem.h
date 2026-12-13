// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// One guest address space: its bindings (the model, HvGuestMem.h), its nested page tables and its pinned pages
// (ADR-0004 §4.7; M2b item 2c; ruling 1 on the M2b checkpoint). HvCore.cpp serializes the calls of one space under its
// VM's lock, except memFault, which the space's own lock serializes against them.

#pragma once

#include <kern/task.h>

#include "../model/HvGuestMem.h"
#include "../model/HvMap.h"

namespace RcpuHv {

struct HvSpaceMem;

// task: the VM's task, whose pages are pinned (it outlives the VM). guestCpus: the VM's mask of CPUs that may be in
// guest mode (the run loop sets its bit before it reads the NPT generation and clears it after #VMEXIT); a removed
// translation interrupts them with mp_cpus_call before the page is released. NULL: no memory.
HvSpaceMem *memCreate(task_t task, volatile uint64_t *guestCpus);
// Unpins everything and frees the tables. No vCPU may use the space.
void memDestroy(HvSpaceMem *m);

uint64_t memRootPa(const HvSpaceMem *m);
// Bumped (before the interrupt) whenever a translation or a right goes; a vCPU that saw an older one flushes its ASID.
uint64_t memGeneration(const HvSpaceMem *m);

uint32_t memMap(HvSpaceMem *m, const RyzentoshCPUModel::HvMapPlan &plan, const RyzentoshCPUModel::HvMaxProt &max);
uint32_t memUnmap(HvSpaceMem *m, uint64_t gpa, uint64_t size);
uint32_t memProtect(HvSpaceMem *m, uint64_t gpa, uint64_t size, uint64_t prot,
                    const RyzentoshCPUModel::HvMaxProt &max);
// An NPT fault at gpa (2d's run loop): pins and enters the page, or says why not.
RyzentoshCPUModel::HvNpfResult memFault(HvSpaceMem *m, uint64_t gpa, uint8_t access);
// Copies guest memory that is already pinned (no fault-in; 2d4 reads the guest's tables and the bytes at RIP, which the
// CPU used a moment ago). False: a page in the range isn't pinned.
bool memRead(HvSpaceMem *m, uint64_t gpa, void *buf, uint32_t len);

} // namespace RcpuHv
