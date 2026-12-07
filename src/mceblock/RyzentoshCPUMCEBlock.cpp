// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "RyzentoshCPUMCEBlock.h"
#include "../kext/Platform.h"

OSDefineMetaClassAndStructors(RyzentoshCPUMCEBlock, IOService)

IOService *RyzentoshCPUMCEBlock::probe(IOService *provider, SInt32 *score) {
	// Only an AMD CPU needs the reporter kept away. Declining here lets the next candidate in the category
	// (Apple's controller) attach, which is right on Intel.
	if (!RyzentoshCPUPlatform::identifyCpu().amd)
		return nullptr;
	return IOService::probe(provider, score);
}

bool RyzentoshCPUMCEBlock::start(IOService *provider) {
	if (!IOService::start(provider))
		return false;
	// Holding the match category is the whole job: no hardware access, no registerService(), nothing to stop.
	RCPU_LOG("holding the AppleIntelMCEInterruptController match category (AMD CPU)");
	return true;
}
