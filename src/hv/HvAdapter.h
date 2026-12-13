// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The kernel side of RyzentoshCPUHV's probe and start (ADR-0004 §4.2): the HvCpuInfo reader, the HvStartPlatform and
// HvPublishPlatform hooks, the stub trap tables, the callbacks, the clock commpage, kern.hv.*, the deferred publish
// and the unload gate. The service class (RyzentoshCPUHV.cpp) only calls these.

#pragma once

#include <IOKit/IOService.h>

#include "../model/HvProbe.h"

namespace RcpuHv {

// CPUID and VM_CR on the current CPU (§4.2; VM_CR is read only when CPUID reports SVM).
RyzentoshCPUModel::HvCpuInfo readCpuInfo();

// probe(): false once start() ran this boot (reviewer F7): probe() then declines without a log line.
bool probeAllowed();

// probe(): the gates; returns the reason. The first call per boot logs one line (a fault on a no-go), later ones none.
RyzentoshCPUModel::HvProbeReason probeHv();

// start(): hvStartOnce over the kernel. True when start() must return true; false, with nothing run, after an earlier
// start() this boot.
bool startHv(IOService *service);

// The task table was (or is being) registered: terminate, requestTerminate and the kmod stop must refuse
// (hvUnloadAllowed over the HvTrapsGate).
bool trapsRegistered();

} // namespace RcpuHv

// The kmod stop routine's question (src/kext/kmod_info.c, RCPU_UNLOAD_GATE): 1 while no trap table was registered.
extern "C" int rcpu_hv_unload_allowed(void);
