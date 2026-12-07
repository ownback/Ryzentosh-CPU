// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "SensorKeys.h"
#include "RyzentoshCPU.h"
#include "../model/SmcEncoding.h"

namespace RyzentoshCPUKeys {

namespace {
Cache *gCache = nullptr;
} // namespace

Cache *sharedCache() {
	if (gCache)
		return gCache;
	// Only start() of the single RyzentoshCPU instance gets here before gCache is set (IOKit starts it in thread
	// context, and probe() admits one device), so a plain check-then-set is enough.
	auto c = IONewZero(Cache, 1);
	if (!c)
		return nullptr;
	c->lock = IOSimpleLockAlloc();
	if (!c->lock) {
		IODelete(c, Cache, 1);
		return nullptr;
	}
	c->tcxc = RyzentoshCPUModel::kSp78CantBeRead;
	gCache = c;
	return gCache;
}

SMC_RESULT CachedKey::readAccess() {
	// gCache is set before any key exists, and never freed.
	Cache *c = gCache;
	IOSimpleLockLock(c->lock);
	bool valid = field_ == Field::TCXc || c->pcptValid;
	uint16_t code = field_ == Field::TCXc ? c->tcxc : c->pcpt;
	if (!c->refreshArmed && c->owner)
		c->refreshArmed = c->owner->armRefreshForReadLocked(c->lastRefreshNs);
	IOSimpleLockUnlock(c->lock);
	// A temperature key carries Apple's in-band "can't be read" code (0x8000) instead; power has no such code, so a
	// power reading that doesn't exist yet is an SMC read error, as for any key the SMC can't read.
	if (!valid)
		return SmcNotReadable;
	RyzentoshCPUModel::storeBigEndian16(data, code);
	return SmcSuccess;
}

} // namespace RyzentoshCPUKeys
