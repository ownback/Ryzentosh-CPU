// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUPM: B1's idle states (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md). A PlugIn of its own
// (RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext, bundle com.ryzentosh.cpu.pm, §5.1) that matches
// IOResources early, claims the single instance, and does everything else on one kernel thread (§5.2): wait for the
// platform and the CPU nubs, collect, check (§5.3), and register MachineIdle with pmKextRegister, or refuse with one
// stated reason and leave the kernel's hlt idle.
//
// Kernel KPIs only, no Lilu or VirtualSMC. The kmod refuses to unload (§7 Lifecycle): a registered table can't be
// withdrawn, and before the decision the worker may still be running in this kext's code.
//
// Properties (§5.7): CStatesPhase, CStatesRegistered, CStatesReason (on refusal), CStatesGate (the gate's report:
// every check's result, the CPU map, the FADT ports and PM1 registers; what C0 reads), and CStates, which is computed
// only when the properties are serialized (ioreg): no timer, no polling.

#pragma once

#include <IOKit/IOService.h>

class RyzentoshCPUPM : public IOService {
	OSDeclareDefaultStructors(RyzentoshCPUPM)

public:
	bool start(IOService *provider) override;
	void stop(IOService *provider) override;
	bool serializeProperties(OSSerialize *s) const override;

	// The worker thread's entry (kernel_thread_start); param is the retained service.
	static void workerMain(void *param, wait_result_t result);
};
