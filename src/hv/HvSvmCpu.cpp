// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// SVM on the host CPUs (HvSvmCpu.h; amdhv svm/SVM.cpp @ 627b9f1: enableAction, disableAction, allocHostSave, the
// sleep epoch). Facts: EFER is MSR C000_0080 (SVME bit 12), VM_HSAVE_PA C001_0117 (AMD APM vol. 2 §15.4, §15.30.4);
// EFER.SVME is MBZ while VM_CR.SVMDIS is set, so each write is read back. mp_rendezvous_no_intrs and cpu_number are in
// com.apple.kpi.unsupported, real_ncpus in com.apple.kpi.private (the PM PlugIn links both).

#include "HvSvmCpu.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>

#include "../model/HvSvmEnable.h"

using namespace RyzentoshCPUModel;

extern "C" {
void mp_rendezvous_no_intrs(void (*action)(void *), void *arg);
int cpu_number(void);
extern unsigned int real_ncpus;
}

namespace RcpuHv {

namespace {

constexpr uint32_t kMsrEfer = 0xC0000080u;
constexpr uint32_t kMaxCpus = 256;

inline uint64_t rdmsr64(uint32_t msr) {
	uint32_t lo, hi;
	asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return static_cast<uint64_t>(hi) << 32 | lo;
}

inline void wrmsr64(uint32_t msr, uint64_t v) {
	asm volatile("wrmsr" : : "c"(msr), "a"(static_cast<uint32_t>(v)), "d"(static_cast<uint32_t>(v >> 32)) : "memory");
}

IOLock *gSvmLock;   // created on first use under an atomic exchange; never freed
HvSvmRefcount gRefcount;
IOBufferMemoryDescriptor *gHostSave[kMaxCpus];
uint64_t gHostSavePa[kMaxCpus];
uint32_t gHostSaveCount;
volatile int32_t gEnableFailures;
uint64_t gSleepEpoch;

IOLock *svmLock() {
	IOLock *l = __atomic_load_n(&gSvmLock, __ATOMIC_ACQUIRE);
	if (l != nullptr)
		return l;
	IOLock *fresh = IOLockAlloc();
	if (fresh == nullptr)
		return nullptr;
	IOLock *expected = nullptr;
	if (!__atomic_compare_exchange_n(&gSvmLock, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		IOLockFree(fresh);
		return expected;
	}
	return fresh;
}

// One 4 KiB page per CPU, physically contiguous, below 2^52, addressed by physical address only (kIOMemoryMapperNone:
// never DMA-mapped, no wait for the system mapper).
void freeHostSave(uint32_t count) {
	for (uint32_t i = 0; i < count; i++) {
		if (gHostSave[i] != nullptr)
			gHostSave[i]->release();
		gHostSave[i] = nullptr;
		gHostSavePa[i] = 0;
	}
}

bool allocHostSave() {
	if (gHostSaveCount != 0)
		return true;
	const uint32_t n = real_ncpus;
	if (n == 0 || n > kMaxCpus)
		return false;
	for (uint32_t i = 0; i < n; i++) {
		IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
			kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone, 4096,
			0x000FFFFFFFFFF000ull);
		IOByteCount len = 0;
		const addr64_t pa = md != nullptr ? md->getPhysicalSegment(0, &len, kIOMemoryMapperNone) : 0;
		if (md == nullptr || pa == 0 || len < 4096 || (pa & 0xFFF) != 0) {
			if (md != nullptr)
				md->release();
			freeHostSave(i);   // a later VM retries from a clean table
			return false;
		}
		bzero(md->getBytesNoCopy(), 4096);
		gHostSave[i] = md;
		gHostSavePa[i] = pa;
	}
	__atomic_store_n(&gHostSaveCount, n, __ATOMIC_RELEASE);
	return true;
}

void enableAction(void *) {
	const int cpu = cpu_number();
	if (cpu < 0 || static_cast<uint32_t>(cpu) >= gHostSaveCount) {
		__atomic_fetch_add(&gEnableFailures, 1, __ATOMIC_RELAXED);
		return;
	}
	const uint64_t want = gHostSavePa[cpu];
	const HvSvmEnsure e = hvSvmEnsure(rdmsr64(kMsrEfer), rdmsr64(kMsrVmHsavePa), want);
	if (e.writeEfer) {
		wrmsr64(kMsrEfer, e.efer);
		if ((rdmsr64(kMsrEfer) & kHvEferSvme) == 0) {
			__atomic_fetch_add(&gEnableFailures, 1, __ATOMIC_RELAXED);
			return;
		}
	}
	if (e.writeHsave)
		wrmsr64(kMsrVmHsavePa, e.hsave);
}

void disableAction(void *) {
	const uint64_t efer = rdmsr64(kMsrEfer);
	if ((efer & kHvEferSvme) != 0) {
		wrmsr64(kMsrVmHsavePa, 0);
		wrmsr64(kMsrEfer, hvSvmDisabledEfer(efer));
	}
}

} // namespace

bool hvSvmVmCreated() {
	IOLock *l = svmLock();
	if (l == nullptr)
		return false;
	IOLockLock(l);
	bool ok = allocHostSave();
	if (ok && hvSvmVmCreated(gRefcount) == HvSvmChange::EnableAll) {
		__atomic_store_n(&gEnableFailures, 0, __ATOMIC_RELAXED);
		mp_rendezvous_no_intrs(enableAction, nullptr);
		if (__atomic_load_n(&gEnableFailures, __ATOMIC_RELAXED) != 0) {
			(void)hvSvmVmDestroyed(gRefcount);
			mp_rendezvous_no_intrs(disableAction, nullptr);
			ok = false;
		}
	}
	IOLockUnlock(l);
	return ok;
}

void hvSvmVmDestroyed() {
	IOLock *l = svmLock();
	if (l == nullptr)
		return;
	IOLockLock(l);
	if (hvSvmVmDestroyed(gRefcount) == HvSvmChange::DisableAll)
		mp_rendezvous_no_intrs(disableAction, nullptr);
	IOLockUnlock(l);
}

bool hvSvmEnsureThisCpu(uint64_t *hsavePa) {
	const int cpu = cpu_number();
	if (cpu < 0 || static_cast<uint32_t>(cpu) >= __atomic_load_n(&gHostSaveCount, __ATOMIC_ACQUIRE))
		return false;
	const uint64_t want = gHostSavePa[cpu];
	const HvSvmEnsure e = hvSvmEnsure(rdmsr64(kMsrEfer), rdmsr64(kMsrVmHsavePa), want);
	if (e.writeEfer) {
		wrmsr64(kMsrEfer, e.efer);
		if ((rdmsr64(kMsrEfer) & kHvEferSvme) == 0)
			return false;
	}
	if (e.writeHsave)
		wrmsr64(kMsrVmHsavePa, e.hsave);
	*hsavePa = want;
	return true;
}

void hvSvmNoteSuspend() { __atomic_fetch_add(&gSleepEpoch, 1, __ATOMIC_ACQ_REL); }
void hvSvmNoteResume() { __atomic_fetch_add(&gSleepEpoch, 1, __ATOMIC_ACQ_REL); }
uint64_t hvSvmSleepEpoch() { return __atomic_load_n(&gSleepEpoch, __ATOMIC_ACQUIRE); }

} // namespace RcpuHv
