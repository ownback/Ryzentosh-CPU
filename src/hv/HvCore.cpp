// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The VM and vCPU objects, the vCPU interface and the traps (ADR-0004 §4.3-§4.5, §4.11-§4.13; A0 Q1, Q3, Q5; A1 RE
// note Q3; criteria 4 and 5). Every answer comes from the model (src/model/Hv*.h); this file only asks the kernel.
//
// M2b items 2b and 2c: VM and vCPU creation and destruction, the regions and the info block, the address spaces and
// guest memory (HvMem.cpp), the slot cache traps (7, 11, 12), set_apic_address, invalidate_tlb, the kick mask, and the
// callbacks. 2d: thread traps 0 and 1 run the vCPU (HvSvmVcpu.cpp, whose objects are built before the vCPU is
// published and freed with it). 2e: the PIO notifier traps (task 8/9) on a per-VM xnu notifier group, which the run
// loop fires on a plain OUT; the MSR traps (thread 3/4/10) go to the vCPU's SVM objects (svmMsrTrap); vm_sync_tsc
// (task 7) publishes a VM-wide TSC (HvTsc.h; amdhv 627b9f1 tVmSyncTsc, PROVENANCE.md) that every vCPU takes at its
// next entry.
//
// Lifetime (§4.4, §4.5): a VM is the task's target. gTargetLock guards every VM's refs, inFlight and dying. A task
// trap pins the VM it re-resolves from hv_get_task_target() (the target xnu passed may be stale); vm_destroy or
// task_destroy marks it dying (whichever comes first tears it down, once: the regions, the VM table slot and the SVM
// reference, criterion 5), waits for the pinned traps, and drops the task's reference. Each vCPU holds a reference
// too: a vCPU outlives its VM as an inert object whose thread traps answer HV_ERROR until vcpu_destroy or its
// thread's thread_destroy frees it; the last reference frees the VM. xnu clears a task's or thread's target itself
// after task_destroy and thread_destroy, so the callbacks never call hv_set_*_target (which acts on the current one).
//
// Facts (25G241; KDK symbol sets): hv_set/get_task_target, hv_set/get_thread_target, hv_disable, proc_sdk, cs_valid,
// csproc_hardened_runtime in com.apple.kpi.private; copyin, copyout, sysctlbyname in com.apple.kpi.libkern;
// proc_self, proc_rele, proc_is64bit in com.apple.kpi.bsd; current_task, kernel_task in com.apple.kpi.mach;
// IOUserClient::copyClientEntitlement, IOLockSleep/Wakeup in com.apple.kpi.iokit. The SDK declares copyin and
// copyout (as checked macros); proc_sdk, cs_valid and csproc_hardened_runtime have no public prototype: xnu's.

#include "HvCore.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOUserClient.h>
#include <kern/hv_support.h>
#include <kern/task.h>
#include <sys/proc.h>
#include <sys/sysctl.h>

#include "../kext/Platform.h"
#include "../model/HvClientPolicy.h"
#include "../model/HvDeadline.h"
#include "../model/HvLimits.h"
#include "../model/HvMap.h"
#include "../model/HvMsr.h"
#include "../model/HvMitigations.h"
#include "../model/HvPio.h"
#include "../model/HvTsc.h"
#include "../model/HvVcpuIf.h"
#include "../model/HvXcr0.h"
#include "HvMem.h"
#include "HvObjects.h"
#include "HvSvmCpu.h"
#include "HvSvmVcpu.h"

using namespace RyzentoshCPUModel;

extern "C" {
uint32_t proc_sdk(proc_t p);
int cs_valid(struct proc *p);
int csproc_hardened_runtime(struct proc *p);
}

#define RCPU_HV_LOG(fmt, ...) os_log(logHandle(), "RyzentoshCPUHV: " fmt, ##__VA_ARGS__)

namespace RcpuHv {

namespace {

constexpr const char *kEntDisableMitigations = "com.apple.developer.vm.disable-mitigations";
constexpr const char *kEntAppSandbox = "com.apple.security.app-sandbox";

IOLock *gTargetLock;
HvVmTable gVmTable;            // gTargetLock
HvVm *gVms[kHvMaxVms];         // published with release stores; the suspend/resume walk reads them (2e)
uint32_t gMitSupported;
uint32_t gMitGlobal;           // kern.hv.vmx_mitigations (item 4 publishes it)
uint64_t gTimerHz;
bool gXsave;
uint32_t gXsaveEcx;

// ---- Small helpers --------------------------------------------------------------------------------------------------

inline uint64_t *rwWord(HvVcpu *v, uint32_t off) { return reinterpret_cast<uint64_t *>(v->rw + off); }

inline void setBit(uint8_t *base, uint32_t off, uint32_t bit) {
	uint64_t w;
	__builtin_memcpy(&w, base + off + (bit / 64) * 8, 8);
	w |= 1ull << (bit % 64);
	__builtin_memcpy(base + off + (bit / 64) * 8, &w, 8);
}

inline bool testBit(const uint8_t *base, uint32_t off, uint32_t bit) {
	uint64_t w;
	__builtin_memcpy(&w, base + off + (bit / 64) * 8, 8);
	return ((w >> (bit % 64)) & 1) != 0;
}

bool taskHasEntitlement(const char *name) {
	OSObject *value = IOUserClient::copyClientEntitlement(current_task(), name);
	if (value == nullptr)
		return false;
	const bool on = value != kOSBooleanFalse;   // any value but false counts (A0 Q3)
	value->release();
	return on;
}

// ---- VM lifetime ----------------------------------------------------------------------------------------------------

void vmFreeStruct(HvVm *vm) {
	if (vm->lock != nullptr)
		IOLockFree(vm->lock);
	IOFree(vm, sizeof(HvVm));
}

// Called with gTargetLock held; frees after the unlock if this was the last reference.
bool vmDropLocked(HvVm *vm) { return --vm->refs == 0; }

void vmDrop(HvVm *vm) {
	IOLockLock(gTargetLock);
	const bool last = vmDropLocked(vm);
	IOLockUnlock(gTargetLock);
	if (last)
		vmFreeStruct(vm);
}

// The regions, the table slot and the SVM reference: once per VM, after the last pinned trap left.
void vmTeardown(HvVm *vm) {
	__atomic_store_n(&gVms[vm->id], static_cast<HvVm *>(nullptr), __ATOMIC_RELEASE);
	for (HvSpaceMem *&space : vm->spaces) {
		if (space != nullptr)
			memDestroy(space);
		space = nullptr;
	}
	hv_io_notifier_grp_free(&vm->ion);
	IOMemoryMap *maps[3] = {vm->commMap, vm->roMap, vm->rwMap};
	for (IOMemoryMap *m : maps)
		if (m != nullptr)
			m->release();
	vm->commMap = vm->roMap = vm->rwMap = nullptr;
	if (vm->roMd != nullptr)
		vm->roMd->release();
	if (vm->rwMd != nullptr)
		vm->rwMd->release();
	vm->roMd = vm->rwMd = nullptr;
	vm->ro = vm->rw = nullptr;
	hvSvmVmDestroyed();
	IOLockLock(gTargetLock);
	hvVmTableFree(gVmTable, vm->id);
	IOLockUnlock(gTargetLock);
}

// Marks the VM dying (if no one did) and waits until no trap holds it. True: this caller tears it down.
bool vmClaimTeardown(HvVm *vm) {
	IOLockLock(gTargetLock);
	const bool mine = !vm->dying;
	vm->dying = true;
	while (vm->inFlight != 0)
		(void)IOLockSleep(gTargetLock, &vm->inFlight, THREAD_UNINT);
	IOLockUnlock(gTargetLock);
	return mine;
}

// A task trap's VM: the task's current target, alive, pinned. NULL: HV_NO_DEVICE (no VM, or it is going away).
HvVm *vmPin() {
	IOLockLock(gTargetLock);
	HvVm *vm = static_cast<HvVm *>(hv_get_task_target());
	if (vm != nullptr && !vm->dying)
		vm->inFlight++;
	else
		vm = nullptr;
	IOLockUnlock(gTargetLock);
	return vm;
}

// A thread trap's VM, pinned; false when it is going away (the vCPU is inert: HV_ERROR).
bool vcpuPin(HvVcpu *v) {
	IOLockLock(gTargetLock);
	const bool ok = !v->vm->dying;
	if (ok)
		v->vm->inFlight++;
	IOLockUnlock(gTargetLock);
	return ok;
}

void vmUnpin(HvVm *vm) {
	IOLockLock(gTargetLock);
	if (--vm->inFlight == 0 && vm->dying)
		IOLockWakeup(gTargetLock, &vm->inFlight, false);
	IOLockUnlock(gTargetLock);
}

// ---- vm_create (task trap 0) ----------------------------------------------------------------------------------------

struct CreateCtx {
	proc_t proc;
	uint64_t arg;
};

CreateCtx &cc(void *c) { return *static_cast<CreateCtx *>(c); }

bool pHasProc(void *c) { return cc(c).proc != nullptr; }
bool pHasEnt(void *, HvEntitlement e) { return taskHasEntitlement(hvEntitlementName(e)); }
uint32_t pSdk(void *c) { return proc_sdk(cc(c).proc); }
// Ruling 2 on the M2b checkpoint: without a linked sandbox_proc_has_sandbox, the app-sandbox entitlement decides
// (a documented deviation that matters only to apps built with an SDK <= 10.15).
bool pSandboxed(void *) { return taskHasEntitlement(kEntAppSandbox); }
int32_t pHvDisable(void *) { return __atomic_load_n(&hv_disable, __ATOMIC_RELAXED); }
bool pIs64(void *c) { return proc_is64bit(cc(c).proc) != 0; }
bool pCopyin(void *c, HvVmCreateArgs *out) {
	uint64_t a[2] = {0, 0};
	if (copyin(static_cast<user_addr_t>(cc(c).arg), a, sizeof a) != 0)
		return false;
	*out = {a[0], a[1]};
	return true;
}
bool pTaskHasVm(void *) { return hv_get_task_target() != nullptr; }

IOBufferMemoryDescriptor *regionAlloc(uint64_t bytes) {
	IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::inTaskWithOptions(
		kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, bytes, PAGE_SIZE);
	if (md != nullptr)
		bzero(md->getBytesNoCopy(), bytes);
	return md;
}

// The VM's object, regions and mappings into the calling task. NULL: HV_ERROR (nothing left behind).
HvVm *vmBuild(uint32_t id, const HvVmCreateArgs &args, uint32_t mitigations) {
	HvVm *vm = static_cast<HvVm *>(IOMallocZero(sizeof(HvVm)));
	if (vm == nullptr)
		return nullptr;
	vm->refs = 1;   // the task's
	vm->id = id;
	vm->flags = args.flags;
	vm->mitigations = mitigations;
	vm->spaceFree = kHvSpaceFreeInit;
	vm->layout = hvVcpuIfLayout(gXsave, gXsaveEcx);
	hvVmxCapWords(vm->caps);
	vm->lock = IOLockAlloc();
	vm->rwMd = regionAlloc(vm->layout.rwBytes);
	vm->roMd = regionAlloc(vm->layout.roBytes);
	IOBufferMemoryDescriptor *comm = commpageDescriptor();
	if (vm->lock != nullptr && vm->rwMd != nullptr && vm->roMd != nullptr && comm != nullptr) {
		task_t task = current_task();
		vm->rwMap = vm->rwMd->createMappingInTask(task, 0, kIOMapAnywhere);
		vm->roMap = vm->roMd->createMappingInTask(task, 0, kIOMapAnywhere | kIOMapReadOnly);
		vm->commMap = comm->createMappingInTask(task, 0, kIOMapAnywhere | kIOMapReadOnly);
		vm->spaces[0] = memCreate(task, &vm->guestCpus);
		if (hv_io_notifier_grp_alloc(&vm->ion) != KERN_SUCCESS)
			vm->ion = nullptr;
	}
	if (vm->rwMap == nullptr || vm->roMap == nullptr || vm->commMap == nullptr || vm->spaces[0] == nullptr ||
	    vm->ion == nullptr) {
		if (vm->ion != nullptr)
			hv_io_notifier_grp_free(&vm->ion);
		if (vm->spaces[0] != nullptr)
			memDestroy(vm->spaces[0]);
		IOMemoryMap *maps[3] = {vm->commMap, vm->roMap, vm->rwMap};
		for (IOMemoryMap *m : maps)
			if (m != nullptr)
				m->release();
		if (vm->roMd != nullptr)
			vm->roMd->release();
		if (vm->rwMd != nullptr)
			vm->rwMd->release();
		vmFreeStruct(vm);
		return nullptr;
	}
	vm->rw = static_cast<uint8_t *>(vm->rwMd->getBytesNoCopy());
	vm->ro = static_cast<uint8_t *>(vm->roMd->getBytesNoCopy());
	return vm;
}

uint32_t vmMitigationsFor(proc_t proc, uint64_t flags, uint32_t *word) {
	const uint32_t global = __atomic_load_n(&gMitGlobal, __ATOMIC_RELAXED);
	bool mayDisable = false;
	if ((flags & kHvVmSpecifyMitigations) != 0)
		mayDisable = taskHasEntitlement(kEntDisableMitigations) && cs_valid(proc) != 0 &&
		             csproc_hardened_runtime(proc) != 0;
	return hvVmMitigations(flags, gMitSupported, global, mayDisable, word);
}

uint32_t tVmCreate(uint64_t arg) {
	CreateCtx c = {proc_self(), arg};
	const HvVmCreatePlatform p = {&c, pHasProc, pHasEnt, pSdk, pSandboxed, pHvDisable, pIs64, pCopyin, pTaskHasVm};
	HvVmCreateArgs args = {0, 0};
	uint32_t r = hvVmCreateCheck(p, &args);
	uint32_t mitigations = 0;
	if (r == kHvSuccess)
		r = vmMitigationsFor(c.proc, args.flags, &mitigations);
	if (c.proc != nullptr)
		proc_rele(c.proc);
	if (r != kHvSuccess)
		return r;
	if (gTimerHz == 0) {
		// No TSC frequency: the info block would advertise a 0 Hz preemption timer (+0xb0). Fail closed.
		RCPU_HV_LOG("vm_create: machdep.tsc.frequency unavailable, no VM");
		return kHvError;
	}
	if (!svmRunReady())
		return kHvError;   // svmRunInit logged why (no NPT, NRIP save or XSAVE)

	uint32_t id = 0;
	IOLockLock(gTargetLock);
	r = hvVmTableAlloc(gVmTable, &id);   // 256 VMs system-wide
	IOLockUnlock(gTargetLock);
	if (r != kHvSuccess)
		return r;
	if (!hvSvmVmCreated()) {   // the first VM turns SVM on everywhere (criterion 5)
		IOLockLock(gTargetLock);
		hvVmTableFree(gVmTable, id);
		IOLockUnlock(gTargetLock);
		RCPU_HV_LOG("vm_create: SVM could not be enabled on every CPU");
		return kHvError;
	}
	HvVm *vm = vmBuild(id, args, mitigations);
	if (vm == nullptr) {
		hvSvmVmDestroyed();
		IOLockLock(gTargetLock);
		hvVmTableFree(gVmTable, id);
		IOLockUnlock(gTargetLock);
		return kHvError;
	}
	uint64_t info[kHvInfoWords];
	hvInfoBlock(info, vm->layout, vm->caps, gTimerHz, vm->rwMap->getAddress(), vm->roMap->getAddress(),
	            vm->commMap->getAddress());
	r = hvVmCreateCopyoutResult(copyout(info, static_cast<user_addr_t>(args.infoUptr), sizeof info) == 0);
	if (r == kHvSuccess) {
		// Another thread of the task may have published a VM meanwhile: one VM per task, the loser answers HV_ERROR.
		// gVms[id] goes in under the lock too: once the target is set another thread's vm_destroy may free the VM.
		IOLockLock(gTargetLock);
		if (hv_get_task_target() == nullptr) {
			__atomic_store_n(&gVms[id], vm, __ATOMIC_RELEASE);
			hv_set_task_target(vm);
		} else {
			r = kHvError;
		}
		IOLockUnlock(gTargetLock);
	}
	if (r != kHvSuccess) {
		vm->dying = true;
		vmTeardown(vm);
		vmFreeStruct(vm);
		return r;
	}
	return kHvSuccess;
}

// ---- vm_destroy (task trap 1) ---------------------------------------------------------------------------------------

uint32_t tVmDestroy() {
	IOLockLock(gTargetLock);
	HvVm *vm = static_cast<HvVm *>(hv_get_task_target());
	if (vm == nullptr || vm->dying) {
		IOLockUnlock(gTargetLock);
		return kHvNoDevice;
	}
	IOLockLock(vm->lock);
	uint32_t live = 0;
	for (uint64_t m = vm->vcpuUsed; m != 0; m &= m - 1)
		live++;
	IOLockUnlock(vm->lock);
	const uint32_t r = hvVmDestroyCheck(live);
	if (r != kHvSuccess) {
		IOLockUnlock(gTargetLock);
		return r;
	}
	vm->dying = true;
	hv_set_task_target(nullptr);
	while (vm->inFlight != 0)
		(void)IOLockSleep(gTargetLock, &vm->inFlight, THREAD_UNINT);
	IOLockUnlock(gTargetLock);
	vmTeardown(vm);
	vmDrop(vm);
	return kHvSuccess;
}

// ---- Address spaces (task traps 2, 3) ------------------------------------------------------------------------------

// The 2b/2c security ruling: the space is built privately and its id reserved (not valid to any other trap), the id is
// copied out, and only then is the space published and the id committed under the lock. A failed copyout destroys the
// private space and returns the id; nothing another thread could have seen is touched after the lock was dropped.
uint32_t tSpaceCreate(HvVm *vm, uint64_t arg) {
	IOLockLock(vm->lock);
	uint32_t id = 0;
	const uint32_t r = hvSpaceReserve(vm->spaceFree, &vm->spaceReserved, &id);
	IOLockUnlock(vm->lock);
	if (r != kHvSuccess)
		return r;
	HvSpaceMem *space = memCreate(current_task(), &vm->guestCpus);
	if (space == nullptr) {
		IOLockLock(vm->lock);
		hvSpaceAbort(&vm->spaceReserved, id);
		IOLockUnlock(vm->lock);
		return kHvNoResources;   // design: no memory for its tables (as a full table, A0)
	}
	if (copyout(&id, static_cast<user_addr_t>(arg), sizeof id) != 0) {
		memDestroy(space);   // never published
		IOLockLock(vm->lock);
		hvSpaceAbort(&vm->spaceReserved, id);
		IOLockUnlock(vm->lock);
		return kHvError;   // design: the copyout fault (A0 records none)
	}
	IOLockLock(vm->lock);
	vm->spaces[id] = space;
	hvSpaceCommit(&vm->spaceFree, &vm->spaceReserved, id);
	IOLockUnlock(vm->lock);
	return kHvSuccess;
}

uint32_t tSpaceDestroy(HvVm *vm, uint64_t arg) {
	IOLockLock(vm->lock);
	bool referenced = false;
	for (uint32_t i = 0; i < kHvVcpuMax; i++)
		referenced = referenced || (vm->vcpus[i] != nullptr && vm->vcpus[i]->space == arg);
	const uint32_t r = hvSpaceDestroy(&vm->spaceFree, arg, referenced);
	if (r == kHvSuccess) {
		memDestroy(vm->spaces[arg]);
		vm->spaces[arg] = nullptr;
	}
	IOLockUnlock(vm->lock);
	return r;
}

// ---- Guest memory (task traps 4, 5, 6; A0 Q1, RE 2 items 2 and 3) ---------------------------------------------------

uint32_t tMemOp(HvVm *vm, uint32_t index, uint64_t arg) {
	uint64_t raw[kHvMapItemBytes / 8] = {};
	const bool copyinOk = copyin(static_cast<user_addr_t>(arg), raw, sizeof raw) == 0;
	const HvMapItem item = {raw[0], raw[1], raw[2], raw[3], raw[4]};
	IOLockLock(vm->lock);   // keeps the space alive: space_destroy takes it too
	const HvMapFacts facts = {true, copyinOk, vm->spaceFree, false};
	const HvMapPlan plan = index == 4 ? hvPlanMap(item, facts)
	                     : index == 5 ? hvPlanUnmap(item, facts)
	                                  : hvPlanProtect(item, facts);
	uint32_t r = plan.result;
	if (r == kHvSuccess) {
		HvSpaceMem *space = vm->spaces[plan.space];
		if (index == 4)
			r = memMap(space, plan, hvMaxProtOf(item.flags));
		else if (index == 5)
			r = memUnmap(space, plan.gpa, plan.size);
		else
			r = memProtect(space, plan.gpa, plan.size, plan.prot, hvMaxProtOf(item.flags));
	}
	IOLockUnlock(vm->lock);
	return r;
}

// ---- PIO notifiers (task traps 8, 9; RE 2 item 3) ------------------------------------------------------------------
// The 0x24-byte block, checked (HvPio.h), goes to xnu's group as hv_ion_t; nothing is copied out. xnu's answer other
// than KERN_SUCCESS (no such entry, no memory) is HV_ERROR (design: AppleHV's mapping isn't recorded).
uint32_t tPioNotifier(HvVm *vm, bool add, uint64_t arg) {
	uint8_t block[kHvPioBlockBytes];
	if (copyin(static_cast<user_addr_t>(arg), block, sizeof block) != 0)
		return kHvError;
	HvPioNotifier n = {};
	const uint32_t r = hvDecodePioBlock(block, sizeof block, &n);
	if (r != kHvSuccess)
		return r;
	const hv_ion_t ion = {n.addr, n.size, n.value, n.port, n.flags};
	const kern_return_t kr = add ? hv_io_notifier_grp_add(vm->ion, &ion) : hv_io_notifier_grp_remove(vm->ion, &ion);
	return kr == KERN_SUCCESS ? kHvSuccess : kHvError;
}

// ---- vm_sync_tsc (task trap 7) --------------------------------------------------------------------------------------
// The argument is the TSC every vCPU reads now (amdhv tVmSyncTsc, evidence M; HvVcpuIf.h). The VM-wide relative value
// goes into the sync cell with a new generation; each vCPU takes it at its next entry (svmRun), a vCPU in guest mode
// at its next #VMEXIT (no kick: the guest isn't sent to user space for it; design). No rendezvous: the host TSCs are
// synchronized (invariant TSC).
uint32_t tVmSyncTsc(HvVm *vm, uint64_t tsc) {
	uint64_t base = 0, last = 0;
	(void)clockRead(&base, &last);
	uint32_t lo, hi;
	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	const uint64_t relative = hvTscSyncRelative(tsc, static_cast<uint64_t>(hi) << 32 | lo, base, last);
	IOLockLock(vm->lock);
	vm->tscSync.publishSerialised(relative);
	IOLockUnlock(vm->lock);
	return kHvSuccess;
}

// ---- vcpu_create (task trap 12) and vcpu_interrupt (13) -------------------------------------------------------------

void vcpuInitSlices(HvVm *vm, HvVcpu *v) {
	v->rw = vm->rw + hvRwSlotOffset(v->id);
	v->ro = vm->ro + hvRoSlotOffset(v->id);
	v->roPage = vm->ro + hvRoPageOffset(vm->layout, v->id);
	bzero(v->rw, kHvRwSlotBytes);
	bzero(v->ro, kHvRoSlotBytes);
	bzero(v->roPage, kHvRoPageBytes);
	bzero(vm->rw + hvRwFpOffset(vm->layout, v->id), vm->layout.fpSize);
	bzero(vm->ro + hvRoFpOffset(vm->layout, v->id), vm->layout.fpSize);
	static_assert(kHvRoMsrPos + kHvMsrIndexManagedMax + 1 == kHvRoDrsSynced, "one position byte per MSR index");
	__builtin_memset(v->ro + kHvRoMsrPos, 0xff, kHvMsrIndexManagedMax + 1);   // no MSR is managed yet
	__builtin_memcpy(v->ro + kHvRoOptions, &v->options, 8);
	*rwWord(v, kHvRwRegs + kHvRegXcr0 * 8) = kHvXcr0Initial;   // O14: the guest XCR0 starts at 1
	// AppleHV init_vmcs: the controls start at their allowed-0 bits; proc adds CR8-load/store and MOV-DR exiting.
	v->vmcs[1] = vm->caps[kHvCapPin] & 0xFFFFFFFFull;
	v->vmcs[2] = (vm->caps[kHvCapProc] & 0xFFFFFFFFull) | 0x180000ull | (1ull << 23);
	v->vmcs[3] = vm->caps[kHvCapProc2] & 0xFFFFFFFFull;
	v->vmcs[4] = vm->caps[kHvCapEntry] & 0xFFFFFFFFull;
	v->vmcs[5] = vm->caps[kHvCapExit] & 0xFFFFFFFFull;
}

// The 2b/2c security ruling: the slot is reserved (its bit in vcpuUsed, vcpus[id] still NULL) and the vCPU built
// privately; the id is copied out first, and only then are the vCPU, its VM reference and the thread target published.
// A failed copyout frees the slot and the unpublished vCPU. While the bit is reserved a racing vm_destroy counts it and
// answers HV_ERROR (a vCPU is being created); every walker of vcpus[] checks for NULL.
uint32_t tVcpuCreate(HvVm *vm, uint64_t arg) {
	uint64_t a[2] = {0, 0};   // {u64 id out uptr; u64 options}
	HvVcpuCreateFacts facts = {};
	facts.copyinOk = copyin(static_cast<user_addr_t>(arg), a, sizeof a) == 0;
	facts.options = a[1];
	facts.threadHasVcpu = hv_get_thread_target() != nullptr;
	HvVcpu *v = static_cast<HvVcpu *>(IOMallocZero(sizeof(HvVcpu)));
	if (v == nullptr)
		return kHvError;
	IOLockLock(vm->lock);
	uint32_t id = 0;
	const uint32_t r = hvVcpuSlotAlloc(&vm->vcpuUsed, facts, &id);
	if (r == kHvSuccess) {
		v->vm = vm;
		v->id = id;
		v->options = a[1];
		vcpuInitSlices(vm, v);   // the slot's slices are this reservation's alone
	}
	IOLockUnlock(vm->lock);
	if (r != kHvSuccess) {
		IOFree(v, sizeof(HvVcpu));
		return r;
	}
	v->svm = svmStateAlloc(v);   // the reserved slot's FP areas are this reservation's alone
	if (v->svm == nullptr || copyout(&id, static_cast<user_addr_t>(a[0]), sizeof id) != 0) {
		IOLockLock(vm->lock);
		hvVcpuSlotFree(&vm->vcpuUsed, id);
		IOLockUnlock(vm->lock);
		svmStateFree(v->svm);
		IOFree(v, sizeof(HvVcpu));   // never published
		return kHvError;
	}
	IOLockLock(gTargetLock);
	vm->refs++;   // the vCPU's; the caller's pin keeps the VM alive until here
	IOLockUnlock(gTargetLock);
	IOLockLock(vm->lock);
	vm->vcpus[id] = v;
	IOLockUnlock(vm->lock);
	hv_set_thread_target(v);
	return kHvSuccess;
}

uint32_t tVcpuInterrupt(HvVm *vm, uint64_t mask) {
	// A non-APIC VM: set each vCPU's kick bit (AppleHV vm+0x28), then interrupt the ones in guest mode; the run loop
	// reads the bit after it published its CPU, so a vCPU about to enter sees it (HvSvmVcpu.cpp).
	IOLockLock(vm->lock);
	(void)__atomic_fetch_or(&vm->kickMask, mask, __ATOMIC_SEQ_CST);
	svmKick(vm, mask);
	IOLockUnlock(vm->lock);
	return kHvSuccess;
}

// ---- vcpu_destroy (thread trap 5) and thread_destroy ----------------------------------------------------------------

void vcpuDetachAndFree(HvVcpu *v) {
	HvVm *vm = v->vm;
	IOLockLock(vm->lock);
	if (vm->vcpus[v->id] == v) {
		vm->vcpus[v->id] = nullptr;
		hvVcpuSlotFree(&vm->vcpuUsed, v->id);
	}
	IOLockUnlock(vm->lock);
	svmStateFree(v->svm);   // waits out the deadline callout
	IOFree(v, sizeof(HvVcpu));
	vmDrop(vm);
}

// ---- Thread traps on the slot cache ---------------------------------------------------------------------------------

uint32_t tReadSlot(HvVcpu *v, uint64_t slot) {
	const uint32_t r = hvReadSlotCheck(slot);
	if (r != kHvSuccess)
		return r;
	*rwWord(v, kHvRwCache + static_cast<uint32_t>(slot) * 8) = v->vmcs[slot];
	setBit(v->rw, kHvRwValid, static_cast<uint32_t>(slot));
	return kHvSuccess;
}

uint32_t tCapWrite(HvVcpu *v, uint64_t slot) {
	HvCapAnswer a = {};
	const uint32_t r = hvCapWriteAnswer(slot, v->vm->caps, &a);
	if (r != kHvSuccess)
		return r;
	const uint32_t s = static_cast<uint32_t>(slot);
	__builtin_memcpy(v->ro + kHvRoCapAllowed0 + s * 8, &a.allowed0, 8);
	__builtin_memcpy(v->ro + kHvRoCapAllowed1 + s * 8, &a.allowed1, 8);
	// AppleHV marks the slot in the RW valid map (rw+0x2f0), not cap_valid (ro+0x6c1), so the framework keeps asking.
	// The same mark here, with the cache word made current first unless the client wrote it (dirty).
	if (!testBit(v->rw, kHvRwDirty, s))
		*rwWord(v, kHvRwCache + s * 8) = v->vmcs[s];
	setBit(v->rw, kHvRwValid, s);
	return kHvSuccess;
}

uint32_t tReadDrs(HvVcpu *v) {
	for (uint32_t i = 0; i < 4; i++)
		*rwWord(v, kHvRwRegs + (kHvRegDr0 + i) * 8) = v->drs[i];
	*rwWord(v, kHvRwRegs + kHvRegDr6 * 8) = v->drs[4];
	v->ro[kHvRoDrsSynced] = static_cast<uint8_t>(v->ro[kHvRoDrsSynced] | 1);
	return kHvSuccess;
}

uint32_t tSetSpace(HvVcpu *v, uint64_t arg) {
	IOLockLock(v->vm->lock);
	const bool ok = hvSpaceValid(v->vm->spaceFree, arg);
	if (ok && v->space != arg) {
		v->space = static_cast<uint32_t>(arg);
		// Another space's translations under the same ASID: flush at the next entry (generations of two spaces may
		// be equal, so the NPT generation alone can't tell).
		__atomic_store_n(&v->flushRequested, static_cast<uint8_t>(1), __ATOMIC_RELEASE);
	}
	IOLockUnlock(v->vm->lock);
	return ok ? kHvSuccess : kHvBadArgument;
}

uint32_t tSetApicAddress(HvVcpu *v, uint64_t arg) {
	// {u64 gpa; u32 space}: recorded; it has no effect while "virtualize APIC accesses" isn't offered (HvVcpuIf.h).
	uint8_t a[12];
	if (copyin(static_cast<user_addr_t>(arg), a, sizeof a) != 0)
		return kHvError;
	uint64_t gpa;
	uint32_t space;
	__builtin_memcpy(&gpa, a, 8);
	__builtin_memcpy(&space, a + 8, 4);
	if ((gpa & 0xFFF) != 0 || !hvSpaceValid(v->vm->spaceFree, space))
		return kHvBadArgument;
	v->apicGpa = gpa;
	v->apicSpace = space;
	return kHvSuccess;
}

// ---- Dispatch -------------------------------------------------------------------------------------------------------

uint32_t taskTrap(uint32_t index, uint64_t arg) {
	if (index == 0)
		return tVmCreate(arg);
	if (index == 1)
		return tVmDestroy();
	HvVm *vm = vmPin();
	if (vm == nullptr)
		return kHvNoDevice;
	uint32_t r;
	const HvTrapVerdict apic = hvCheckApicTrap(HvTrapKind::Task, index, false);   // no APIC VM before A2
	if (!apic.proceed) {
		r = apic.result;
	} else {
		switch (index) {
		case 2:
			r = tSpaceCreate(vm, arg);
			break;
		case 3:
			r = tSpaceDestroy(vm, arg);
			break;
		case 4:
		case 5:
		case 6:
			r = tMemOp(vm, index, arg);
			break;
		case 12:
			r = tVcpuCreate(vm, arg);
			break;
		case 13:
			r = tVcpuInterrupt(vm, arg);
			break;
		case 8:
		case 9:
			r = tPioNotifier(vm, index == 8, arg);
			break;
		case 7:
			r = tVmSyncTsc(vm, arg);
			break;
		default:
			r = kHvError;
			break;
		}
	}
	vmUnpin(vm);
	return r;
}

uint32_t threadTrap(uint32_t index, HvVcpu *v, uint64_t arg) {
	if (index == 5) {
		// vcpu_destroy: this thread's own vCPU; an inert one (its VM gone) is freed the same way.
		hv_set_thread_target(nullptr);
		vcpuDetachAndFree(v);
		return kHvSuccess;
	}
	if (!vcpuPin(v))
		return kHvError;   // its VM was destroyed under it (§4.4)
	uint32_t r;
	const HvTrapVerdict apic = hvCheckApicTrap(HvTrapKind::Thread, index, false);
	if (!apic.proceed) {
		r = apic.result;
	} else {
		switch (index) {
		case 0:
			r = svmRun(v, false, kHvDeadlineForever);
			break;
		case 1:
			r = svmRun(v, true, arg);
			break;
		case 2:
			// AppleHV flushes every CPU now (mp_cpus_call); this vCPU's thread is out of guest mode here, and its ASID is
			// only live on the CPU it last ran on, so flushing it at the next entry is the same (HvNpt.h).
			__atomic_store_n(&v->flushRequested, static_cast<uint8_t>(1), __ATOMIC_RELEASE);
			r = kHvSuccess;
			break;
		case 6:
			r = tSetSpace(v, arg);
			break;
		case 7:
			r = tReadSlot(v, arg);
			break;
		case 8:
			r = kHvUnsupported;   // no VMCS shadowing (§4.3)
			break;
		case 9:
			r = tSetApicAddress(v, arg);
			break;
		case 11:
			r = tReadDrs(v);
			break;
		case 12:
			r = tCapWrite(v, arg);
			break;
		case 3:
		case 4:
		case 10:
			r = svmMsrTrap(v, index, arg);
			break;
		default:
			r = kHvError;
			break;
		}
	}
	vmUnpin(v->vm);
	return r;
}

} // namespace

// ---- Entry points ---------------------------------------------------------------------------------------------------

bool coreAlloc() {
	gTargetLock = IOLockAlloc();
	if (gTargetLock == nullptr)
		return false;
	bzero(&gVmTable, sizeof gVmTable);
	// AppleHV init_mitigations (O26, RE 2 item 6): CPUID 7.0 EDX and, when it says the MSR exists, ARCH_CAPABILITIES.
	uint32_t a, b, c, d;
	RyzentoshCPUPlatform::cpuid(7, 0, a, b, c, d);
	HvMitigationInputs in = {d, 0};
	if (hvArchCapabilitiesPresent(d) && !RyzentoshCPUPlatform::readMsrSafely(kMsrArchCapabilities, in.archCap))
		in.archCap = 0;
	const uint32_t detected = hvMitigationsDetected(in);
	gMitSupported = hvMitigationsSupported(detected);
	gMitGlobal = hvMitigationsDefault(detected);
	RyzentoshCPUPlatform::cpuid(1, 0, a, b, c, d);
	gXsave = (c & (1u << 26)) != 0 && (c & (1u << 27)) != 0;
	RyzentoshCPUPlatform::cpuid(0xD, 0, a, b, c, d);
	gXsaveEcx = c;
	int64_t tscHz = 0;
	size_t len = sizeof tscHz;
	if (sysctlbyname("machdep.tsc.frequency", &tscHz, &len, nullptr, 0) != 0 || tscHz <= 0)
		tscHz = 0;
	gTimerHz = hvPreemptionTimerHz(static_cast<uint64_t>(tscHz));
	if (!svmRunInit(static_cast<uint64_t>(tscHz))) {
		IOLockFree(gTargetLock);
		gTargetLock = nullptr;
		return false;
	}
	return true;
}

void coreFree() {
	svmRunFree();
	IOLockFree(gTargetLock);
	gTargetLock = nullptr;
}

uint32_t coreTrap(HvTrapKind kind, uint32_t index, void *target, uint64_t arg) {
	if (kind == HvTrapKind::Task)
		return taskTrap(index, arg);
	return threadTrap(index, static_cast<HvVcpu *>(target), arg);
}

void coreThreadDestroy(void *vcpu) {
	if (vcpu != nullptr)
		vcpuDetachAndFree(static_cast<HvVcpu *>(vcpu));
}

void coreTaskDestroy(void *target) {
	HvVm *vm = static_cast<HvVm *>(target);
	if (vm == nullptr)
		return;
	// exec or exit: the VM goes; vCPUs whose threads still live stay inert until their thread_destroy (§4.4). xnu
	// calls this only while the task still has the VM as its target, so vm_destroy (which clears it first) can't
	// have claimed it; the check keeps the task's reference from being dropped twice if it ever did.
	if (vmClaimTeardown(vm)) {
		vmTeardown(vm);
		vmDrop(vm);
	}
}

void coreVolatileState(void *vcpu, int state) {
	if (vcpu != nullptr && state == HV_DEBUG_STATE)
		__atomic_store_n(&static_cast<HvVcpu *>(vcpu)->debugState, static_cast<uint8_t>(1), __ATOMIC_RELEASE);
}

void coreSuspend() { hvSvmNoteSuspend(); }
void coreResume() { hvSvmNoteResume(); }

} // namespace RcpuHv
