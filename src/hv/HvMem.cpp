// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Guest memory for one address space (ADR-0004 §4.7; M2b item 2c; ruling 1 on the M2b checkpoint, PR CPU#14).
//
// Ruling 1, Option B: hv_vm_map binds only (the model records the task VA; nothing is remapped, nothing is wired, and
// nothing enters kernel_map). The first NPT fault on a page pins it from the task's range with an
// IOMemoryDescriptor over [uva, uva + 4 KiB) and prepare(), after mach_vm_wire_level_monitor(1) agreed (D5: a refusal
// is a failed pin, the run returns HV_ERROR), and enters one 4 KiB leaf. One descriptor per pinned page, kept beside
// the leaf (the PT page's shadow array), so unpinning needs no search. Capturing the VM object at map time (O17: Apple
// binds at map time) needs a pin path from a memory entry, and no KPI gives one without mapping the entry somewhere:
// later changes to the task's mapping are seen by the next pin (a documented deviation). A per-chunk descriptor (up to
// 64 KiB, as ruling 1 allows) would cut the descriptor count by up to 16; left for after T4 measures it.
//
// Removing translations: the leaves are cleared, the space's generation is bumped, every CPU in the VM's guest mask
// runs a no-op through mp_cpus_call(SYNC) (a CPU in guest mode takes #VMEXIT on the IPI: INTR is intercepted), and only
// then are the pages' descriptors completed and released. A CPU that sets its bit after the mask was read reads the new
// generation afterwards and flushes its ASID before VMRUN (HvNpt.h).
//
// Facts (25G241; KDK symbol sets): IOMemoryDescriptor::withAddressRange(addr, len, options, task) and
// IOBufferMemoryDescriptor::inTaskWithPhysicalMask in com.apple.kpi.iokit; mp_cpus_call and
// mach_vm_wire_level_monitor in com.apple.kpi.private. Their prototypes are xnu's (osfmk/i386/mp.h,
// osfmk/vm/vm_user.c; studied only): mp_sync_t SYNC is 0 (checked in the KDK kernel: mode 2 takes the untracked
// NOSYNC path, mode 0 waits), cpumask_t a 64-bit mask. mach_vm_wire_level_monitor(int64 pages) answers 0, or 6
// (KERN_RESOURCE_SHORTAGE) over vm_global_user_wire_limit (KDK disassembly).

#include "HvMem.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>

#include "../model/HvNpt.h"
#include "../model/HvTraps.h"

using namespace RyzentoshCPUModel;

extern "C" {
kern_return_t mach_vm_wire_level_monitor(int64_t requested_pages);
uint32_t mp_cpus_call(uint64_t cpus, uint32_t mode, void (*action)(void *), void *arg);
}

namespace RcpuHv {

namespace {

constexpr uint32_t kMpSync = 0;   // mp_sync_t {SYNC, ASYNC, NOSYNC}: mp_cpus_call1 skips the wait for 2

struct NptNode {
	uint64_t *table;
	uint64_t pa;
	IOBufferMemoryDescriptor *md;
	void **aux;   // level > 1: the child NptNode per entry; level 1: the pinned page's IOMemoryDescriptor per entry
};

} // namespace

struct HvSpaceMem {
	IOLock *lock;
	task_t task;
	volatile uint64_t *guestCpus;
	NptNode *root;
	uint64_t generation;   // atomic
	HvGuestMem mem;
};

namespace {

void nptNoop(void *) {}

NptNode *nodeAlloc() {
	NptNode *n = static_cast<NptNode *>(IOMallocZero(sizeof(NptNode)));
	if (n == nullptr)
		return nullptr;
	n->aux = static_cast<void **>(IOMallocZero(kNptEntries * sizeof(void *)));
	n->md = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
		kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone, PAGE_SIZE,
		kNptAddrMask);
	IOByteCount len = 0;
	n->pa = n->md != nullptr ? n->md->getPhysicalSegment(0, &len, kIOMemoryMapperNone) : 0;
	if (n->aux == nullptr || n->md == nullptr || n->pa == 0 || len < PAGE_SIZE || (n->pa & 0xFFF) != 0) {
		if (n->md != nullptr)
			n->md->release();
		if (n->aux != nullptr)
			IOFree(n->aux, kNptEntries * sizeof(void *));
		IOFree(n, sizeof(NptNode));
		return nullptr;
	}
	n->table = static_cast<uint64_t *>(n->md->getBytesNoCopy());
	bzero(n->table, PAGE_SIZE);
	return n;
}

// Frees the tables only: every leaf's descriptor was released first.
void nodeFree(NptNode *n, uint32_t level) {
	if (level > 1)
		for (uint32_t i = 0; i < kNptEntries; i++)
			if (n->aux[i] != nullptr)
				nodeFree(static_cast<NptNode *>(n->aux[i]), level - 1);
	n->md->release();
	IOFree(n->aux, kNptEntries * sizeof(void *));
	IOFree(n, sizeof(NptNode));
}

// The PT (level 1) node for gpa; with create, the missing tables are added. NULL: none (or no memory).
NptNode *walk(HvSpaceMem *m, uint64_t gpa, bool create) {
	NptNode *n = m->root;
	for (uint32_t level = kNptLevels; level > 1; level--) {
		const uint32_t i = hvNptIndex(gpa, level);
		NptNode *next = static_cast<NptNode *>(n->aux[i]);
		if (next == nullptr) {
			if (!create || (next = nodeAlloc()) == nullptr)
				return nullptr;
			n->aux[i] = next;
			__atomic_store_n(&n->table[i], hvNptTableEntry(next->pa), __ATOMIC_RELEASE);
		}
		n = next;
	}
	return n;
}

// Everything mapped below `level`'s entry spans this many bytes.
inline uint64_t spanOf(uint32_t level) { return 1ull << (12 + 9 * level); }

// The next GPA to look at after gpa when the PT for it is missing: the end of the largest missing table's range.
uint64_t skipMissing(HvSpaceMem *m, uint64_t gpa) {
	NptNode *n = m->root;
	for (uint32_t level = kNptLevels; level > 1; level--) {
		NptNode *next = static_cast<NptNode *>(n->aux[hvNptIndex(gpa, level)]);
		if (next == nullptr)
			return (gpa & ~(spanOf(level - 1) - 1)) + spanOf(level - 1);
		n = next;
	}
	return gpa + PAGE_SIZE;
}

void shootdown(HvSpaceMem *m) {
	(void)__atomic_fetch_add(&m->generation, 1, __ATOMIC_SEQ_CST);
	const uint64_t cpus = __atomic_load_n(m->guestCpus, __ATOMIC_SEQ_CST);
	if (cpus != 0)
		(void)mp_cpus_call(cpus, kMpSync, nptNoop, nullptr);
}

void releasePin(void *p) {
	IOMemoryDescriptor *md = static_cast<IOMemoryDescriptor *>(p);
	(void)md->complete();
	md->release();
}

// ---- The model's platform -------------------------------------------------------------------------------------------

HvSpaceMem &sm(void *c) { return *static_cast<HvSpaceMem *>(c); }

HvBindResult pBind(void *, const HvBinding &) { return HvBindResult::Ok; }   // ruling 1: nothing is remapped
void pUnbind(void *, uint64_t, uint64_t) {}

uint64_t pUnpin(void *c, uint64_t gpa, uint64_t size) {
	HvSpaceMem &m = sm(c);
	const uint64_t end = gpa + size;
	bool cleared = false;
	for (uint64_t a = gpa; a < end;) {
		NptNode *pt = walk(&m, a, false);
		if (pt == nullptr) {
			a = skipMissing(&m, a);
			continue;
		}
		const uint32_t i = hvNptIndex(a, 1);
		if (pt->aux[i] != nullptr) {
			__atomic_store_n(&pt->table[i], 0ull, __ATOMIC_RELEASE);
			cleared = true;
		}
		a += PAGE_SIZE;
	}
	if (!cleared)
		return 0;
	shootdown(&m);
	uint64_t bytes = 0;
	for (uint64_t a = gpa; a < end;) {
		NptNode *pt = walk(&m, a, false);
		if (pt == nullptr) {
			a = skipMissing(&m, a);
			continue;
		}
		const uint32_t i = hvNptIndex(a, 1);
		if (pt->aux[i] != nullptr) {
			releasePin(pt->aux[i]);
			pt->aux[i] = nullptr;
			bytes += PAGE_SIZE;
		}
		a += PAGE_SIZE;
	}
	return bytes;
}

bool pinPage(HvSpaceMem &m, const HvBinding &b, uint64_t gpa) {
	if (mach_vm_wire_level_monitor(1) != KERN_SUCCESS)
		return false;   // D5: XNU's wire limit refused
	NptNode *pt = walk(&m, gpa, true);
	if (pt == nullptr)
		return false;
	const IOOptionBits dir = (b.prot & kHvMemWrite) != 0 ? kIODirectionInOut : kIODirectionOut;
	IOMemoryDescriptor *md = IOMemoryDescriptor::withAddressRange(b.uva + (gpa - b.gpa), PAGE_SIZE, dir, m.task);
	if (md == nullptr)
		return false;
	if (md->prepare(dir) != kIOReturnSuccess) {
		md->release();
		return false;
	}
	IOByteCount len = 0;
	const addr64_t pa = md->getPhysicalSegment(0, &len, kIOMemoryMapperNone);
	if (pa == 0 || len < PAGE_SIZE) {
		releasePin(md);
		return false;
	}
	const uint32_t i = hvNptIndex(gpa, 1);
	pt->aux[i] = md;   // the model unpinned this page first, so the slot is empty
	__atomic_store_n(&pt->table[i], hvNptLeaf(pa, b.prot), __ATOMIC_RELEASE);
	return true;
}

bool pPin(void *c, const HvBinding &b, uint64_t gpa, uint64_t bytes) {
	HvSpaceMem &m = sm(c);
	for (uint64_t off = 0; off < bytes; off += PAGE_SIZE) {
		if (!pinPage(m, b, gpa + off)) {
			if (off != 0)
				(void)pUnpin(c, gpa, off);
			return false;
		}
	}
	return true;
}

HvBinding *pAllocBindings(void *, uint32_t count) {
	return static_cast<HvBinding *>(IOMallocZero(static_cast<vm_size_t>(count) * sizeof(HvBinding)));
}
void pFreeBindings(void *, HvBinding *bindings, uint32_t count) {
	IOFree(bindings, static_cast<vm_size_t>(count) * sizeof(HvBinding));
}

HvMemPlatform platformOf(HvSpaceMem *m) {
	return {m, pBind, pUnbind, pPin, pUnpin, pAllocBindings, pFreeBindings};
}

} // namespace

HvSpaceMem *memCreate(task_t task, volatile uint64_t *guestCpus) {
	HvSpaceMem *m = static_cast<HvSpaceMem *>(IOMallocZero(sizeof(HvSpaceMem)));
	if (m == nullptr)
		return nullptr;
	m->lock = IOLockAlloc();
	m->root = nodeAlloc();
	if (m->lock == nullptr || m->root == nullptr) {
		if (m->root != nullptr)
			nodeFree(m->root, kNptLevels);
		if (m->lock != nullptr)
			IOLockFree(m->lock);
		IOFree(m, sizeof(HvSpaceMem));
		return nullptr;
	}
	m->task = task;
	m->guestCpus = guestCpus;
	// D5: no cap of our own (UINT64_MAX); XNU's wire limit is asked before each pin. 4 KiB per fault (ruling 1).
	m->mem = {nullptr, 0, 0, kHvMaxBindings, 0, UINT64_MAX, PAGE_SIZE};
	return m;
}

void memDestroy(HvSpaceMem *m) {
	IOLockLock(m->lock);
	hvMemDestroy(m->mem, platformOf(m));
	IOLockUnlock(m->lock);
	nodeFree(m->root, kNptLevels);
	IOLockFree(m->lock);
	IOFree(m, sizeof(HvSpaceMem));
}

uint64_t memRootPa(const HvSpaceMem *m) { return m->root->pa; }

uint64_t memGeneration(const HvSpaceMem *m) { return __atomic_load_n(&m->generation, __ATOMIC_SEQ_CST); }

uint32_t memMap(HvSpaceMem *m, const HvMapPlan &plan, const HvMaxProt &max) {
	IOLockLock(m->lock);
	const uint32_t r = hvMemMapMax(m->mem, platformOf(m), plan, max);
	IOLockUnlock(m->lock);
	return r;
}

uint32_t memUnmap(HvSpaceMem *m, uint64_t gpa, uint64_t size) {
	IOLockLock(m->lock);
	const uint32_t r = hvMemUnmap(m->mem, platformOf(m), gpa, size);
	IOLockUnlock(m->lock);
	return r;
}

uint32_t memProtect(HvSpaceMem *m, uint64_t gpa, uint64_t size, uint64_t prot, const HvMaxProt &max) {
	IOLockLock(m->lock);
	const uint32_t r = hvMemProtectMax(m->mem, platformOf(m), gpa, size, prot, max);
	IOLockUnlock(m->lock);
	return r;
}

HvNpfResult memFault(HvSpaceMem *m, uint64_t gpa, uint8_t access) {
	IOLockLock(m->lock);
	const HvNpfResult r = hvMemFault(m->mem, platformOf(m), gpa, access);
	IOLockUnlock(m->lock);
	return r;
}

} // namespace RcpuHv
