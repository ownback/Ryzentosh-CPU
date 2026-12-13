// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUSysctl: the owner of the machdep.ryzentosh and machdep.ryzentosh.cpu sysctl nodes (review N1 of B1;
// SysctlParents.h has the PlugIn side). Its own personality on IOResources, so the parents don't depend on the sensor
// service's start (which can stop for sensor reasons) and exist as soon as the main kext loads. start() registers both
// nodes once, then publishes the service; callPlatformFunction hands the .cpu children list to a PlugIn. Nothing is
// ever unregistered; the kmod refuses to unload (kmod_info.c).

#pragma once

#include <IOKit/IOService.h>

class RyzentoshCPUSysctl : public IOService {
	OSDeclareDefaultStructors(RyzentoshCPUSysctl)

public:
	bool start(IOService *provider) override;
	IOReturn callPlatformFunction(const OSSymbol *functionName, bool waitForFunction, void *param1, void *param2,
	                              void *param3, void *param4) override;
};
