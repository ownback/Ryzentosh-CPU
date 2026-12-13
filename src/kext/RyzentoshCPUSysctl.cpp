// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// sysctl_register_oid and sysctl__machdep_children come from com.apple.kpi.bsd (KDK symbol set; the PM PlugIn has
// linked both since B1).

#include "RyzentoshCPUSysctl.h"
#include "SysctlParents.h"
#include "Platform.h"

#include <libkern/OSAtomic.h>
#include <sys/sysctl.h>

OSDefineMetaClassAndStructors(RyzentoshCPUSysctl, IOService)

// The parents, read-only nodes without a handler. Names, flags and descriptions are B1's (ADR-0002 §12 item 23).
SYSCTL_DECL(_machdep);
SYSCTL_NODE(_machdep, OID_AUTO, ryzentosh, CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, "Ryzentosh");
SYSCTL_NODE(_machdep_ryzentosh, OID_AUTO, cpu, CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, "RyzentoshCPU");

namespace {
// 0: not registered; 1: being registered; 2: registered (for ever). IOResources has one nub, so one instance starts;
// the claim only makes a second start (or a restart after a stop) a no-op instead of a second registration.
constexpr UInt32 kParentsNone = 0, kParentsRegistering = 1, kParentsRegistered = 2;
volatile UInt32 gParents = kParentsNone;
} // namespace

bool RyzentoshCPUSysctl::start(IOService *provider) {
	if (!IOService::start(provider))
		return false;
	if (OSCompareAndSwap(kParentsNone, kParentsRegistering, &gParents)) {
		sysctl_register_oid(&sysctl__machdep_ryzentosh);
		sysctl_register_oid(&sysctl__machdep_ryzentosh_cpu);
		__atomic_store_n(&gParents, kParentsRegistered, __ATOMIC_RELEASE);
	}
	if (__atomic_load_n(&gParents, __ATOMIC_ACQUIRE) != kParentsRegistered) {
		RCPU_LOG("sysctl: the machdep.ryzentosh parents are being registered by another instance");
		IOService::stop(provider);
		return false;
	}
	registerService();
	return true;
}

// No stop() or free() override: the parents stay registered (a PlugIn's child may hang under them).

IOReturn RyzentoshCPUSysctl::callPlatformFunction(const OSSymbol *functionName, bool waitForFunction, void *param1,
                                                  void *param2, void *param3, void *param4) {
	if (functionName != nullptr && functionName->isEqualTo(kRcpuSysctlCpuListFunction)) {
		if (param1 == nullptr || __atomic_load_n(&gParents, __ATOMIC_ACQUIRE) != kParentsRegistered)
			return kIOReturnBadArgument;
		*static_cast<struct sysctl_oid_list **>(param1) = &sysctl__machdep_ryzentosh_cpu_children;
		return kIOReturnSuccess;
	}
	return IOService::callPlatformFunction(functionName, waitForFunction, param1, param2, param3, param4);
}
