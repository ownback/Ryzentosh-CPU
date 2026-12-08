// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The PM interface as B1 sees it (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §3.1, §3.2, §5.4; H3): the
// dispatch table B1 registers, the callbacks the kernel fills, and the two x86_lcpu fields MachineIdle and the gate
// read. Our own declarations: every size and offset is checked below against the numbers tools/kshape/gen_pins.py
// read from the 25G241 DWARF and the pinned instructions (KernelPins25G241.h).
//
// Facts (25G241 kernel DWARF and code; public xnu osfmk/i386/pmCPU.h, cpu_topology.h, studied only):
//  - pmKextRegister(version, table, callbacks) accepts only PM_DISPATCH_VERSION 102.
//  - pmDispatch_t is 29 pointers; B1 sets MachineIdle (+0x10), setMaxBusDelay (+0x58), getMaxBusDelay (+0x60),
//    setMaxIntDelay (+0x68), getMaxIntDelay (+0x70) and leaves every other field NULL (§3.3, §5.4).
//  - pmCallBacks_t is 27 pointers; B1 uses setRTCPop (+0x00), initComplete (+0x10), GetLCPU (+0x18), GetMyLCPU
//    (+0x38).
//  - x86_lcpu is 0x98 bytes: cpu_num (uint32_t) +0x44, rtcPop (uint64_t, 0 = no timer armed) +0x60, rtcDeadline
//    +0x68. It sits at +0x1590 in the per-CPU data (cpu_data_t.lcpu); setPop writes rtcPop at +0x15f0 and rtcDeadline
//    at +0x15f8 of the per-CPU data, and pmGetLogicalCPU returns per-CPU data + 0x1590.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "HotPath.h"
#include "KernelPins25G241.h"

namespace RyzentoshCPUModel {

constexpr uint32_t kPmDispatchVersion = 102;

using PmMachineIdleFn = uint64_t (*)(uint64_t maxDurationNs);
using PmSetDelayFn = void (*)(uint64_t ns);
using PmGetDelayFn = uint64_t (*)();

// pmDispatch_t. Opaque fields are kernel hooks B1 never sets.
struct PmDispatchTable {
	const void *cpuStateInit;          // 0x00
	const void *cstateInit;            // 0x08
	PmMachineIdleFn machineIdle;       // 0x10
	const void *getDeadline;           // 0x18
	const void *setDeadline;           // 0x20
	const void *deadline;              // 0x28
	const void *exitIdle;              // 0x30
	const void *markCpuRunning;        // 0x38
	const void *cpuControl;            // 0x40
	const void *cpuHalt;               // 0x48
	const void *getMaxSnoop;           // 0x50
	PmSetDelayFn setMaxBusDelay;       // 0x58
	PmGetDelayFn getMaxBusDelay;       // 0x60
	PmSetDelayFn setMaxIntDelay;       // 0x68
	PmGetDelayFn getMaxIntDelay;       // 0x70
	const void *cpuSafeMode;           // 0x78
	const void *timerStateSave;        // 0x80
	const void *timerStateRestore;     // 0x88
	const void *exitHalt;              // 0x90
	const void *exitHaltToOff;         // 0x98
	const void *markAllCpusOff;        // 0xa0
	const void *setRunCount;           // 0xa8
	const void *isCpuUnavailable;      // 0xb0
	const void *chooseCpu;             // 0xb8
	const void *ipiHandler;            // 0xc0
	const void *threadTellUrgency;     // 0xc8
	const void *activeRtThreads;       // 0xd0
	const void *interruptPrewake;      // 0xd8
	const void *threadGoingOffCore;    // 0xe0
};

// pmCallBacks_t, filled by pmKextRegister. Opaque fields are kernel services B1 doesn't call.
struct PmCallbacks {
	uint64_t (*setRtcPop)(uint64_t deadline);   // 0x00, the kernel's setPop
	const void *resyncDeadlines;                // 0x08
	void (*initComplete)();                     // 0x10, sets pmInitDone
	void *(*getLcpu)(int cpu);                  // 0x18, x86_lcpu of CPU cpu, or NULL
	const void *getCore;                        // 0x20
	const void *getDie;                         // 0x28
	const void *getPackage;                     // 0x30
	void *(*getMyLcpu)();                       // 0x38, x86_lcpu of the current CPU
	const void *getMyCore;                      // 0x40
	const void *getMyDie;                       // 0x48
	const void *getMyPackage;                   // 0x50
	const void *getPkgRoot;                     // 0x58
	const void *lockCpuTopology;                // 0x60
	const void *getHibernate;                   // 0x68
	const void *lcpuToProcessor;                // 0x70
	const void *threadBind;                     // 0x78
	const void *getSavedRunCount;               // 0x80
	const void *sendIpi;                        // 0x88
	const void *getNanotimeInfo;                // 0x90
	const void *threadGetUrgency;               // 0x98
	const void *timerQueueMigrate;              // 0xa0
	const void *rtcClockAdjust;                 // 0xa8
	const void *topologyParameters;             // 0xb0
	const void *interruptPending;               // 0xb8
	const void *isInterrupting;                 // 0xc0
	const void *interruptStats;                 // 0xc8
	const void *disableApicTimer;               // 0xd0
};

static_assert(kPmDispatchVersion == kPinnedPmDispatchVersion, "pmKextRegister compares with 102");

static_assert(sizeof(PmDispatchTable) == kDispatchSize, "pmDispatch_t size");
static_assert(sizeof(PmDispatchTable) == kDispatchFieldCount * sizeof(void *), "pmDispatch_t is all pointers");
static_assert(offsetof(PmDispatchTable, cpuStateInit) == kDispatchPmCPUStateInit, "pmCPUStateInit");
static_assert(offsetof(PmDispatchTable, cstateInit) == kDispatchCstateInit, "cstateInit");
static_assert(offsetof(PmDispatchTable, machineIdle) == kDispatchMachineIdle, "MachineIdle");
static_assert(offsetof(PmDispatchTable, getDeadline) == kDispatchGetDeadline, "GetDeadline");
static_assert(offsetof(PmDispatchTable, setDeadline) == kDispatchSetDeadline, "SetDeadline");
static_assert(offsetof(PmDispatchTable, deadline) == kDispatchDeadline, "Deadline");
static_assert(offsetof(PmDispatchTable, exitIdle) == kDispatchExitIdle, "exitIdle");
static_assert(offsetof(PmDispatchTable, markCpuRunning) == kDispatchMarkCPURunning, "markCPURunning");
static_assert(offsetof(PmDispatchTable, cpuControl) == kDispatchPmCPUControl, "pmCPUControl");
static_assert(offsetof(PmDispatchTable, cpuHalt) == kDispatchPmCPUHalt, "pmCPUHalt");
static_assert(offsetof(PmDispatchTable, getMaxSnoop) == kDispatchGetMaxSnoop, "getMaxSnoop");
static_assert(offsetof(PmDispatchTable, setMaxBusDelay) == kDispatchSetMaxBusDelay, "setMaxBusDelay");
static_assert(offsetof(PmDispatchTable, getMaxBusDelay) == kDispatchGetMaxBusDelay, "getMaxBusDelay");
static_assert(offsetof(PmDispatchTable, setMaxIntDelay) == kDispatchSetMaxIntDelay, "setMaxIntDelay");
static_assert(offsetof(PmDispatchTable, getMaxIntDelay) == kDispatchGetMaxIntDelay, "getMaxIntDelay");
static_assert(offsetof(PmDispatchTable, cpuSafeMode) == kDispatchPmCPUSafeMode, "pmCPUSafeMode");
static_assert(offsetof(PmDispatchTable, timerStateSave) == kDispatchPmTimerStateSave, "pmTimerStateSave");
static_assert(offsetof(PmDispatchTable, timerStateRestore) == kDispatchPmTimerStateRestore, "pmTimerStateRestore");
static_assert(offsetof(PmDispatchTable, exitHalt) == kDispatchExitHalt, "exitHalt");
static_assert(offsetof(PmDispatchTable, exitHaltToOff) == kDispatchExitHaltToOff, "exitHaltToOff");
static_assert(offsetof(PmDispatchTable, markAllCpusOff) == kDispatchMarkAllCPUsOff, "markAllCPUsOff");
static_assert(offsetof(PmDispatchTable, setRunCount) == kDispatchPmSetRunCount, "pmSetRunCount");
static_assert(offsetof(PmDispatchTable, isCpuUnavailable) == kDispatchPmIsCPUUnAvailable, "pmIsCPUUnAvailable");
static_assert(offsetof(PmDispatchTable, chooseCpu) == kDispatchPmChooseCPU, "pmChooseCPU");
static_assert(offsetof(PmDispatchTable, ipiHandler) == kDispatchPmIPIHandler, "pmIPIHandler");
static_assert(offsetof(PmDispatchTable, threadTellUrgency) == kDispatchPmThreadTellUrgency, "pmThreadTellUrgency");
static_assert(offsetof(PmDispatchTable, activeRtThreads) == kDispatchPmActiveRTThreads, "pmActiveRTThreads");
static_assert(offsetof(PmDispatchTable, interruptPrewake) == kDispatchPmInterruptPrewakeApplicable,
              "pmInterruptPrewakeApplicable");
static_assert(offsetof(PmDispatchTable, threadGoingOffCore) == kDispatchPmThreadGoingOffCore, "pmThreadGoingOffCore");

static_assert(sizeof(PmCallbacks) == kCallbacksSize, "pmCallBacks_t size");
static_assert(sizeof(PmCallbacks) == kCallbacksFieldCount * sizeof(void *), "pmCallBacks_t is all pointers");
static_assert(offsetof(PmCallbacks, setRtcPop) == kCallbacksSetRTCPop, "setRTCPop");
static_assert(offsetof(PmCallbacks, resyncDeadlines) == kCallbacksResyncDeadlines, "resyncDeadlines");
static_assert(offsetof(PmCallbacks, initComplete) == kCallbacksInitComplete, "initComplete");
static_assert(offsetof(PmCallbacks, getLcpu) == kCallbacksGetLCPU, "GetLCPU");
static_assert(offsetof(PmCallbacks, getCore) == kCallbacksGetCore, "GetCore");
static_assert(offsetof(PmCallbacks, getDie) == kCallbacksGetDie, "GetDie");
static_assert(offsetof(PmCallbacks, getPackage) == kCallbacksGetPackage, "GetPackage");
static_assert(offsetof(PmCallbacks, getMyLcpu) == kCallbacksGetMyLCPU, "GetMyLCPU");
static_assert(offsetof(PmCallbacks, getMyCore) == kCallbacksGetMyCore, "GetMyCore");
static_assert(offsetof(PmCallbacks, getMyDie) == kCallbacksGetMyDie, "GetMyDie");
static_assert(offsetof(PmCallbacks, getMyPackage) == kCallbacksGetMyPackage, "GetMyPackage");
static_assert(offsetof(PmCallbacks, getPkgRoot) == kCallbacksGetPkgRoot, "GetPkgRoot");
static_assert(offsetof(PmCallbacks, lockCpuTopology) == kCallbacksLockCPUTopology, "LockCPUTopology");
static_assert(offsetof(PmCallbacks, getHibernate) == kCallbacksGetHibernate, "GetHibernate");
static_assert(offsetof(PmCallbacks, lcpuToProcessor) == kCallbacksLCPUtoProcessor, "LCPUtoProcessor");
static_assert(offsetof(PmCallbacks, threadBind) == kCallbacksThreadBind, "ThreadBind");
static_assert(offsetof(PmCallbacks, getSavedRunCount) == kCallbacksGetSavedRunCount, "GetSavedRunCount");
static_assert(offsetof(PmCallbacks, sendIpi) == kCallbacksPmSendIPI, "pmSendIPI");
static_assert(offsetof(PmCallbacks, getNanotimeInfo) == kCallbacksGetNanotimeInfo, "GetNanotimeInfo");
static_assert(offsetof(PmCallbacks, threadGetUrgency) == kCallbacksThreadGetUrgency, "ThreadGetUrgency");
static_assert(offsetof(PmCallbacks, timerQueueMigrate) == kCallbacksTimerQueueMigrate, "timerQueueMigrate");
static_assert(offsetof(PmCallbacks, rtcClockAdjust) == kCallbacksRTCClockAdjust, "RTCClockAdjust");
static_assert(offsetof(PmCallbacks, topologyParameters) == kCallbacksTopoParms, "topoParms");
static_assert(offsetof(PmCallbacks, interruptPending) == kCallbacksInterruptPending, "InterruptPending");
static_assert(offsetof(PmCallbacks, isInterrupting) == kCallbacksIsInterrupting, "IsInterrupting");
static_assert(offsetof(PmCallbacks, interruptStats) == kCallbacksInterruptStats, "InterruptStats");
static_assert(offsetof(PmCallbacks, disableApicTimer) == kCallbacksDisableApicTimer, "DisableApicTimer");

// §5.3 step 5: the rtcPop MachineIdle reads through GetLCPU(n) is the field setPop writes.
static_assert(kCpuDataLcpu + kLcpuRtcPop == kSetPopRtcPopDisp, "lcpu + rtcPop = setPop's rtcPop store");
static_assert(kCpuDataLcpu + kLcpuRtcDeadline == kSetPopRtcDeadlineDisp, "lcpu + rtcDeadline = setPop's store");
static_assert(kGetLcpuDisp == kCpuDataLcpu, "GetLCPU returns the per-CPU data's lcpu");
static_assert(kLcpuCpuNum + sizeof(uint32_t) <= kLcpuSize && kLcpuRtcPop + sizeof(uint64_t) <= kLcpuSize,
              "the fields lie inside x86_lcpu");
static_assert(kLcpuRtcPop % sizeof(uint64_t) == 0 && kCpuDataLcpu % sizeof(uint64_t) == 0,
              "rtcPop is naturally aligned, so a relaxed 64-bit load is a single access");

// The table B1 registers (§5.4): the five fields set, every other one NULL.
constexpr PmDispatchTable makeDispatchTable(PmMachineIdleFn machineIdle, PmSetDelayFn setBus, PmGetDelayFn getBus,
                                            PmSetDelayFn setInt, PmGetDelayFn getInt) {
	return PmDispatchTable {
		nullptr, nullptr, machineIdle, nullptr, nullptr, nullptr, nullptr, nullptr,       // 0x00-0x38
		nullptr, nullptr, nullptr, setBus, getBus, setInt, getInt,                         // 0x40-0x70
		nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,            // 0x78-0xb0
		nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,                              // 0xb8-0xe0
	};
}

// Readers on an x86_lcpu address (from GetLCPU). Hot-path safe: always inlined, no calls.
RCPU_HOT_INLINE uint32_t lcpuCpuNum(uintptr_t lcpu) {
	return *reinterpret_cast<const uint32_t *>(lcpu + kLcpuCpuNum);
}

// Written only by its own CPU (setPop); a relaxed single 64-bit load.
RCPU_HOT_INLINE uint64_t lcpuRtcPop(uintptr_t lcpu) {
	return __atomic_load_n(reinterpret_cast<const uint64_t *>(lcpu + kLcpuRtcPop), __ATOMIC_RELAXED);
}

} // namespace RyzentoshCPUModel
