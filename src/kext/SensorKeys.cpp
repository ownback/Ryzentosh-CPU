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
	// Only start() of the single RyzentoshCPU instance gets here before gCache is set (IOKit starts it once, in
	// thread context), so a plain check-then-set is enough.
	auto c = IONewZero(Cache, 1);
	if (!c)
		return nullptr;
	c->lock = IOSimpleLockAlloc();
	if (!c->lock) {
		IODeleteZero(c, Cache, 1);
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
	uint16_t code = field_ == Field::TCXc ? c->tcxc : c->pcpt;
	if (!c->refreshArmed && c->owner)
		c->refreshArmed = c->owner->armRefreshForReadLocked(c->lastRefreshNs);
	IOSimpleLockUnlock(c->lock);
	RyzentoshCPUModel::storeBigEndian16(data, code);
	return SmcSuccess;
}

} // namespace RyzentoshCPUKeys
