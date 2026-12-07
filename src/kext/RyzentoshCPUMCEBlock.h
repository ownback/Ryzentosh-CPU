// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUMCEBlock keeps Apple's Intel machine-check reporter off an AMD CPU, by IOKit matching alone.
//
// On 25G241, AppleIntelMCEReporter.kext has two personalities (verified on the bench, plutil -p of its Info.plist):
//  - AppleIntelMCEInterruptController: IOProviderClass IOPlatformExpertDevice, IOMatchCategory
//    "AppleIntelMCEInterruptController", IOPropertyMatch board-id in {Mac-F60DEB81FF30ACF6 (MacPro6,1),
//    Mac-7BA5B2D9E42DDD94 (iMacPro1,1), Mac-27AD2F918AE68F61 (MacPro7,1)}, no IOProbeScore (0).
//  - AppleIntelMCEReporter: matches the AppleIntelMCEInterruptNub the controller publishes.
// Our personality (Info.plist) matches the same provider in the same match category with a higher probe score.
// IOKit attaches at most one driver per match category, so with us attached the controller never starts, never
// publishes its nub, and the reporter never matches. On an Intel CPU probe() declines, and Apple's driver attaches as
// on a real Mac. ADR-0001 §5 has the full reasoning.

#pragma once

#include <IOKit/IOService.h>

class RyzentoshCPUMCEBlock : public IOService {
	OSDeclareDefaultStructors(RyzentoshCPUMCEBlock)

public:
	IOService *probe(IOService *provider, SInt32 *score) override;
	bool start(IOService *provider) override;
};
