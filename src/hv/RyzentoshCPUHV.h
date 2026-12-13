// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV: A1, the AMD-V backend for Hypervisor.framework (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md).
// A PlugIn of its own (RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUHV.kext, bundle com.ryzentosh.cpu.hv, §4.1)
// whose personality takes IOMatchCategory "AppleHV" on IOResources from AppleHV, which has no IOProbeScore (§3.1).
//
// probe() runs the §4.2 gates on the CPU it runs on and returns NULL on a no-go, so AppleHV attaches as today (T13).
// start() runs §4.2's order through hvStart (src/model/HvStart.h). M1 (PR CPU#14): the trap tables are stubs and VM
// creation answers HV_ERROR; only the publish-test and T16 builds publish kern.hv_support (Makefile VARIANT).
//
// Kernel KPIs only, no Lilu or VirtualSMC. Once the task table is registered nothing is released: terminate() and
// requestTerminate() return false and the kmod stop routine refuses (Architect ruling 4, a runtime gate).

#pragma once

#include <IOKit/IOService.h>

class RyzentoshCPUHV : public IOService {
	OSDeclareDefaultStructors(RyzentoshCPUHV)

public:
	IOService *probe(IOService *provider, SInt32 *score) override;
	bool start(IOService *provider) override;
	void stop(IOService *provider) override;
	bool terminate(IOOptionBits options = 0) override;
	bool requestTerminate(IOService *provider, IOOptionBits options) override;
};
