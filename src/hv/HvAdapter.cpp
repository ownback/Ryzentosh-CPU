// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV over the kernel (ADR-0004 §3.2, §4.1-§4.4, §4.11; Architect rulings 1-6 on PR CPU#14). Each
// HvStartPlatform and HvPublishPlatform hook is one external call or one small group of them, with the meaning
// src/model/HvStart.h and HvSupportPublish.h document.
//
// Every trap runs hvCheckTrap, then the core (HvCore.cpp) when it may proceed. The callbacks reach the core:
// thread_destroy, task_destroy and volatile_state for the objects it set as targets; dispatch and preempt do nothing
// until the run loop exists (M2b item 2d); suspend and resume keep the clock commpage and the SVM sleep epoch. The
// kern.hv_support publish (§3.2) is compiled in only with RCPU_HV_PUBLISH (the publish-test and T16 builds) and runs
// from a thread call (ruling 5). The production build never publishes: no guest can run yet.
//
// Facts (25G241; the KDK symbol sets and xnu's osfmk/kern/hv_support_kext.h, studied only; ADR-0004 §4.1, A0):
//  - hv_set_traps, hv_set_callbacks, hv_release_callbacks, hv_get_support, _mh_execute_header and
//    getsegbynamefromheader are in com.apple.kpi.private; getsectdatafromheader and rdmsr_carefully in
//    com.apple.kpi.unsupported; vfs_rootvnode, vnode_put, sysctl_register_oid, sysctl_unregister_oid and
//    sysctl__kern_children in com.apple.kpi.bsd; sysctlbyname and os_log_create in com.apple.kpi.libkern;
//    thread_call_* and clock_interval_to_deadline in com.apple.kpi.mach.
//  - hv_set_traps(type, traps, count) keeps the pointer (the tables below are static) and refuses a second
//    registration. hv_trap_t is kern_return_t (*)(void *target, uint64_t arg); the entries here return uint32_t,
//    the same 32 bits in eax under the x86-64 SysV ABI.
//  - hv_set_callbacks takes hv_callbacks_t by value: eight function pointers, dispatch, preempt, suspend,
//    thread_destroy, task_destroy, volatile_state, resume, memory_pressure. memory_pressure is never called on x86
//    (O20), so it is NULL, as AppleHV registers it.
//  - The clock commpage (A0 Q4): one page, +0x00 tsc_base, +0x08 tsc_clock_last, +0x10 generation (>= 1). A reader
//    spins while generation is 0 or changes. suspend: clock_last += rdtsc - tsc_base, generation++; resume:
//    tsc_base = rdtsc, generation++. Both run on the boot CPU with every other CPU off (A0b B3).
//  - vfs_rootvnode() returns the root vnode with an iocount, released with vnode_put.

#include "HvAdapter.h"
#include "HvCore.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <mach-o/loader.h>
#include <mach/mach_time.h>
#include <os/log.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>

#include "../kext/Platform.h"
#include "../model/HvStart.h"
#include "../model/HvSupportPublish.h"
#include "../model/HvTraps.h"

using namespace RyzentoshCPUModel;

// ---- Build variants (Makefile VARIANT; never a boot-arg) ----------------------------------------------------------
// RCPU_HV_PUBLISH 1: schedule the §3.2 publish (hv-publish and the three T16 builds).
// RCPU_HV_T16 1, 2, 3: T16 (a) the decoder expects one byte of the frame form changed; (b) the bounds check uses
// __DATA,__data; (c) the publish runs from the thread call 30 s after start(), after the root mount.
#ifndef RCPU_HV_PUBLISH
#define RCPU_HV_PUBLISH 0
#endif
#ifndef RCPU_HV_T16
#define RCPU_HV_T16 0
#endif
#if RCPU_HV_T16 != 0 && !RCPU_HV_PUBLISH
#error "a T16 build publishes (RCPU_HV_PUBLISH=1)"
#endif
#if RCPU_HV_T16 < 0 || RCPU_HV_T16 > 3
#error "RCPU_HV_T16 is 0, 1, 2 or 3"
#endif

extern "C" {
// osfmk/kern/hv_support_kext.h, with the trap type as the model's (see the facts above).
enum { kRcpuHvTaskTrap = 0, kRcpuHvThreadTrap = 1 };
struct RcpuHvCallbacks {
	void (*dispatch)(void *vcpu);
	void (*preempt)(void *vcpu);
	void (*suspend)(void);
	void (*thread_destroy)(void *vcpu);
	void (*task_destroy)(void *vm);
	void (*volatile_state)(void *vcpu, int state);
	void (*resume)(void);
	void (*memory_pressure)(void);
};
kern_return_t hv_set_traps(int trap_type, const HvTrapFn *traps, unsigned trap_count);
kern_return_t hv_set_callbacks(RcpuHvCallbacks callbacks);
void hv_release_callbacks(void);
#if RCPU_HV_PUBLISH
int hv_get_support(void);
vnode_t vfs_rootvnode(void);
extern struct mach_header_64 _mh_execute_header;
struct segment_command_64 *getsegbynamefromheader(struct mach_header_64 *header, const char *seg_name);
void *getsectdatafromheader(struct mach_header_64 *header, const char *segname, const char *sectname,
                            unsigned long *size);
#endif
}

#define RCPU_HV_LOG(fmt, ...) os_log(hvLog(), "RyzentoshCPUHV: " fmt, ##__VA_ARGS__)
#define RCPU_HV_FAULT(fmt, ...) os_log_fault(hvLog(), "RyzentoshCPUHV: " fmt, ##__VA_ARGS__)

namespace RcpuHv {

namespace {

// ---- Constants ------------------------------------------------------------------------------------------------------

constexpr uint32_t kMsrVmCr = 0xC0010114u;
constexpr uint32_t kCommpageBytes = 4096;

#if RCPU_HV_T16 == 1
const char *const kBuildName = "t16a-shape";
#elif RCPU_HV_T16 == 2
const char *const kBuildName = "t16b-bounds";
#elif RCPU_HV_T16 == 3
const char *const kBuildName = "t16c-guard";
#elif RCPU_HV_PUBLISH
const char *const kBuildName = "publish-test";
#else
const char *const kBuildName = "production";
#endif

#if RCPU_HV_PUBLISH
#if RCPU_HV_T16 == 1
// T16 (a): one byte of the frame form changed (REX.W 48 -> REX.WB 49), as a new macOS build would present.
constexpr uint8_t kT16aFrameBytes[12] = {0x55, 0x49, 0x89, 0xe5, 0x8b, 0x05, 0, 0, 0, 0, 0x5d, 0xc3};
constexpr HvSupportShapes kShapes = {{kT16aFrameBytes, 12, 6}, {kHvSupportFramelessBytes, 7, 2}};
#else
constexpr HvSupportShapes kShapes = kHvSupportShapes;
#endif
#if RCPU_HV_T16 == 2
const char *const kSupportSection = "__data";   // T16 (b): not where the variable is
#else
const char *const kSupportSection = "__common";
#endif
constexpr uint32_t kPublishDelaySeconds = RCPU_HV_T16 == 3 ? 30 : 0;   // T16 (c)
#endif

// ---- State ----------------------------------------------------------------------------------------------------------

os_log_t gHvLog;
// probe()'s line is logged once per boot: every publishResource re-registers IOResources, and while the category is
// still empty (a no-go, until AppleHV's personality loads from the System KC) IOKit may probe this personality again.
bool gProbeLogged;

// The unload gate (ruling 4; reviewer F4): an HvTrapsGate, Registering from just before hv_set_traps(TASK) is called,
// then hvTrapsGateAfter(the call's result). Every unload question goes through hvUnloadAllowed(HvTrapsGate).
uint8_t gTrapsGate;
// start() runs once per boot (reviewer F7): an HvStartLatch, through hvStartOnce and hvStartLatchAllowsProbe.
uint8_t gStartLatch;
// The thread table failed after the task table: every task trap answers HV_ERROR (§4.2).
bool gTaskTrapsDisabled;

#if RCPU_HV_PUBLISH
thread_call_t gPublishCall;
#endif

// The clock commpage and its sysctl mirror (§4.11, A0 Q4).
struct HvClockPage {
	uint64_t tscBase;
	uint64_t clockLast;
	uint32_t generation;
};
IOBufferMemoryDescriptor *gCommpageMd;
HvClockPage *gClockPage;   // published with a release store once filled; the callbacks load it with acquire
struct {
	uint64_t tscBase;
	uint64_t clockLast;
	int generation;
} gClockMirror;

struct HvCtx {
	IOService *service;
};

HvCtx &ctx(void *c) { return *static_cast<HvCtx *>(c); }

// ---- Small helpers --------------------------------------------------------------------------------------------------

os_log_t hvLog() {
	os_log_t log = __atomic_load_n(&gHvLog, __ATOMIC_ACQUIRE);
	return log != nullptr ? log : OS_LOG_DEFAULT;
}

void initHvLog() {
	if (__atomic_load_n(&gHvLog, __ATOMIC_ACQUIRE) != nullptr)
		return;
	os_log_t log = os_log_create("com.ryzentosh.cpu", "hv");
	os_log_t expected = nullptr;
	(void)__atomic_compare_exchange_n(&gHvLog, &expected, log, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

inline uint64_t rdtsc() {
	uint32_t lo, hi;
	asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return static_cast<uint64_t>(hi) << 32 | lo;
}

// ---- The trap tables (§4.3; M1 stubs) -------------------------------------------------------------------------------

uint32_t runTrap(HvTrapKind kind, uint32_t index, void *target, uint64_t arg) {
	const HvTrapVerdict v =
		hvCheckTrap(kind, index, target, __atomic_load_n(&gTaskTrapsDisabled, __ATOMIC_ACQUIRE));
	if (!v.proceed)
		return v.result;
	return coreTrap(kind, index, target, arg);
}

template <HvTrapKind K, uint32_t I>
uint32_t trapEntry(void *target, uint64_t arg) {
	return runTrap(K, I, target, arg);
}

#define RCPU_HV_TRAPS(K)                                                                                             \
	{trapEntry<K, 0>,  trapEntry<K, 1>,  trapEntry<K, 2>,  trapEntry<K, 3>, trapEntry<K, 4>,                     \
	 trapEntry<K, 5>,  trapEntry<K, 6>,  trapEntry<K, 7>,  trapEntry<K, 8>, trapEntry<K, 9>,                     \
	 trapEntry<K, 10>, trapEntry<K, 11>, trapEntry<K, 12>, trapEntry<K, 13>}
constexpr HvTrapFn kTaskTraps[kHvTrapCount] = RCPU_HV_TRAPS(HvTrapKind::Task);
constexpr HvTrapFn kThreadTraps[kHvTrapCount] = RCPU_HV_TRAPS(HvTrapKind::Thread);
#undef RCPU_HV_TRAPS

// ---- The callbacks (§4.4) -------------------------------------------------------------------------------------------

// A commpage update: generation 0 while the fields change, then the next non-zero value (the reader's seqlock).
void clockUpdate(bool suspending) {
	HvClockPage *page = __atomic_load_n(&gClockPage, __ATOMIC_ACQUIRE);
	if (page == nullptr)
		return;
	const uint64_t now = rdtsc();
	uint32_t generation = page->generation + 1;
	if (generation == 0)
		generation = 1;
	__atomic_store_n(&page->generation, 0u, __ATOMIC_RELEASE);
	if (suspending)
		page->clockLast += now - page->tscBase;
	else
		page->tscBase = now;
	__atomic_store_n(&page->generation, generation, __ATOMIC_RELEASE);
	gClockMirror.tscBase = page->tscBase;
	gClockMirror.clockLast = page->clockLast;
	gClockMirror.generation = static_cast<int>(generation);
}

// xnu calls these only for a thread or task with an hv target. dispatch and preempt matter once a vCPU can run (2d).
void cbDispatch(void *) {}
void cbPreempt(void *) {}
void cbThreadDestroy(void *vcpu) { coreThreadDestroy(vcpu); }
void cbTaskDestroy(void *vm) { coreTaskDestroy(vm); }
void cbVolatileState(void *vcpu, int state) { coreVolatileState(vcpu, state); }
// Boot CPU, every other CPU off, no lock may be taken.
void cbSuspend() {
	clockUpdate(true);
	coreSuspend();
}
void cbResume() {
	clockUpdate(false);
	coreResume();
}

constexpr RcpuHvCallbacks kCallbacks = {cbDispatch, cbPreempt, cbSuspend, cbThreadDestroy,
                                        cbTaskDestroy, cbVolatileState, cbResume, nullptr};

} // namespace

IOBufferMemoryDescriptor *commpageDescriptor() { return gCommpageMd; }

bool clockRead(uint64_t *tscBase, uint64_t *clockLast) {
	const HvClockPage *page = __atomic_load_n(&gClockPage, __ATOMIC_ACQUIRE);
	if (page == nullptr)
		return false;
	// The reader's side of the seqlock (A0 Q4). suspend and resume write it only with every other CPU off, so a
	// retry is rare; the bound keeps an interrupts-off caller from spinning forever on a torn page.
	for (uint32_t tries = 0; tries < 1000; tries++) {
		const uint32_t g = __atomic_load_n(&page->generation, __ATOMIC_ACQUIRE);
		if (g == 0)
			continue;
		const uint64_t base = __atomic_load_n(&page->tscBase, __ATOMIC_RELAXED);
		const uint64_t last = __atomic_load_n(&page->clockLast, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&page->generation, __ATOMIC_RELAXED) == g) {
			*tscBase = base;
			*clockLast = last;
			return true;
		}
	}
	return false;
}
os_log_t logHandle() { return hvLog(); }

} // namespace RcpuHv

// ---- kern.hv.* (§4.11): AppleHV's own nodes, no vmx_* leaves until M2 ---------------------------------------------

SYSCTL_DECL(_kern);
SYSCTL_NODE(_kern, OID_AUTO, hv, CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, "Hypervisor");
SYSCTL_NODE(_kern_hv, OID_AUTO, clock, CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, "Hypervisor clock");
SYSCTL_QUAD(_kern_hv_clock, OID_AUTO, tsc_base, CTLFLAG_RD | CTLFLAG_LOCKED, &RcpuHv::gClockMirror.tscBase, "");
SYSCTL_QUAD(_kern_hv_clock, OID_AUTO, tsc_clock_last, CTLFLAG_RD | CTLFLAG_LOCKED, &RcpuHv::gClockMirror.clockLast,
            "");
SYSCTL_INT(_kern_hv_clock, OID_AUTO, generation, CTLFLAG_RD | CTLFLAG_LOCKED, &RcpuHv::gClockMirror.generation, 0,
           "");

namespace RcpuHv {

namespace {

struct sysctl_oid *const kSysctls[] = {
	&sysctl__kern_hv, &sysctl__kern_hv_clock, &sysctl__kern_hv_clock_tsc_base,
	&sysctl__kern_hv_clock_tsc_clock_last, &sysctl__kern_hv_clock_generation,
};

// ---- The log hook -------------------------------------------------------------------------------------------------

void hookLog(void *, const HvLogLine *line) {
	switch (line->event) {
	case HvLogEvent::HeaderSlide:
		RCPU_HV_LOG("kernel header at 0x%llx, its __TEXT vmaddr 0x%llx (O12)", line->a, line->b);
		break;
	case HvLogEvent::Published:
		RCPU_HV_LOG("kern.hv_support published: 1 stored at 0x%llx, mach_absolute_time %llu", line->a, line->b);
		break;
	case HvLogEvent::PublishRefused:
		RCPU_HV_FAULT("kern.hv_support not published: %s; it stays 0", hvPublishReasonString(line->publishReason));
		break;
	case HvLogEvent::NotOrdered:
		RCPU_HV_FAULT("kern.hv_support published, but the root was mounted by step 5 (HVSupportOrdered false)");
		break;
	case HvLogEvent::StartFailed:
		RCPU_HV_FAULT("start failed at %s; its earlier steps were undone, AppleHV can take the category",
		              hvStartStepString(line->step));
		break;
	case HvLogEvent::ThreadTrapsFailed:
		RCPU_HV_FAULT("the thread trap table didn't register: every task trap answers HV_ERROR and kern.hv_support "
		              "stays 0 (%s)", hvStartStepString(line->step));
		break;
	case HvLogEvent::Count:
		break;
	}
}

// ---- The start hooks (§4.2) ----------------------------------------------------------------------------------------

#if RCPU_HV_PUBLISH
void publishThreadCall(thread_call_param_t service, thread_call_param_t);
#endif

bool hookAllocRegistries(void *c) {
	const bool coreOk = coreAlloc();
#if RCPU_HV_PUBLISH
	// The service outlives the call: once the tables are registered it can't be terminated.
	gPublishCall = thread_call_allocate(publishThreadCall, ctx(c).service);
	const bool callOk = gPublishCall != nullptr;
#else
	(void)c;
	const bool callOk = true;
#endif
	if (coreOk && callOk)
		return true;
#if RCPU_HV_PUBLISH
	if (gPublishCall != nullptr)
		(void)thread_call_free(gPublishCall);
	gPublishCall = nullptr;
#endif
	if (coreOk)
		coreFree();
	return false;
}

void hookFreeRegistries(void *) {
#if RCPU_HV_PUBLISH
	(void)thread_call_free(gPublishCall);   // never entered before the tables
	gPublishCall = nullptr;
#endif
	coreFree();
}

bool hookSetCallbacks(void *) { return hv_set_callbacks(kCallbacks) == KERN_SUCCESS; }
// Before any table exists no target can be set, so nothing can be inside a callback but suspend/resume, which run
// with every other CPU off.
void hookReleaseCallbacks(void *) { hv_release_callbacks(); }

bool hookAllocCommpage(void *) {
	IOBufferMemoryDescriptor *md =
		IOBufferMemoryDescriptor::withOptions(kIOMemoryKernelUserShared, kCommpageBytes, kCommpageBytes);
	if (md == nullptr)
		return false;
	if (md->prepare() != kIOReturnSuccess) {
		md->release();
		return false;
	}
	auto *page = static_cast<HvClockPage *>(md->getBytesNoCopy());
	if (page == nullptr) {
		md->complete();
		md->release();
		return false;
	}
	bzero(page, kCommpageBytes);
	page->tscBase = rdtsc();
	page->clockLast = 0;
	page->generation = 1;
	gClockMirror.tscBase = page->tscBase;
	gClockMirror.clockLast = 0;
	gClockMirror.generation = 1;
	gCommpageMd = md;
	__atomic_store_n(&gClockPage, page, __ATOMIC_RELEASE);
	return true;
}

void hookFreeCommpage(void *) {
	__atomic_store_n(&gClockPage, static_cast<HvClockPage *>(nullptr), __ATOMIC_RELEASE);
	gCommpageMd->complete();
	gCommpageMd->release();
	gCommpageMd = nullptr;
}

bool hookRegisterSysctls(void *) {
	for (struct sysctl_oid *oid : kSysctls)
		sysctl_register_oid(oid);
	return true;
}

void hookUnregisterSysctls(void *) {
	for (uint32_t i = static_cast<uint32_t>(sizeof kSysctls / sizeof kSysctls[0]); i > 0; i--)
		sysctl_unregister_oid(kSysctls[i - 1]);
}

bool hookSetProperties(void *c) {
	IOService *s = ctx(c).service;
	return s->setProperty("HVBuild", kBuildName) && s->setProperty("HVSupportPublished", false) &&
	       s->setProperty("HVSupportReason", RCPU_HV_PUBLISH ? "pending" : "not-in-this-build");
}

void hookRemoveProperties(void *c) {
	IOService *s = ctx(c).service;
	s->removeProperty("HVBuild");
	s->removeProperty("HVSupportPublished");
	s->removeProperty("HVSupportReason");
}

bool hookSetTaskTraps(void *) {
	if (hvCheckTrapTable(kTaskTraps, kHvTrapCount, nullptr) != HvTrapTableCheck::Ok ||
	    hvCheckTrapTable(kThreadTraps, kHvTrapCount, nullptr) != HvTrapTableCheck::Ok)
		return false;
	__atomic_store_n(&gTrapsGate, static_cast<uint8_t>(HvTrapsGate::Registering), __ATOMIC_SEQ_CST);
	const bool ok = hv_set_traps(kRcpuHvTaskTrap, kTaskTraps, kHvTrapCount) == KERN_SUCCESS;
	__atomic_store_n(&gTrapsGate, static_cast<uint8_t>(hvTrapsGateAfter(ok)), __ATOMIC_SEQ_CST);
	return ok;
}

bool hookSetThreadTraps(void *) { return hv_set_traps(kRcpuHvThreadTrap, kThreadTraps, kHvTrapCount) == KERN_SUCCESS; }

void hookDisableTaskTraps(void *c) {
	__atomic_store_n(&gTaskTrapsDisabled, true, __ATOMIC_SEQ_CST);
	ctx(c).service->setProperty("HVSupportReason", hvStartStepString(HvStartStep::ThreadTraps));
}

void hookPublishResult(void *c, const HvPublishResult *r) {
	IOService *s = ctx(c).service;
	s->setProperty("HVSupportPublished", r->published);
	s->setProperty("HVSupportReason", hvPublishReasonString(r->reason));
	if (r->published)
		s->setProperty("HVSupportOrdered", r->ordered);
}

void hookSchedulePublish(void *) {
#if RCPU_HV_PUBLISH
	if (kPublishDelaySeconds == 0) {
		(void)thread_call_enter(gPublishCall);
	} else {
		uint64_t deadline = 0;
		clock_interval_to_deadline(kPublishDelaySeconds, kSecondScale, &deadline);
		(void)thread_call_enter_delayed(gPublishCall, deadline);
	}
#else
	RCPU_HV_LOG("this build doesn't publish kern.hv_support (M1: no VM can be created yet); it stays 0");
#endif
}

void hookRegisterService(void *c) { ctx(c).service->registerService(); }

void makeStartPlatform(HvStartPlatform &p, HvCtx *c) {
	p = {c, hookAllocRegistries, hookFreeRegistries, hookSetCallbacks, hookReleaseCallbacks, hookAllocCommpage,
	     hookFreeCommpage, hookRegisterSysctls, hookUnregisterSysctls, hookSetProperties, hookRemoveProperties,
	     hookSetTaskTraps, hookSetThreadTraps, hookDisableTaskTraps, hookPublishResult, hookSchedulePublish,
	     hookRegisterService, hookLog};
}

// ---- The publish hooks (§3.2) and the thread call (ruling 5) ------------------------------------------------------

#if RCPU_HV_PUBLISH
uint64_t pubAddress(void *) { return reinterpret_cast<uint64_t>(&hv_get_support); }

// hv_get_support is in the kernel's __TEXT, mapped readable; a few bytes past its end are the next function's.
const uint8_t *pubCode(void *, uint64_t address, uint32_t) { return reinterpret_cast<const uint8_t *>(address); }

bool pubSection(void *, uint64_t *headerAddr, uint64_t *textVmaddr, uint64_t *sectAddr, uint64_t *sectSize) {
	struct mach_header_64 *header = &_mh_execute_header;
	const struct segment_command_64 *text = getsegbynamefromheader(header, "__TEXT");
	unsigned long size = 0;
	void *sect = getsectdatafromheader(header, "__DATA", kSupportSection, &size);
	if (text == nullptr || sect == nullptr)
		return false;
	*headerAddr = reinterpret_cast<uint64_t>(header);
	*textVmaddr = text->vmaddr;
	*sectAddr = reinterpret_cast<uint64_t>(sect);
	*sectSize = size;
	return true;
}

void *pubRoot(void *) { return vfs_rootvnode(); }
void pubPut(void *, void *vnode) { (void)vnode_put(static_cast<vnode_t>(vnode)); }
int32_t pubGetSupport(void *) { return hv_get_support(); }

bool pubSysctl(void *, int32_t *value, size_t *length) {
	int v = 0;
	size_t len = sizeof v;
	const bool ok = sysctlbyname("kern.hv_support", &v, &len, nullptr, 0) == 0;
	*value = v;
	*length = len;
	return ok;
}

// xchg: sequentially consistent (condition 9). The address passed the bounds check.
void pubStore(void *, uint64_t address, int32_t value) {
	(void)__atomic_exchange_n(reinterpret_cast<int32_t *>(address), value, __ATOMIC_SEQ_CST);
}

uint64_t pubNow(void *) { return mach_absolute_time(); }

void publishThreadCall(thread_call_param_t service, thread_call_param_t) {
	HvCtx c = {static_cast<IOService *>(service)};
	HvStartPlatform sp;
	makeStartPlatform(sp, &c);
	const HvPublishPlatform pp = {&c, pubAddress, pubCode, pubSection, pubRoot, pubPut, pubGetSupport,
	                              pubSysctl, pubStore, pubNow, hookLog};
	const int before = hv_get_support();
	(void)hvDeferredPublish(sp, pp, kShapes);
	const int after = hv_get_support();
	// T16: the value before and after the attempt, from hv_get_support() (§9).
	RCPU_HV_LOG("%s build: hv_get_support() read %d before the publish attempt and %d after it", kBuildName, before,
	            after);
}
#endif

} // namespace

// ---- The entry points ----------------------------------------------------------------------------------------------

HvCpuInfo readCpuInfo() {
	using RyzentoshCPUPlatform::cpuid;
	HvCpuInfo c = {};
	uint32_t a, b, cx, d;
	cpuid(0, 0, a, b, cx, d);
	c.leaf0Ebx = b;
	c.leaf0Ecx = cx;
	c.leaf0Edx = d;
	cpuid(1, 0, a, b, cx, d);
	c.leaf1Eax = a;
	cpuid(0x80000000u, 0, a, b, cx, d);
	c.extMaxLeaf = a;
	if (c.extMaxLeaf >= 0x80000001u && c.extMaxLeaf <= 0x8000FFFFu) {
		cpuid(0x80000001u, 0, a, b, cx, d);
		c.ext1Ecx = cx;
	}
	if (c.extMaxLeaf >= kHvExtLeafSvm && c.extMaxLeaf <= 0x8000FFFFu) {
		cpuid(kHvExtLeafSvm, 0, a, b, cx, d);
		c.svmEbx = b;
		c.svmEdx = d;
	}
	if ((c.ext1Ecx & kHvExt1EcxSvm) != 0)
		c.vmCrRead = RyzentoshCPUPlatform::readMsrSafely(kMsrVmCr, c.vmCr);
	return c;
}

bool probeAllowed() { return hvStartLatchAllowsProbe(&gStartLatch); }

HvProbeReason probeHv() {
	initHvLog();
	const HvCpuInfo c = readCpuInfo();
	const HvProbeReason reason = hvProbe(c);
	bool expected = false;
	if (!__atomic_compare_exchange_n(&gProbeLogged, &expected, true, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return reason;
	if (reason == HvProbeReason::None)
		RCPU_HV_LOG("probe: SVM usable (NASID %u, SVM EDX 0x%08x, VM_CR 0x%llx); taking the AppleHV category",
		            c.svmEbx, c.svmEdx, c.vmCr);
	else
		RCPU_HV_FAULT("probe declined: %s (VM_CR 0x%llx, read %d); AppleHV takes the category",
		              hvProbeReasonString(reason), c.vmCr, c.vmCrRead ? 1 : 0);
	return reason;
}

bool startHv(IOService *service) {
	initHvLog();
	HvCtx c = {service};
	HvStartPlatform p;
	makeStartPlatform(p, &c);
	const HvStartResult r = hvStartOnce(&gStartLatch, p);
	if (r.skipped)
		return false;   // an earlier start() this boot ran (and logged); nothing runs again
	if (r.started && r.failed == HvStartStep::None)
		RCPU_HV_LOG("started (%s build): callbacks, commpage, kern.hv.clock and both trap tables registered",
		            kBuildName);
	return r.started;
}

bool trapsRegistered() {
	return !hvUnloadAllowed(static_cast<HvTrapsGate>(__atomic_load_n(&gTrapsGate, __ATOMIC_SEQ_CST)));
}

} // namespace RcpuHv

extern "C" int rcpu_hv_unload_allowed(void) { return RcpuHv::trapsRegistered() ? 0 : 1; }
