// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Guest memory for one address space (ADR-0004 §4.7; M2b item 2c; ruling 1 on the M2b checkpoint, PR CPU#14).
//
// Ruling 1, Option B, and the 2b/2c rulings: hv_vm_map binds only (the model records the task VA; nothing is remapped,
// nothing is wired, and nothing enters kernel_map). The first NPT fault on a page no chunk owns pins a chunk: the
// 64 KiB GPA-aligned window clipped to the binding and to the pages no other chunk owns (hvPinWindow), with one
// IOMemoryDescriptor over the task's range and prepare(), after mach_vm_wire_level_monitor(pages in the chunk) agreed
// (D5: a refusal is a failed pin, the run returns HV_ERROR). Only the faulting 4 KiB page enters the NPT; the chunk's
// other pages enter from the same descriptor on their own first faults (Apple's exits). Each page of a chunk points to
// it from the PT page's shadow array (a chunk never crosses a 2 MiB table: it is GPA-aligned), so neither entering nor
// unpinning needs a search. Unmap, protect and destroy release every chunk their range meets, whole (the pages of it
// still bound refault into a new chunk). Capturing the VM object at map time (O17: Apple binds at map time) needs a
// pin path from a memory entry, and no KPI gives one without mapping the entry somewhere: later changes to the task's
// mapping are seen by the next chunk pinned over them (a documented deviation).
//
// Removing translations: the chunks' leaves are cleared, the space's generation is bumped, every CPU in the VM's guest
// mask runs a no-op through mp_cpus_call(SYNC) (a CPU in guest mode takes #VMEXIT on the IPI: INTR is intercepted), and
// only then are the chunks' descriptors completed and released. A chunk with no leaf entered needs no interrupt. A CPU that sets its bit after the mask was read reads the new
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
constexpr uint64_t kChunkBytes = 0x10000;   // the 2b/2c rulings: up to 64 KiB per descriptor
constexpr uint64_t kPtSpan = 1ull << 21;    // what one PT maps
static_assert(kPtSpan % kChunkBytes == 0, "a GPA-aligned chunk stays inside one page table");

struct NptNode {
	uint64_t *table;
	uint64_t pa;
	IOBufferMemoryDescriptor *md;
	void **aux;   // level > 1: the child NptNode per entry; level 1: the PinChunk that owns the page, per entry
};

// One wired chunk: [gpa, gpa + bytes) of guest memory, one prepared descriptor over the task's pages behind it.
struct PinChunk {
	IOMemoryDescriptor *md;
	uint64_t gpa;
	uint64_t bytes;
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

void releaseChunk(PinChunk *c) {
	(void)c->md->complete();
	c->md->release();
	IOFree(c, sizeof(PinChunk));
}

// ---- The model's platform -------------------------------------------------------------------------------------------

HvSpaceMem &sm(void *c) { return *static_cast<HvSpaceMem *>(c); }

HvBindResult pBind(void *, const HvBinding &) { return HvBindResult::Ok; }   // ruling 1: nothing is remapped
void pUnbind(void *, uint64_t, uint64_t) {}

HvPageState pState(void *c, uint64_t gpa) {
	NptNode *pt = walk(&sm(c), gpa, false);
	const uint32_t i = hvNptIndex(gpa, 1);
	if (pt == nullptr || pt->aux[i] == nullptr)
		return HvPageState::Free;
	return (__atomic_load_n(&pt->table[i], __ATOMIC_RELAXED) & kNptPresent) != 0 ? HvPageState::Entered
	                                                                              : HvPageState::Owned;
}

// Visits each chunk that meets [gpa, gpa + size) once, with its page table: fn(pt, chunk).
template <typename Fn> void forEachChunk(HvSpaceMem &m, uint64_t gpa, uint64_t size, Fn fn) {
	const uint64_t end = gpa + size;
	for (uint64_t a = gpa & ~static_cast<uint64_t>(PAGE_SIZE - 1); a < end;) {
		NptNode *pt = walk(&m, a, false);
		if (pt == nullptr) {
			a = skipMissing(&m, a);
			continue;
		}
		PinChunk *chunk = static_cast<PinChunk *>(pt->aux[hvNptIndex(a, 1)]);
		if (chunk == nullptr) {
			a += PAGE_SIZE;
			continue;
		}
		const uint64_t next = chunk->gpa + chunk->bytes;
		fn(pt, chunk);   // may free the chunk
		a = next;
	}
}

uint64_t pUnpin(void *c, uint64_t gpa, uint64_t size) {
	HvSpaceMem &m = sm(c);
	bool cleared = false;
	forEachChunk(m, gpa, size, [&](NptNode *pt, PinChunk *chunk) {
		for (uint64_t p = chunk->gpa; p < chunk->gpa + chunk->bytes; p += PAGE_SIZE) {
			const uint32_t i = hvNptIndex(p, 1);
			if (pt->table[i] != 0) {
				__atomic_store_n(&pt->table[i], 0ull, __ATOMIC_RELEASE);
				cleared = true;
			}
		}
	});
	if (cleared)
		shootdown(&m);   // no CPU may still translate through a leaf before its page goes
	uint64_t bytes = 0;
	forEachChunk(m, gpa, size, [&](NptNode *pt, PinChunk *chunk) {
		for (uint64_t p = chunk->gpa; p < chunk->gpa + chunk->bytes; p += PAGE_SIZE)
			pt->aux[hvNptIndex(p, 1)] = nullptr;
		bytes += chunk->bytes;
		releaseChunk(chunk);
	});
	return bytes;
}

bool pPin(void *c, const HvBinding &b, uint64_t gpa, uint64_t bytes) {
	HvSpaceMem &m = sm(c);
	if (bytes == 0 || bytes > kChunkBytes || (gpa & (PAGE_SIZE - 1)) != 0 || (bytes & (PAGE_SIZE - 1)) != 0 ||
	    gpa / kPtSpan != (gpa + bytes - 1) / kPtSpan)
		return false;   // the model hands out GPA-aligned chunks of at most kChunkBytes
	if (mach_vm_wire_level_monitor(static_cast<int64_t>(bytes / PAGE_SIZE)) != KERN_SUCCESS)
		return false;   // D5: XNU's wire limit refused
	NptNode *pt = walk(&m, gpa, true);
	if (pt == nullptr)
		return false;
	PinChunk *chunk = static_cast<PinChunk *>(IOMallocZero(sizeof(PinChunk)));
	if (chunk == nullptr)
		return false;
	const IOOptionBits dir = (b.prot & kHvMemWrite) != 0 ? kIODirectionInOut : kIODirectionOut;
	chunk->md = IOMemoryDescriptor::withAddressRange(b.uva + (gpa - b.gpa), bytes, dir, m.task);
	if (chunk->md == nullptr || chunk->md->prepare(dir) != kIOReturnSuccess) {
		if (chunk->md != nullptr)
			chunk->md->release();
		IOFree(chunk, sizeof(PinChunk));
		return false;
	}
	chunk->gpa = gpa;
	chunk->bytes = bytes;
	for (uint64_t p = gpa; p < gpa + bytes; p += PAGE_SIZE)
		pt->aux[hvNptIndex(p, 1)] = chunk;   // the model pins only pages no chunk owns
	return true;
}

bool pEnter(void *c, const HvBinding &b, uint64_t gpa) {
	NptNode *pt = walk(&sm(c), gpa, false);
	const uint32_t i = hvNptIndex(gpa, 1);
	PinChunk *chunk = pt != nullptr ? static_cast<PinChunk *>(pt->aux[i]) : nullptr;
	if (chunk == nullptr)
		return false;
	IOByteCount len = 0;
	const addr64_t pa = chunk->md->getPhysicalSegment(gpa - chunk->gpa, &len, kIOMemoryMapperNone);
	if (pa == 0 || (pa & 0xFFF) != 0 || len < PAGE_SIZE)
		return false;
	__atomic_store_n(&pt->table[i], hvNptLeaf(pa, b.prot), __ATOMIC_RELEASE);
	return true;
}

HvBinding *pAllocBindings(void *, uint32_t count) {
	return static_cast<HvBinding *>(IOMallocZero(static_cast<vm_size_t>(count) * sizeof(HvBinding)));
}
void pFreeBindings(void *, HvBinding *bindings, uint32_t count) {
	IOFree(bindings, static_cast<vm_size_t>(count) * sizeof(HvBinding));
}

HvMemPlatform platformOf(HvSpaceMem *m) {
	return {m, pBind, pUnbind, pPin, pEnter, pState, pUnpin, pAllocBindings, pFreeBindings};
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
	// D5: no cap of our own (UINT64_MAX); XNU's wire limit is asked before each chunk. 4 KiB per fault (ruling 1).
	m->mem = {nullptr, 0, 0, kHvMaxBindings, 0, UINT64_MAX, kChunkBytes};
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

bool memRead(HvSpaceMem *m, uint64_t gpa, void *buf, uint32_t len) {
	uint8_t *out = static_cast<uint8_t *>(buf);
	bool ok = true;
	IOLockLock(m->lock);
	while (ok && len != 0) {
		const uint32_t inPage = static_cast<uint32_t>(PAGE_SIZE - (gpa & (PAGE_SIZE - 1)));
		const uint32_t n = len < inPage ? len : inPage;
		NptNode *pt = walk(m, gpa, false);
		PinChunk *chunk = pt != nullptr ? static_cast<PinChunk *>(pt->aux[hvNptIndex(gpa, 1)]) : nullptr;
		ok = chunk != nullptr && chunk->md->readBytes(gpa - chunk->gpa, out, n) == n;
		gpa += n;
		out += n;
		len -= n;
	}
	IOLockUnlock(m->lock);
	return ok;
}

} // namespace RcpuHv
