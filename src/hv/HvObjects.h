// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The VM and vCPU objects HvCore.cpp owns and the run loop (HvSvmVcpu.cpp) uses (ADR-0004 §4.5). Lifetimes and locks
// are HvCore.cpp's (its header comment).

#pragma once

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>

#include "../model/HvLimits.h"
#include "../model/HvVcpuIf.h"
#include "HvMem.h"

namespace RcpuHv {

struct HvSvmState;   // HvSvmVcpu.h

struct HvVm;

// Once its VM is torn down a vCPU's rw, ro and roPage point into freed regions: anything that touches them (the
// thread traps here; dispatch, preempt and the run loop in 2d) must pin the VM first (vcpuPin) or check dying.
struct HvVcpu {
	HvVm *vm;
	uint32_t id;
	uint8_t *rw;   // this vCPU's RW slot (kernel address)
	uint8_t *ro;   // its RO slot
	uint8_t *roPage;
	uint64_t options;
	uint32_t space;
	uint64_t apicGpa;
	uint32_t apicSpace;
	volatile uint8_t debugState;   // volatile_state(HV_DEBUG_STATE): the thread has host debug state
	volatile uint8_t flushRequested;   // vcpu_invalidate_tlb: the next entry flushes this vCPU's ASID (HvNpt.h)
	uint64_t vmcs[RyzentoshCPUModel::kHvSlotCount];   // the kernel's copy of every VMCS slot (the run loop keeps it in step with the VMCB)
	uint64_t drs[5];               // DR0-3, DR6
	HvSvmState *svm;               // the SVM objects (HvSvmVcpu.h), built before the vCPU is published
};

struct HvVm {
	// gTargetLock.
	uint32_t refs;
	uint32_t inFlight;
	bool dying;
	bool tornDown;
	// Set at creation, read-only after.
	uint32_t id;
	IOLock *lock;
	IOBufferMemoryDescriptor *rwMd;
	IOBufferMemoryDescriptor *roMd;
	IOMemoryMap *rwMap;
	IOMemoryMap *roMap;
	IOMemoryMap *commMap;
	uint8_t *rw;
	uint8_t *ro;
	RyzentoshCPUModel::HvVcpuIfLayout layout;
	uint64_t caps[RyzentoshCPUModel::kHvCapCount];
	uint64_t flags;
	uint32_t mitigations;
	// lock.
	uint64_t vcpuUsed;
	HvVcpu *vcpus[RyzentoshCPUModel::kHvVcpuMax];
	uint64_t spaceFree;
	uint64_t spaceReserved;   // ids a space_create holds until its copyout is done (hvSpaceReserve)
	HvSpaceMem *spaces[RyzentoshCPUModel::kHvMaxSpaces];   // [0] from creation; the others with their id
	// Atomics.
	volatile uint64_t guestCpus;   // CPUs that may be in guest mode for this VM (2d's run loop; HvMem.h)
	uint64_t kickMask;   // task trap 13 (vm+0x28 on AppleHV): the run loop takes its bit (2d)
};

} // namespace RcpuHv
