// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// SVM on the host CPUs (ADR-0004 §4.6; criterion 5; src/model/HvSvmEnable.h; amdhv svm/SVM.cpp @ 627b9f1,
// PROVENANCE.md). A global refcount over VM lifetime: hvSvmVmCreated turns EFER.SVME on and loads VM_HSAVE_PA on every
// CPU (one rendezvous) for the first VM, hvSvmVmDestroyed turns it off everywhere after the last, so EFER.SVME is 0 on
// every CPU while no VM exists. No kernel hook runs on a CPU that comes online or wakes, so hvSvmEnsureThisCpu runs
// before every VMRUN, with interrupts off: each MSR is read and written only if it differs. The sleep epoch changes at
// every suspend and resume: a vCPU whose VMCB was last valid in another epoch drops its clean bits and its ASID.
// Changes from amdhv: no eager enable at start and no boot-arg; the refcount; the host save pages are allocated once,
// at the first enable, and kept for the kext's life (it never unloads once traps are registered).

#pragma once

#include <stdint.h>

namespace RcpuHv {

// Allocates the host save pages (once) and counts the VM; enables SVM on every CPU for the first. False: nothing
// counted (no memory, or a CPU refused EFER.SVME).
bool hvSvmVmCreated();
// Uncounts the VM; disables SVM on every CPU after the last.
void hvSvmVmDestroyed();
// Before VMRUN, interrupts off. False: this CPU has no host save page (more CPUs than at the first enable).
bool hvSvmEnsureThisCpu(uint64_t *hsavePa);
// The suspend and resume callbacks.
void hvSvmNoteSuspend();
void hvSvmNoteResume();
uint64_t hvSvmSleepEpoch();

} // namespace RcpuHv
