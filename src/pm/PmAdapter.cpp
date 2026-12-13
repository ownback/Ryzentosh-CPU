// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The PmPlatform hooks over the kernel (ADR-0002 §5.2-§5.3, §5.7, §7, §12). Each hook is one external call or one
// small group of them, in the order and with the meaning PmGate.h documents. Every OSObject this file obtains is
// released on every path: the CPU providers and ACPI0007 nubs it retains are released when the worker ends, the last
// _CST result when the next one is evaluated or the worker ends, and every matching dictionary and iterator at once.
//
// Facts (25G241; the KDK and the SDK's Kernel.framework headers, checked 2026-12-12):
//  - waitForMatchingService doesn't consume the matching dictionary and returns a retained service;
//    getMatchingServices doesn't consume it and returns an iterator the caller releases (IOService.h).
//  - IOACPIPlatformDevice::evaluateObject returns a retained object: Integer -> OSNumber, Buffer -> OSData,
//    Package -> OSArray, String -> OSString (IOACPIPlatformDevice.h; AppleACPIPlatform).
//  - getACPITableData returns a borrowed `const OSData *`: IOACPIFamily's IOACPIPlatformDevice::getACPITableData
//    tail-calls the platform expert's, and AppleACPIPlatformExpert::getACPITableData returns
//    OSDynamicCast(OSData, <its table dictionary>->getObject(key)) without a retain (both read as mnemonics from the
//    KDK binaries; ADR-0002 §12 item 15). It is never released here.
//  - Exports: pmKextRegister, pmCPUControl, getsectdatafromheader, real_ncpus, ml_get_apicid, cpu_number in
//    com.apple.kpi.unsupported; _mh_execute_header and getsegbynamefromheader in com.apple.kpi.private;
//    sysctlbyname and os_log_create in com.apple.kpi.libkern; kernel_thread_start, thread_deallocate,
//    thread_terminate, current_thread in com.apple.kpi.mach; sysctl_register_oid in com.apple.kpi.bsd (RE note §2,
//    ADR-0002 §5.1, the KDK symbol sets). The kernel-private ones aren't declared in the SDK headers, so they are
//    declared below with the kernel's signatures (public xnu: osfmk/i386/pmCPU.h, osfmk/mach-o/getsect.c,
//    osfmk/i386/mp.h, osfmk/i386/cpu_number.h; studied only).

#include "PmAdapter.h"

#include <IOKit/IOLib.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <kern/thread.h>
#include <libkern/OSAtomic.h>
#include <libkern/sysctl.h>
#include <mach-o/loader.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>

#include "../kext/SysctlParents.h"
#include "../model/PmGate.h"
#include "PmIdle.h"
#include "PmLog.h"

using namespace RyzentoshCPUModel;

extern "C" {
kern_return_t pmKextRegister(uint32_t version, PmDispatchTable *table, PmCallbacks *callbacks);
int pmCPUControl(uint32_t cmd, void *datap);
extern struct mach_header_64 _mh_execute_header;
struct segment_command_64 *getsegbynamefromheader(struct mach_header_64 *header, const char *seg_name);
void *getsectdatafromheader(struct mach_header_64 *header, const char *segname, const char *sectname,
                            unsigned long *size);
extern unsigned int real_ncpus;
uint32_t ml_get_apicid(uint32_t cpu);
}

namespace RcpuPm {

namespace {

constexpr uint32_t kAcpiNodes = 256;     // a _CST of 16 entries needs 1 + 17 + 64
constexpr uint32_t kAcpiDepth = 4;
constexpr uint32_t kTextBytes = 384;
constexpr uint32_t kPathBytes = 160;

// Everything the worker holds. Allocated once on the worker (IOMallocZero), freed when it ends; the arena it points
// to is freed only when no block was built.
struct PmAdapterState {
	PmGateWork work;
	PmArena arena;
	IOACPIPlatformDevice *cpuProviders[kMaxCpus];   // retained, by nub index
	uint32_t cpuNumbers[kMaxCpus];
	bool cpuNumberKnown[kMaxCpus];
	uint32_t cpuProviderCount;
	IOACPIPlatformDevice *devices[kMaxAcpiProcDevices];   // retained, by device index
	uint32_t deviceCount;
	OSObject *lastCst;                                    // retained: the tree the AcpiObject view points into
	AcpiObject nodes[kAcpiNodes];
	uint32_t nodeCount;
	uint32_t sameCstNubs;                                 // nubs whose _CST equals nub 0's (one log line)
	uint64_t workerStartNs;                               // mach_absolute_time (ns on x86) as the worker started
	uint64_t registeredAtNs;                              // the same, right after step 12; 0 if not registered
	char uuid[48];
	char text[kTextBytes];
	char path[kPathBytes];
};

struct PmAdapter {
	IOService *service;
	PmAdapterState *state;       // NULL in start()
	thread_continue_t worker;    // start() only
};

uint32_t gClaim;       // the single-instance claim (claimPmInstance), never released
bool gRegistered;      // set once, after §5.3 step 12

PmAdapter &adapter(void *ctx) { return *static_cast<PmAdapter *>(ctx); }

// ---- Small helpers -------------------------------------------------------------------------------------------------

template <class T>
void releaseAndClear(T *&o) {
	if (o != nullptr) {
		o->release();
		o = nullptr;
	}
}

void releaseHeld(PmAdapterState &st) {
	for (uint32_t i = 0; i < kMaxCpus; i++)
		releaseAndClear(st.cpuProviders[i]);
	for (uint32_t i = 0; i < kMaxAcpiProcDevices; i++)
		releaseAndClear(st.devices[i]);
	st.cpuProviderCount = st.deviceCount = 0;
	releaseAndClear(st.lastCst);
}

// A uint32_t property: an OSNumber, or an OSData of 4 or 8 bytes (little endian).
bool readU32(IORegistryEntry *e, const char *key, uint32_t &out) {
	OSObject *o = e->copyProperty(key);
	bool ok = false;
	if (OSNumber *n = OSDynamicCast(OSNumber, o)) {
		const uint64_t v = n->unsigned64BitValue();
		ok = v <= UINT32_MAX;
		out = static_cast<uint32_t>(v);
	} else if (OSData *d = OSDynamicCast(OSData, o)) {
		const uint8_t *b = static_cast<const uint8_t *>(d->getBytesNoCopy());
		const unsigned len = d->getLength();
		if (b != nullptr && (len == 4 || len == 8)) {
			uint64_t v = 0;
			for (unsigned i = 0; i < len; i++)
				v |= static_cast<uint64_t>(b[i]) << (8 * i);
			ok = v <= UINT32_MAX;
			out = static_cast<uint32_t>(v);
		}
	}
	if (o != nullptr)
		o->release();
	return ok;
}

PmCpuidRegs cpuidLeaf(uint32_t leaf) {
	uint32_t a, b, c, d;
	asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(0u));
	return PmCpuidRegs {a, b, c, d};
}

// The running range of one kernel segment, from _mh_execute_header (ADR-0004 condition 3, KernelShape.h).
bool kernelSegment(const char *name, KernelRange &out) {
	const struct segment_command_64 *text = getsegbynamefromheader(&_mh_execute_header, "__TEXT");
	const struct segment_command_64 *seg = getsegbynamefromheader(&_mh_execute_header, name);
	if (text == nullptr || seg == nullptr)
		return false;
	return slideSection(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&_mh_execute_header)), text->vmaddr,
	                    seg->vmaddr, seg->vmsize, out);
}

// A sysctl read into a zeroed buffer; false on an error.
bool readSysctl(const char *name, void *buf, size_t &len) { return sysctlbyname(name, buf, &len, nullptr, 0) == 0; }

const char *cstSourceString(uint64_t s) {
	switch (static_cast<CstSource>(s)) {
	case CstSource::Provider: return "provider";
	case CstSource::Device: return "device";
	case CstSource::Halt: return "none";
	default: return "unknown";
	}
}

const char *haltReasonString(uint64_t r) {
	switch (static_cast<CstHaltReason>(r)) {
	case CstHaltReason::None: return "";
	case CstHaltReason::NoDevice: return " (no ACPI0007 device with this _UID)";
	case CstHaltReason::Ambiguous: return " (two or more ACPI0007 devices with this _UID)";
	case CstHaltReason::DeviceHasNoCst: return " (the matching device has no _CST)";
	case CstHaltReason::DeviceListInvalid: return " (too many ACPI0007 devices)";
	default: return " (unknown)";
	}
}

const char *methodString(CStateMethod m) {
	switch (m) {
	case CStateMethod::Halt: return "hlt";
	case CStateMethod::Mwait: return "mwait";
	case CStateMethod::Port: return "io";
	default: return "?";
	}
}

// "C1 hlt 0x0 1us, C2 io 0x414 18us, ..." into buf.
void formatStates(const CState *states, uint32_t count, char *buf, size_t size) {
	size_t used = 0;
	buf[0] = '\0';
	for (uint32_t i = 0; i < count && i < kMaxCStates && used < size; i++) {
		const int n = snprintf(buf + used, size - used, "%sC%u %s 0x%llx %uus", i == 0 ? "" : ", ",
		                       states[i].acpiType, methodString(states[i].method),
		                       static_cast<unsigned long long>(states[i].address), states[i].latencyUs);
		if (n < 0 || static_cast<size_t>(n) >= size - used)
			break;   // truncated: snprintf has terminated it
		used += static_cast<size_t>(n);
	}
}

// ---- The ACPI object view (AcpiObject.h) ----------------------------------------------------------------------------

AcpiObject *allocNodes(PmAdapterState &st, uint32_t n) {
	if (n > kAcpiNodes - st.nodeCount)
		return nullptr;
	AcpiObject *p = &st.nodes[st.nodeCount];
	st.nodeCount += n;
	return p;
}

void setNode(AcpiObject &o, AcpiKind kind) {
	o.kind = kind;
	o.integer = 0;
	o.bytes = nullptr;
	o.length = 0;
	o.elements = nullptr;
	o.count = 0;
}

// The tree stays owned by st.lastCst; the view points into it. A package too deep or too large for the node pool
// fails the whole evaluation (the gate treats it as a failed _CST for that CPU).
bool convertAcpi(PmAdapterState &st, OSObject *o, AcpiObject &out, uint32_t depth) {
	setNode(out, AcpiKind::Other);
	if (OSNumber *n = OSDynamicCast(OSNumber, o)) {
		out.kind = AcpiKind::Integer;
		out.integer = n->unsigned64BitValue();
	} else if (OSData *d = OSDynamicCast(OSData, o)) {
		out.kind = AcpiKind::Buffer;
		out.bytes = static_cast<const uint8_t *>(d->getBytesNoCopy());
		out.length = d->getLength();
	} else if (OSString *s = OSDynamicCast(OSString, o)) {
		out.kind = AcpiKind::String;
		out.bytes = reinterpret_cast<const uint8_t *>(s->getCStringNoCopy());
		out.length = s->getLength();
	} else if (OSArray *a = OSDynamicCast(OSArray, o)) {
		if (depth >= kAcpiDepth)
			return false;
		const uint32_t count = a->getCount();
		AcpiObject *elements = allocNodes(st, count);
		if (elements == nullptr && count != 0)
			return false;
		for (uint32_t i = 0; i < count; i++)
			if (!convertAcpi(st, a->getObject(i), elements[i], depth + 1))
				return false;
		out.kind = AcpiKind::Package;
		out.elements = elements;
		out.count = count;
	}
	return true;
}

// ---- The hooks (PmGate.h's PmPlatform, in its order) ---------------------------------------------------------------

bool hookStartThread(void *ctx) {
	PmAdapter &a = adapter(ctx);
	a.service->retain();   // the worker's; it releases it when it ends
	thread_t thread = nullptr;
	if (kernel_thread_start(a.worker, a.service, &thread) != KERN_SUCCESS) {
		a.service->release();
		return false;
	}
	thread_deallocate(thread);
	return true;
}

bool hookWaitForPlatform(void *) {
	OSDictionary *matching = IOService::serviceMatching("IOPlatformExpertDevice");
	if (matching == nullptr)
		return false;
	IOService *expert = IOService::waitForMatchingService(matching, UINT64_MAX);
	matching->release();
	if (expert == nullptr)
		return false;
	expert->release();
	return true;
}

// The service-plane children of `e`, retained in an array (NULL without memory). A snapshot, so no registry iterator
// is held while the caller blocks; retried while the child set changes under the iterator.
OSArray *copyChildren(IORegistryEntry *e) {
	for (uint32_t attempt = 0; attempt < 8; attempt++) {
		OSIterator *it = e->getChildIterator(gIOServicePlane);
		if (it == nullptr)
			return nullptr;
		OSArray *a = OSArray::withCapacity(128);
		if (a != nullptr)
			while (OSObject *o = it->getNextObject())
				a->setObject(o);
		const bool valid = it->isValid();
		it->release();
		if (a == nullptr || valid)
			return a;
		a->release();
	}
	return nullptr;
}

// §5.2 step 1.3. The nubs are found as the platform expert's children, not with getMatchingServices: that only returns
// services already in the matched state (25G241: IOService::getMatchingServices passes kIOServiceMatchedState to
// copyExistingServices), and AppleACPIPlatform registers its nubs asynchronously (registerService(0) at 0x2d57 and
// 0x3417), so right after the expert's start() some are still matching, and those are exactly the ones to wait for
// (ADR-0002 §12 item 26). Every nub is a direct child of the expert (§5.2 step 1.2). compareName is the test that
// IONameMatch (nameMatching) applies, through the platform expert's compareNubName for a platform nub.
void hookWaitQuietNubs(void *) {
	IOService *expert = IOService::getPlatform();
	OSString *processor = OSString::withCString("processor");
	OSString *acpi0007 = OSString::withCString("ACPI0007");
	OSArray *children = expert != nullptr ? copyChildren(expert) : nullptr;
	if (children != nullptr) {
		for (unsigned i = 0; i < children->getCount(); i++) {
			IOService *nub = OSDynamicCast(IOService, children->getObject(i));
			if (nub != nullptr && ((processor != nullptr && nub->compareName(processor)) ||
			                       (acpi0007 != nullptr && nub->compareName(acpi0007))))
				nub->waitQuiet(UINT64_MAX);
		}
		children->release();
	}
	releaseAndClear(processor);
	releaseAndClear(acpi0007);
}

uint32_t hookCollectCpuNubs(void *ctx, CpuNub *out, uint32_t max) {
	PmAdapterState &st = *adapter(ctx).state;
	for (uint32_t i = 0; i < kMaxCpus; i++) {
		releaseAndClear(st.cpuProviders[i]);
		st.cpuNumberKnown[i] = false;
	}
	st.cpuProviderCount = 0;
	OSDictionary *matching = IOService::serviceMatching("AppleACPICPU");
	if (matching == nullptr)
		return 0;
	OSIterator *it = IOService::getMatchingServices(matching);
	matching->release();
	if (it == nullptr)
		return 0;
	uint32_t n = 0;
	while (OSObject *o = it->getNextObject()) {
		IOService *cpu = OSDynamicCast(IOService, o);
		if (cpu == nullptr)
			continue;
		if (n < max && n < kMaxCpus) {
			CpuNub &nub = out[n];
			nub.propsOk = false;
			nub.number = nub.processorId = nub.lapic = 0;
			nub.hasOwnCst = false;
			IOACPIPlatformDevice *dev = OSDynamicCast(IOACPIPlatformDevice, cpu->getProvider());
			if (dev != nullptr) {
				dev->retain();
				st.cpuProviders[n] = dev;
				const bool number = readU32(dev, "processor-number", nub.number);
				const bool id = readU32(dev, "processor-id", nub.processorId);
				const bool lapic = readU32(dev, "processor-lapic", nub.lapic);
				nub.propsOk = number && id && lapic;
				st.cpuNumbers[n] = nub.number;
				st.cpuNumberKnown[n] = number;
				nub.hasOwnCst = dev->validateObject("_CST") == kIOReturnSuccess;
			}
			st.cpuProviderCount = n + 1;
		}
		n++;
	}
	it->release();
	return n;
}

uint32_t hookCollectAcpiDevices(void *ctx, AcpiProcDevice *out, uint32_t max) {
	PmAdapterState &st = *adapter(ctx).state;
	for (uint32_t i = 0; i < kMaxAcpiProcDevices; i++)
		releaseAndClear(st.devices[i]);
	st.deviceCount = 0;
	OSDictionary *matching = IOService::nameMatching("ACPI0007");
	if (matching == nullptr)
		return 0;
	OSIterator *it = IOService::getMatchingServices(matching);
	matching->release();
	if (it == nullptr)
		return 0;
	uint32_t n = 0;
	while (OSObject *o = it->getNextObject()) {
		IOACPIPlatformDevice *dev = OSDynamicCast(IOACPIPlatformDevice, o);
		if (dev == nullptr)
			continue;
		if (n < max && n < kMaxAcpiProcDevices) {
			AcpiProcDevice &d = out[n];
			UInt64 uid = 0;
			d.uidIsInteger = dev->evaluateInteger("_UID", &uid) == kIOReturnSuccess;
			d.uid = d.uidIsInteger ? uid : 0;
			d.hasCst = dev->validateObject("_CST") == kIOReturnSuccess;
			dev->retain();
			st.devices[n] = dev;
			st.deviceCount = n + 1;
		}
		n++;
	}
	it->release();
	return n;
}

const AcpiObject *hookEvaluateCst(void *ctx, CstSource source, uint32_t index) {
	PmAdapterState &st = *adapter(ctx).state;
	releaseAndClear(st.lastCst);
	st.nodeCount = 0;
	IOACPIPlatformDevice *dev = nullptr;
	if (source == CstSource::Provider && index < st.cpuProviderCount)
		dev = st.cpuProviders[index];
	else if (source == CstSource::Device && index < st.deviceCount)
		dev = st.devices[index];
	if (dev == nullptr)
		return nullptr;
	OSObject *result = nullptr;
	const IOReturn ret = dev->evaluateObject("_CST", &result);
	if (result == nullptr)
		return nullptr;
	st.lastCst = result;
	if (ret != kIOReturnSuccess)
		return nullptr;
	AcpiObject *root = allocNodes(st, 1);
	if (root == nullptr || !convertAcpi(st, result, *root, 0))
		return nullptr;
	return root;
}

bool hookReadFadtTable(void *ctx, const uint8_t **table, uint32_t *length) {
	PmAdapterState &st = *adapter(ctx).state;
	// CPU 0's provider (§5.2 step 5, §12 item 14); the first nub if no provider says 0.
	IOACPIPlatformDevice *dev = nullptr;
	for (uint32_t i = 0; i < st.cpuProviderCount && dev == nullptr; i++)
		if (st.cpuNumberKnown[i] && st.cpuNumbers[i] == 0)
			dev = st.cpuProviders[i];
	if (dev == nullptr && st.cpuProviderCount != 0)
		dev = st.cpuProviders[0];
	if (dev == nullptr)
		return false;
	const OSData *fadt = dev->getACPITableData("FACP", 0);   // borrowed: never released (see the facts above)
	if (fadt == nullptr || fadt->getBytesNoCopy() == nullptr)
		return false;
	*table = static_cast<const uint8_t *>(fadt->getBytesNoCopy());
	*length = fadt->getLength();
	return true;
}

uint16_t hookReadPort16(void *, uint16_t port) {
	uint16_t v;
	asm volatile("inw %w1, %w0" : "=a"(v) : "Nd"(port) : "memory");
	return v;
}

uint64_t hookPmKextRegisterAddress(void *) {
	return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&pmKextRegister));
}

uint64_t hookPmCPUControlAddress(void *) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&pmCPUControl)); }

// Only bytes inside the running kernel's __TEXT (or __TEXT_EXEC, on a kernel that has one) are read.
const uint8_t *hookCodeBytes(void *, uint64_t address, uint32_t length) {
	KernelRange r = {0, 0};
	if ((kernelSegment("__TEXT", r) && rangeHolds(r, address, length, 1)) ||
	    (kernelSegment("__TEXT_EXEC", r) && rangeHolds(r, address, length, 1)))
		return reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(address));
	return nullptr;
}

bool hookCommonSection(void *, uint64_t *headerAddr, uint64_t *textVmaddr, uint64_t *sectAddr, uint64_t *sectSize) {
	const struct segment_command_64 *text = getsegbynamefromheader(&_mh_execute_header, "__TEXT");
	unsigned long size = 0;
	void *sect = getsectdatafromheader(&_mh_execute_header, "__DATA", "__common", &size);
	if (text == nullptr || sect == nullptr)
		return false;
	*headerAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&_mh_execute_header));
	*textVmaddr = text->vmaddr;
	*sectAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(sect));
	*sectSize = size;
	return true;
}

uint64_t hookReadKernelPointer(void *, uint64_t address) {
	return __atomic_load_n(reinterpret_cast<const uint64_t *>(static_cast<uintptr_t>(address)), __ATOMIC_ACQUIRE);
}

bool hookXcpmMode(void *, int64_t *mode) {
	union {
		int64_t q;
		int32_t i;
	} v;
	v.q = 0;
	size_t len = sizeof v;
	if (!readSysctl("machdep.xcpm.mode", &v, len))
		return false;
	if (len == sizeof(int32_t))
		*mode = v.i;
	else if (len == sizeof(int64_t))
		*mode = v.q;
	else
		return false;
	return true;
}

// The arena is sized here, when real_ncpus is final (§3.5: before the first AppleACPICPU is published, and this runs
// after the wait of §5.2 step 1), and allocated once, wired. The gate itself refuses a CPU count outside 1..64 at
// step 3, and a missing or short buffer at step 10 (block-buffer).
void allocateArena(PmAdapterState &st, uint32_t cpus) {
	if (st.arena.bytes != nullptr || cpus == 0 || cpus > kMaxCpus)
		return;
	const uint32_t line = monitorLineBytes(cpuidLeaf(5).ebx);
	const uint64_t size = pmArenaBytes(line, cpus, cpus) + line;
	const vm_offset_t align = line < PAGE_SIZE ? line : PAGE_SIZE;
	void *bytes = IOMallocAligned(static_cast<vm_size_t>(size), align);
	st.arena.bytes = static_cast<uint8_t *>(bytes);
	st.arena.size = bytes != nullptr ? size : 0;
}

uint32_t hookRealNcpus(void *ctx) {
	const uint32_t n = real_ncpus;
	allocateArena(*adapter(ctx).state, n);
	return n;
}

uint32_t hookApicId(void *, uint32_t cpu) { return ml_get_apicid(cpu); }

bool hookIsInactive(void *ctx) { return adapter(ctx).service->isInactive(); }

void hookRegisterCallbacksOnly(void *, uint32_t version, PmCallbacks *callbacks) {
	(void)pmKextRegister(version, nullptr, callbacks);   // a NULL table only fills the callbacks (§3.1)
}

uintptr_t hookGetLcpu(void *, const PmCallbacks *callbacks, uint32_t cpu) {
	if (callbacks->getLcpu == nullptr)
		return 0;
	return reinterpret_cast<uintptr_t>(callbacks->getLcpu(static_cast<int>(cpu)));
}

uint32_t hookLcpuCpuNum(void *, uintptr_t lcpu) { return lcpuCpuNum(lcpu); }

PmCpuidRegs hookCpuid(void *, uint32_t leaf) { return cpuidLeaf(leaf); }

// The last call of step 12: registration is complete when it returns (C1's "time from boot to registration").
void hookInitComplete(void *ctx, const PmCallbacks *callbacks) {
	callbacks->initComplete();
	if (PmAdapterState *st = adapter(ctx).state)
		st->registeredAtNs = mach_absolute_time();
}

// §12 item 32: the only place gPmBlocks is set. The gate calls it once, when step 10 has built the blocks, before
// step 11 and before registerDispatch (in the dry run at the same point).
void hookPublishBlocks(void *, const PmBlocks *blocks) { publishPmBlocks(*blocks); }

void hookPublishPhase(void *ctx, PmGatePhase phase) {
	adapter(ctx).service->setProperty("CStatesPhase", pmGatePhaseString(phase));
}

void hookPublishRegistered(void *ctx) {
	adapter(ctx).service->setProperty("CStatesRegistered", true);
}

void hookPublishRefusal(void *ctx, PmGateReason reason) {
	IOService *s = adapter(ctx).service;
	s->setProperty("CStatesRegistered", false);
	s->setProperty("CStatesReason", pmGateReasonString(reason));
}

void logCst(PmAdapterState *st, const PmGateLogLine &l) {
	const uint32_t i = l.index;
	const uint64_t source = l.a;
	const uint32_t device = static_cast<uint32_t>(l.b >> 8);
	const uint32_t kept = static_cast<uint32_t>(l.c & 0xFF);
	const uint32_t status = static_cast<uint32_t>((l.c >> 8) & 0xFF);
	const bool failed = (l.c & (1u << 17)) != 0;
	if (st == nullptr || i >= kMaxCpus) {
		RCPU_PM_LOG("_CST of nub %u: source %{public}s, %u states", i, cstSourceString(source), kept);
		return;
	}
	const PmGateWork &w = st->work;
	// One line when the CPUs agree (§5.7): nub 0 in full, later nubs only when they differ from it.
	if (i != 0 && w.choices[i].source == w.choices[0].source && sameCStateTable(w.tables[i], w.tables[0]) &&
	    w.cstReports[i].status == w.cstReports[0].status) {
		st->sameCstNubs++;
		return;
	}
	st->path[0] = '\0';
	IOACPIPlatformDevice *dev = nullptr;
	if (static_cast<CstSource>(source) == CstSource::Provider && i < st->cpuProviderCount)
		dev = st->cpuProviders[i];
	else if (static_cast<CstSource>(source) == CstSource::Device && device < st->deviceCount)
		dev = st->devices[device];
	if (dev != nullptr) {
		int len = static_cast<int>(sizeof st->path);
		if (!dev->getPath(st->path, &len, gIOACPIPlane))
			snprintf(st->path, sizeof st->path, "%s", dev->getName());
	}
	formatStates(w.tables[i].states, w.tables[i].count, st->text, sizeof st->text);
	RCPU_PM_LOG("_CST of nub %u (cpu %u): from the %{public}s %{public}s%{public}s; %{public}s%{public}s%u states kept, "
	            "package status %u: %{public}s",
	            i,
	            w.nubs[i].number, cstSourceString(source), st->path, haltReasonString(l.b & 0xFF),
	            (l.c & (1u << 16)) != 0 ? "evaluated, " : "", failed ? "evaluation failed, " : "", kept, status,
	            st->text);
}

void hookLog(void *ctx, const PmGateLogLine *line) {
	PmAdapterState *st = adapter(ctx).state;
	const PmGateLogLine &l = *line;
	switch (l.kind) {
	case PmGateLogKind::Fault:
		// The one fault line of a refusal (§5.3). Thread-start and worker-memory come before any check (kPmNoCheck).
		if (l.index < kPmGateCheckCount) {
			RCPU_PM_FAULT("refused: %{public}s (check %{public}s); the kernel's hlt idle stays",
			              pmGateReasonString(l.reason), pmGateCheckString(static_cast<PmGateCheck>(l.index)));
		} else {
			RCPU_PM_FAULT("refused: %{public}s; the kernel's hlt idle stays", pmGateReasonString(l.reason));
		}
		break;
	case PmGateLogKind::Declined:
		RCPU_PM_LOG("another instance holds the claim; declining");
		break;
	case PmGateLogKind::CpuNub:
		RCPU_PM_LOG("cpu nub %u: processor-number %llu, processor-id %llu, processor-lapic 0x%llx", l.index,
		            static_cast<unsigned long long>(l.a), static_cast<unsigned long long>(l.b),
		            static_cast<unsigned long long>(l.c));
		break;
	case PmGateLogKind::Cst:
		logCst(st, l);
		break;
	case PmGateLogKind::Fadt:
		if (st != nullptr && st->sameCstNubs != 0)
			RCPU_PM_LOG("%u more nubs read the same _CST as nub 0", st->sameCstNubs);
		RCPU_PM_LOG("FADT: PM1a status port 0x%llx, PM1b status port 0x%llx, PM1a control port 0x%llx, CST_CNT %llu, "
		            "type-3 drop %llu",
		            static_cast<unsigned long long>(l.a & 0xFFFF), static_cast<unsigned long long>((l.a >> 16) & 0xFFFF),
		            static_cast<unsigned long long>(l.c), static_cast<unsigned long long>(l.b & 0xFF),
		            static_cast<unsigned long long>((l.b >> 8) & 0xFF));
		break;
	case PmGateLogKind::Pm1:
		RCPU_PM_LOG("PM1 (read-only): PM1a status %{public}s0x%04llx (BM_STS %llu), PM1b status %{public}s0x%04llx, "
		            "PM1a control %{public}s0x%04llx (BM_RLD %llu)",
		            (l.a >> 16) != 0 ? "" : "not read ", static_cast<unsigned long long>(l.a & 0xFFFF),
		            static_cast<unsigned long long>((l.a >> 4) & 1), (l.b >> 16) != 0 ? "" : "not read ",
		            static_cast<unsigned long long>(l.b & 0xFFFF), (l.c >> 16) != 0 ? "" : "not read ",
		            static_cast<unsigned long long>(l.c & 0xFFFF), static_cast<unsigned long long>((l.c >> 1) & 1));
		break;
	case PmGateLogKind::Caps:
		RCPU_PM_LOG("CPUID: ARAT %llu, MONITOR %llu, EMX %llu, IBE %llu, leaf 5 EDX 0x%llx, monitor line %llu bytes",
		            static_cast<unsigned long long>(l.a & 1), static_cast<unsigned long long>((l.a >> 1) & 1),
		            static_cast<unsigned long long>((l.a >> 2) & 1), static_cast<unsigned long long>((l.a >> 3) & 1),
		            static_cast<unsigned long long>(l.b), static_cast<unsigned long long>(l.c));
		break;
	case PmGateLogKind::Tables:
		RCPU_PM_LOG("tables: %llu shared, %llu CPUs keep the kernel's hlt, %llu bytes of wired blocks",
		            static_cast<unsigned long long>(l.a), static_cast<unsigned long long>(l.b),
		            static_cast<unsigned long long>(l.c));
		break;
	case PmGateLogKind::Registered:
		RCPU_PM_LOG("registered MachineIdle: %llu shared tables, %llu CPUs with a state deeper than C1",
		            static_cast<unsigned long long>(l.a), static_cast<unsigned long long>(l.b));
		break;
	case PmGateLogKind::DryRun:
		RCPU_PM_LOG("dry run complete: every check through step 10 passed; nothing registered");
		break;
	case PmGateLogKind::KernelUuid:
		RCPU_PM_LOG("kern.uuid %{public}s the pinned %{public}s", l.a != 0 ? "equals" : "differs from", kPinnedKernelUuid);
		break;
	default:
		break;
	}
}

bool hookKernelUuid(void *ctx, const char **uuid, uint32_t *length) {
	PmAdapterState &st = *adapter(ctx).state;
	for (uint32_t i = 0; i < sizeof st.uuid; i++)
		st.uuid[i] = '\0';
	size_t len = sizeof st.uuid - 1;
	if (!readSysctl("kern.uuid", st.uuid, len))
		return false;
	uint32_t n = 0;
	while (n < sizeof st.uuid - 1 && st.uuid[n] != '\0')
		n++;
	*uuid = st.uuid;
	*length = n;
	return true;
}

// ---- The C0 dry-run switch: the only place RCPU_PM_DRYRUN is read (ADR-0002 §8 C0, §12 items 10 and 16) -----------
// A dry-run build (`make c0` defines RCPU_PM_DRYRUN=1) runs runPmGate<DryRun>, and the full pmKextRegister
// call below isn't compiled at all: the binary's only pmKextRegister call is hookRegisterCallbacksOnly's, whose table
// argument is a literal NULL.
#ifndef RCPU_PM_DRYRUN
#define RCPU_PM_DRYRUN 0
#endif
using RegisterDispatchHook = void (*)(void *, uint32_t, const PmDispatchTable *, PmCallbacks *);
#if RCPU_PM_DRYRUN
constexpr PmGateMode kPmGateMode = PmGateMode::DryRun;
constexpr RegisterDispatchHook kRegisterDispatch = nullptr;
#else
// §5.3 step 12. The gate published the blocks before (hookPublishBlocks): the setters are reachable as soon as
// pmKextRegister stores the table.
void hookRegisterDispatch(void *, uint32_t version, const PmDispatchTable *table, PmCallbacks *callbacks) {
	// The kernel only reads the table; pmKextRegister's prototype isn't const.
	(void)pmKextRegister(version, const_cast<PmDispatchTable *>(table), callbacks);
}
constexpr PmGateMode kPmGateMode = PmGateMode::Register;
constexpr RegisterDispatchHook kRegisterDispatch = hookRegisterDispatch;
#endif

// ---- The C7 fail-closed switch: the only place RCPU_PM_C7_PIN is read (ADR-0002 §8 C7, §12 item 29) ---------------
// A C7 test build (`make c7-<name>`) defines RCPU_PM_C7_PIN to 1 (pmKextRegister), 2 (pmCPUControl) or 3 (setPop):
// the gate then runs over a constant copy of the pins whose one expected digest is flipped, so that shape check fails
// on the real kernel. The real pins (KernelPins25G241.h, kPmGatePins25G241) are never changed. A C7 build registers
// in every other respect, so it can't be a dry run.
#ifndef RCPU_PM_C7_PIN
#define RCPU_PM_C7_PIN 0
#endif
static_assert(RCPU_PM_C7_PIN >= 0 && RCPU_PM_C7_PIN <= 3, "RCPU_PM_C7_PIN is 0, 1, 2 or 3");
static_assert(RCPU_PM_C7_PIN == 0 || !RCPU_PM_DRYRUN, "a C7 build is a registering build, not a dry run");
#if RCPU_PM_C7_PIN == 0
constexpr const PmGatePins &kGatePins = kPmGatePins25G241;
#else
constexpr ShapePin kC7PinPmKextRegister =
	RCPU_PM_C7_PIN == 1 ? pinWithFlippedDigest(kPinPmKextRegister) : kPinPmKextRegister;
constexpr ShapePin kC7PinPmCPUControl =
	RCPU_PM_C7_PIN == 2 ? pinWithFlippedDigest(kPinPmCPUControl) : kPinPmCPUControl;
constexpr ShapePin kC7PinSetPop = RCPU_PM_C7_PIN == 3 ? pinWithFlippedDigest(kPinSetPop) : kPinSetPop;
constexpr PmGatePins kGatePins = {
	&kC7PinPmKextRegister, &kC7PinPmCPUControl, &kC7PinSetPop, kPmGatePins25G241.getLcpu,
	kPmGatePins25G241.initComplete, kPmGatePins25G241.controlDispatchMask,
	kPmGatePins25G241.initCompleteDispatchMask, kPmGatePins25G241.initCompleteInitDoneMask,
};
#endif

void makePlatform(PmPlatform &p, PmAdapter *a) {
	p.ctx = a;
	p.startThread = hookStartThread;
	p.waitForPlatform = hookWaitForPlatform;
	p.waitQuietNubs = hookWaitQuietNubs;
	p.collectCpuNubs = hookCollectCpuNubs;
	p.collectAcpiDevices = hookCollectAcpiDevices;
	p.evaluateCst = hookEvaluateCst;
	p.readFadtTable = hookReadFadtTable;
	p.readPort16 = hookReadPort16;
	p.pmKextRegisterAddress = hookPmKextRegisterAddress;
	p.pmCPUControlAddress = hookPmCPUControlAddress;
	p.codeBytes = hookCodeBytes;
	p.commonSection = hookCommonSection;
	p.readKernelPointer = hookReadKernelPointer;
	p.xcpmMode = hookXcpmMode;
	p.realNcpus = hookRealNcpus;
	p.apicId = hookApicId;
	p.isInactive = hookIsInactive;
	p.registerCallbacksOnly = hookRegisterCallbacksOnly;
	p.publishBlocks = hookPublishBlocks;
	p.registerDispatch = kRegisterDispatch;
	p.getLcpu = hookGetLcpu;
	p.lcpuCpuNum = hookLcpuCpuNum;
	p.cpuid = hookCpuid;
	p.initComplete = hookInitComplete;
	p.publishPhase = hookPublishPhase;
	p.publishRegistered = hookPublishRegistered;
	p.publishRefusal = hookPublishRefusal;
	p.log = hookLog;
	p.kernelUuid = hookKernelUuid;
}

// ---- Properties ----------------------------------------------------------------------------------------------------

void putNumber(OSDictionary *d, const char *key, uint64_t v) {
	if (OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(v), 64)) {
		d->setObject(key, n);
		n->release();
	}
}

void putBool(OSDictionary *d, const char *key, bool v) { d->setObject(key, v ? kOSBooleanTrue : kOSBooleanFalse); }

void putString(OSDictionary *d, const char *key, const char *v) {
	if (OSString *s = OSString::withCString(v)) {
		d->setObject(key, s);
		s->release();
	}
}

void putChild(OSDictionary *d, const char *key, OSObject *child) {
	if (child != nullptr) {
		d->setObject(key, child);
		child->release();
	}
}

void appendNumber(OSArray *a, uint64_t v) {
	if (OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(v), 64)) {
		a->setObject(n);
		n->release();
	}
}

void appendChild(OSArray *a, OSObject *child) {
	if (child != nullptr) {
		a->setObject(child);
		child->release();
	}
}

OSArray *numberArray(const uint64_t *v, uint32_t count) {
	OSArray *a = OSArray::withCapacity(count);
	if (a != nullptr)
		for (uint32_t i = 0; i < count; i++)
			appendNumber(a, v[i]);
	return a;
}

// CStatesGate: the gate's report (C0 reads it from ioreg): every check, the counts, the CPU map, the FADT and PM1.
OSDictionary *copyGateReport(const PmAdapterState &st) {
	const PmGateWork &w = st.work;
	const PmGateReport &r = w.report;
	OSDictionary *d = OSDictionary::withCapacity(16);
	if (d == nullptr)
		return nullptr;
	putString(d, "Reason", pmGateReasonString(r.reason));
	// ns since boot (mach_absolute_time, nanoseconds on x86): when the worker started and when step 12 completed.
	putNumber(d, "WorkerStartNs", st.workerStartNs);
	if (r.registered && st.registeredAtNs != 0)
		putNumber(d, "RegisteredAtNs", st.registeredAtNs);
	if (OSDictionary *checks = OSDictionary::withCapacity(kPmGateCheckCount)) {
		for (uint32_t c = 0; c < kPmGateCheckCount; c++)
			putString(checks, pmGateCheckString(static_cast<PmGateCheck>(c)), pmCheckResultString(r.checks[c]));
		putChild(d, "Checks", checks);
	}
	putNumber(d, "CPUs", r.cpus);
	putNumber(d, "CPUNubs", r.nubs);
	putNumber(d, "ACPI0007Devices", r.devices);
	putNumber(d, "CPUsWithDeepState", r.cpusWithDeepState);
	putNumber(d, "UniqueTables", r.uniqueTables);
	putNumber(d, "CPUsWithoutTable", r.cpusWithoutTable);
	putNumber(d, "MonitorLineBytes", r.lineBytes);
	if (OSDictionary *caps = OSDictionary::withCapacity(5)) {
		putBool(caps, "ARAT", r.caps.arat);
		putBool(caps, "MONITOR", r.caps.monitor);
		putBool(caps, "EMX", r.caps.mwaitEmx);
		putBool(caps, "IBE", r.caps.mwaitIbe);
		putNumber(caps, "Leaf5EDX", r.caps.leaf5Edx);
		putChild(d, "CPUID", caps);
	}
	if (r.checks[static_cast<uint32_t>(PmGateCheck::Platform)] == PmCheckResult::Passed) {
		// The FADT and PM1 only once step 5 ran (zero CPU nubs stops before it).
		const bool fadtRead = r.checks[static_cast<uint32_t>(PmGateCheck::Fadt)] != PmCheckResult::NotRun;
		if (OSDictionary *f = fadtRead ? OSDictionary::withCapacity(8) : nullptr) {
			putNumber(f, "Revision", w.fadt.revision);
			putNumber(f, "CST_CNT", w.fadt.cstCnt);
			putNumber(f, "PM1aStatusPort", w.fadt.pm1aStatusPort);
			putNumber(f, "PM1bStatusPort", w.fadt.pm1bStatusPort);
			putNumber(f, "PM1aControlPort", w.fadt.pm1aControlPort);
			putBool(f, "Type3Allowed", w.fadt.type3Allowed);
			putNumber(f, "Type3Drop", static_cast<uint64_t>(w.fadt.type3Drop));
			putChild(d, "FADT", f);
		}
		if (OSDictionary *pm1 = fadtRead ? OSDictionary::withCapacity(4) : nullptr) {
			if (r.pm1.statusARead)
				putNumber(pm1, "PM1aStatus", r.pm1.statusA);
			if (r.pm1.statusBRead)
				putNumber(pm1, "PM1bStatus", r.pm1.statusB);
			if (r.pm1.controlRead) {
				putNumber(pm1, "PM1aControl", r.pm1.control);
				putBool(pm1, "BM_RLD", (r.pm1.control & kPm1ControlBmRld) != 0);
			}
			putChild(d, "PM1", pm1);
		}
		const uint32_t nubs = w.nubCount < kMaxCpus ? w.nubCount : kMaxCpus;
		if (OSArray *map = OSArray::withCapacity(nubs)) {
			for (uint32_t i = 0; i < nubs; i++) {
				OSDictionary *e = OSDictionary::withCapacity(6);
				if (e == nullptr)
					continue;
				putBool(e, "PropertiesRead", w.nubs[i].propsOk);
				putNumber(e, "processor-number", w.nubs[i].number);
				putNumber(e, "processor-id", w.nubs[i].processorId);
				putNumber(e, "processor-lapic", w.nubs[i].lapic);
				putString(e, "CstSource", cstSourceString(static_cast<uint64_t>(w.choices[i].source)));
				if (w.choices[i].device != kNoIndex)
					putNumber(e, "CstDevice", w.choices[i].device);
				putNumber(e, "ParsedStates", w.tables[i].count);
				appendChild(map, e);
			}
			putChild(d, "CPUMap", map);
		}
	}
	return d;
}

OSDictionary *copyStateDictionary(const CState &s, const IdleState &idle) {
	OSDictionary *d = OSDictionary::withCapacity(6);
	if (d == nullptr)
		return nullptr;
	putNumber(d, "Type", s.acpiType);
	putString(d, "Method", methodString(s.method));
	putNumber(d, "Address", s.address);
	putNumber(d, "LatencyUs", s.latencyUs);
	putNumber(d, "PowerMw", s.powerMw);
	putNumber(d, "ResidencyNs", idle.residencyNs);
	return d;
}

uint32_t stateCountOf(const PmIdleTable *t) {
	if (t == nullptr)
		return 1;   // the kernel's hlt, counted as state 0
	return t->count < kMaxCStates ? t->count : kMaxCStates;
}

} // namespace

// ---- The entry points ----------------------------------------------------------------------------------------------

bool startPm(IOService *service, thread_continue_t worker) {
	PmAdapter a = {service, nullptr, worker};
	PmPlatform p;
	makePlatform(p, &a);
	service->setProperty("CStatesRegistered", false);
	return startPmGate(p, gClaim) != PmStart::Declined;
}

void runPmWorker(IOService *service) {
	const uint64_t workerStart = mach_absolute_time();
	PmAdapter a = {service, nullptr, nullptr};
	PmPlatform p;
	makePlatform(p, &a);
	PmAdapterState *st = static_cast<PmAdapterState *>(IOMallocZero(sizeof(PmAdapterState)));
	if (st == nullptr) {
		const PmGateLogLine fault = {PmGateLogKind::Fault, PmGateReason::WorkerMemory, kPmNoCheck, 0, 0, 0};
		p.log(p.ctx, &fault);
		p.publishPhase(p.ctx, PmGatePhase::Refused);
		p.publishRefusal(p.ctx, PmGateReason::WorkerMemory);
		return;
	}
	a.state = st;
	st->workerStartNs = workerStart;
	(void)runPmGate<kPmGateMode>(p, kGatePins, pmDispatchTable(), st->work, st->arena);

	if (st->work.report.registered) {
		__atomic_store_n(&gRegistered, true, __ATOMIC_RELEASE);
		registerPmSysctls();
	}
	// Built blocks were published by the gate (hookPublishBlocks) and stay for ever (registered: the kernel calls into
	// them; otherwise ioreg's CStates shows the tables, as C0 wants). An arena without blocks was never published or
	// reachable and is freed.
	if (st->arena.blocks.firstBlock == nullptr && st->arena.bytes != nullptr)
		IOFreeAligned(st->arena.bytes, static_cast<vm_size_t>(st->arena.size));
	OSDictionary *report = copyGateReport(*st);
	if (report != nullptr) {
		service->setProperty("CStatesGate", report);
		report->release();
	}
	releaseHeld(*st);
	IOFree(st, sizeof(PmAdapterState));
}

OSDictionary *copyCStatesDictionary() {
	if (!pmBlocksPublished())
		return nullptr;
	const PmBlocks &b = gPmBlocks;
	OSDictionary *d = OSDictionary::withCapacity(6);
	if (d == nullptr)
		return nullptr;
	putBool(d, "Registered", __atomic_load_n(&gRegistered, __ATOMIC_ACQUIRE));
	uint32_t maxStates = 1;
	if (OSArray *tables = OSArray::withCapacity(b.tableCount)) {
		for (uint32_t k = 0; k < b.tableCount; k++) {
			const PmIdleTable &t = b.tables[k];
			const uint32_t n = stateCountOf(&t);
			maxStates = n > maxStates ? n : maxStates;
			OSArray *states = OSArray::withCapacity(n);
			if (states == nullptr)
				continue;
			for (uint32_t s = 0; s < n; s++)
				appendChild(states, copyStateDictionary(t.states[s], t.idle[s]));
			appendChild(tables, states);
		}
		putChild(d, "Tables", tables);
	}
	uint64_t sumUsage[kMaxCStates] = {}, sumTime[kMaxCStates] = {};
	PmCpuSnapshot c;
	if (OSArray *cpus = OSArray::withCapacity(b.cpuCount)) {
		for (uint32_t cpu = 0; cpu < b.cpuCount; cpu++) {
			readCpuCounters(cpu, c);
			const PmIdleTable *t = pmCpuHeader(b, cpu)->table;
			const uint32_t n = stateCountOf(t);
			for (uint32_t s = 0; s < n; s++) {
				sumUsage[s] += c.usage[s];
				sumTime[s] += c.timeNs[s];
			}
			OSDictionary *e = OSDictionary::withCapacity(8);
			if (e == nullptr)
				continue;
			putNumber(e, "CPU", cpu);
			if (t != nullptr)
				putNumber(e, "Table", static_cast<uint64_t>(t - b.tables));
			putChild(e, "Usage", numberArray(c.usage, n));
			putChild(e, "TimeNs", numberArray(c.timeNs, n));
			// §5.7: why entries went shallower than the deepest state (step 4 caps, step 5, step 6).
			putNumber(e, "BudgetCapped", c.budgetCapped);
			putNumber(e, "LimitCapped", c.limitCapped);
			putChild(e, "PredictorStepDowns", numberArray(c.stepDowns, n));
			putNumber(e, "BMDemotions", c.bmDemotions);
			appendChild(cpus, e);
		}
		putChild(d, "CPUs", cpus);
	}
	// Summed over CPUs by state index (each CPU's own table; on the bench all CPUs share one).
	putChild(d, "Usage", numberArray(sumUsage, maxStates));
	putChild(d, "TimeNs", numberArray(sumTime, maxStates));
	return d;
}

// ---- machdep.ryzentosh.cpu.cstate (§5.7) ----------------------------------------------------------------------------

namespace {

constexpr size_t kSysctlText = 512;

void formatTablesText(char *buf, size_t size) {
	size_t used = 0;
	buf[0] = '\0';
	const PmBlocks &b = gPmBlocks;
	for (uint32_t k = 0; k < b.tableCount && used + 3 < size; k++) {
		if (k != 0) {
			buf[used++] = ';';
			buf[used++] = ' ';
		}
		formatStates(b.tables[k].states, stateCountOf(&b.tables[k]), buf + used, size - used);
		used += strnlen(buf + used, size - used);
	}
}

// Usage (which = 0) or time in ns (which = 1), summed over CPUs by state index.
void formatSumsText(char *buf, size_t size, int which) {
	uint64_t sum[kMaxCStates] = {};
	PmCpuSnapshot c;
	uint32_t maxStates = 1;
	const PmBlocks &b = gPmBlocks;
	for (uint32_t cpu = 0; cpu < b.cpuCount; cpu++) {
		readCpuCounters(cpu, c);
		const uint32_t n = stateCountOf(pmCpuHeader(b, cpu)->table);
		maxStates = n > maxStates ? n : maxStates;
		for (uint32_t s = 0; s < n; s++)
			sum[s] += which == 0 ? c.usage[s] : c.timeNs[s];
	}
	size_t used = 0;
	buf[0] = '\0';
	for (uint32_t s = 0; s < maxStates && used < size; s++) {
		const int n = snprintf(buf + used, size - used, "%s%llu", s == 0 ? "" : " ",
		                       static_cast<unsigned long long>(sum[s]));
		if (n < 0 || static_cast<size_t>(n) >= size - used)
			break;
		used += static_cast<size_t>(n);
	}
}

int sysctlStates(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req) {
	char buf[kSysctlText];
	formatTablesText(buf, sizeof buf);
	return sysctl_handle_string(oidp, buf, 0, req);
}

int sysctlUsage(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req) {
	char buf[kSysctlText];
	formatSumsText(buf, sizeof buf, 0);
	return sysctl_handle_string(oidp, buf, 0, req);
}

int sysctlTime(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req) {
	char buf[kSysctlText];
	formatSumsText(buf, sizeof buf, 1);
	return sysctl_handle_string(oidp, buf, 0, req);
}

} // namespace

} // namespace RcpuPm

// The node and leaves. Read-only; the handlers read only the published blocks, never the service (§7 Lifecycle).
// The parents machdep.ryzentosh and .cpu belong to the main kext (review N1; ../kext/SysctlParents.h). The cstate
// node's oid_parent starts at this placeholder, which is never registered or read, and is set to the main kext's
// .cpu children list just before the node is registered. The node and leaves are otherwise B1's, unchanged.
static struct sysctl_oid_list sysctl__machdep_ryzentosh_cpu_children;
SYSCTL_NODE(_machdep_ryzentosh_cpu, OID_AUTO, cstate, CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, "Idle states (B1)");
SYSCTL_PROC(_machdep_ryzentosh_cpu_cstate, OID_AUTO, states, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0,
            RcpuPm::sysctlStates, "A", "Idle-state tables: type, method, address, exit latency");
SYSCTL_PROC(_machdep_ryzentosh_cpu_cstate, OID_AUTO, usage, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0,
            RcpuPm::sysctlUsage, "A", "Entries per state, summed over CPUs");
SYSCTL_PROC(_machdep_ryzentosh_cpu_cstate, OID_AUTO, time_ns, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0,
            RcpuPm::sysctlTime, "A", "Time per state in ns, summed over CPUs");

namespace RcpuPm {

namespace {

// 0: not registered; 1: registered (for ever). The first caller that gets the parent registers; any later one
// (a second publish notification) does nothing, so nothing is registered twice.
volatile UInt32 gSysctlsRegistered = 0;
// The publish notifier, kept (never removed) for the life of the system; see registerPmSysctls.
IONotifier *gSysctlNotifier = nullptr;

// The first-publish handler for the main kext's RyzentoshCPUSysctl service: runs at once if it is already published,
// otherwise when it is. Asks it for the .cpu list, then registers the cstate node and its leaves, once.
bool sysctlParentPublished(void *, void *, IOService *service, IONotifier *) {
	if (service == nullptr || __atomic_load_n(&gSysctlsRegistered, __ATOMIC_ACQUIRE) != 0)
		return false;
	struct sysctl_oid_list *cpu = nullptr;
	const IOReturn ret = service->callPlatformFunction(kRcpuSysctlCpuListFunction, false, &cpu, nullptr, nullptr,
	                                                   nullptr);
	if (ret != kIOReturnSuccess || cpu == nullptr) {
		RCPU_PM_LOG("machdep.ryzentosh.cpu unavailable (0x%x); the cstate sysctls are not registered", ret);
		return false;
	}
	if (!OSCompareAndSwap(0, 1, &gSysctlsRegistered))
		return false;
	sysctl__machdep_ryzentosh_cpu_cstate.oid_parent = cpu;
	sysctl_register_oid(&sysctl__machdep_ryzentosh_cpu_cstate);
	sysctl_register_oid(&sysctl__machdep_ryzentosh_cpu_cstate_states);
	sysctl_register_oid(&sysctl__machdep_ryzentosh_cpu_cstate_usage);
	sysctl_register_oid(&sysctl__machdep_ryzentosh_cpu_cstate_time_ns);
	return true;
}

} // namespace

} // namespace RcpuPm

void RcpuPm::registerPmSysctls() {
	// Load order between the main kext and this PlugIn isn't fixed, so wait for the parent by notification (handled
	// whenever it is published, never blocking the worker). The notifier is kept for the life of the system: this
	// PlugIn never unloads, and the handler is a no-op after the first registration. If the main kext never loads
	// (or its parents failed), the cstate sysctls never appear: fail closed, logged once here.
	OSDictionary *matching = IOService::serviceMatching(kRcpuSysctlServiceClass);
	if (matching == nullptr) {
		RCPU_PM_LOG("no memory to wait for machdep.ryzentosh.cpu; the cstate sysctls are not registered");
		return;
	}
	gSysctlNotifier = IOService::addMatchingNotification(gIOFirstPublishNotification, matching, sysctlParentPublished,
	                                                     nullptr, nullptr, 0);
	matching->release();
	if (gSysctlNotifier == nullptr) {
		RCPU_PM_LOG("couldn't wait for machdep.ryzentosh.cpu; the cstate sysctls are not registered");
		return;
	}
	if (__atomic_load_n(&gSysctlsRegistered, __ATOMIC_ACQUIRE) == 0)
		RCPU_PM_LOG("machdep.ryzentosh.cpu not present yet (RyzentoshCPU.kext); the cstate sysctls wait for it");
}
