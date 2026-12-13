// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The MSR value transport (HvMsrCache.h; amdhv kext/Source/core/Frontend.cpp @ 627b9f1, PROVENANCE.md).

#include "HvMsrCache.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

uint64_t load64(const uint8_t *p) {
	uint64_t v;
	__builtin_memcpy(&v, p, 8);
	return v;
}

void store64(uint8_t *p, uint64_t v) { __builtin_memcpy(p, &v, 8); }

uint8_t *valueAt(uint8_t *rw, uint32_t idx) { return rw + kHvRwMsrValues + idx * kHvRwMsrValueBytes; }
const uint8_t *valueAt(const uint8_t *rw, uint32_t idx) { return rw + kHvRwMsrValues + idx * kHvRwMsrValueBytes; }
uint8_t *validWordAt(uint8_t *rw, uint32_t idx) { return rw + kHvRwMsrValid + (idx / 64) * 8; }

void setValid(uint8_t *rw, uint32_t idx, bool on) {
	uint8_t *w = validWordAt(rw, idx);
	const uint64_t m = 1ull << (idx % 64);
	const uint64_t v = load64(w);
	store64(w, on ? (v | m) : (v & ~m));
}

uint8_t *entryAt(uint8_t *page, uint8_t pos) { return page + static_cast<uint32_t>(pos) * kHvRoStoreEntryBytes; }

bool held(const HvMsrAllIds &ids, uint32_t idx) {
	return idx >= kHvMsrHeldFirst && idx <= kHvMsrHeldLast && hvMsrAllIdsHas(ids, idx);
}

bool canonical(uint64_t v, uint32_t bits) {
	const uint64_t top = v >> (bits - 1);
	return top == 0 || top == (~0ull >> (bits - 1));
}

void writeEntry(uint8_t *page, uint8_t pos, uint32_t msr, uint64_t value) {
	uint8_t *e = entryAt(page, pos);
	__builtin_memset(e, 0, kHvRoStoreEntryBytes);
	__builtin_memcpy(e + kHvRoStoreEntryMsr, &msr, 4);
	store64(e + kHvRoStoreEntryValue, value);
}

} // namespace

bool hvMsrValueLoadable(uint32_t msr, uint64_t value, const HvMsrLoadRules &rules) {
	switch (msr) {
	case kMsrLstar:
	case kMsrCstar:
	case kMsrKernelGsBase:
		return canonical(value, rules.vaBits);
	case kMsrTscAux:
	case kMsrSfmask:
		return (value >> 32) == 0;
	case kMsrSpecCtrl:
		return (value & ~rules.specCtrlMask) == 0;
	default:
		return true;
	}
}

uint32_t hvMsrCacheTake(const uint8_t *rwSlot, const HvMsrAllIds &ids, const HvMsrLoadRules &rules, HvMsrHeld &out) {
	const uint64_t valid = load64(rwSlot + kHvRwMsrValid);   // indices 1..7 are in the first word
	for (uint32_t idx = kHvMsrHeldFirst; idx <= kHvMsrHeldLast; idx++) {
		if (((valid >> idx) & 1) == 0 || !held(ids, idx))
			continue;
		const uint64_t v = load64(valueAt(rwSlot, idx));
		if (!hvMsrValueLoadable(hvMsrNumber(idx), v, rules))
			return idx;
		out.value[idx] = v;
	}
	return 0;
}

void hvMsrCachePublish(uint8_t *rwSlot, const uint8_t *roSlot, uint8_t *roPage, const HvMsrAllIds &ids,
                       const HvMsrHeld &h) {
	for (uint32_t idx = kHvMsrHeldFirst; idx <= kHvMsrHeldLast; idx++) {
		if (!held(ids, idx))
			continue;
		const uint8_t pos = roSlot[kHvRoMsrPos + idx];
		if (pos != kHvRoMsrPosNone) {
			writeEntry(roPage, pos, hvMsrNumber(idx), h.value[idx]);
			setValid(rwSlot, idx, false);
		} else {
			store64(valueAt(rwSlot, idx), h.value[idx]);
			setValid(rwSlot, idx, true);
		}
	}
}

void hvMsrCacheInit(uint8_t *rwSlot, uint8_t *roSlot, uint8_t *roPage, const HvMsrAllIds &ids, const HvMsrHeld &h) {
	__builtin_memset(roSlot + kHvRoMsrPos, kHvRoMsrPosNone, kHvRwMsrCacheLast + 1);
	__builtin_memset(rwSlot + kHvRwMsrValid, 0, kHvRwMsrValidWords * 8);
	hvMsrCachePublish(rwSlot, roSlot, roPage, ids, h);
}

uint32_t hvMsrManageSlots(HvMsrState &state, const HvMsrAllIds &ids, uint64_t arg, bool enable, uint8_t *rwSlot,
                          uint8_t *roSlot, uint8_t *roPage, const HvMsrHeld &h) {
	const bool inRange = arg != 0 && arg <= kHvRwMsrCacheLast;
	const uint32_t idx = inRange ? static_cast<uint32_t>(arg) : 0;
	const bool was = inRange && hvMsrIsManaged(state, idx);
	const uint32_t r = hvMsrManage(state, ids, arg, enable);
	if (r != kHvSuccess || !inRange)
		return r;
	const bool now = hvMsrIsManaged(state, idx);
	if (!was && now) {
		bool used[kHvMsrStoreMax] = {};
		for (uint32_t i = 0; i <= kHvRwMsrCacheLast; i++) {
			const uint8_t p = roSlot[kHvRoMsrPos + i];
			if (p != kHvRoMsrPosNone && p < kHvMsrStoreMax)
				used[p] = true;
		}
		uint8_t pos = 0;
		while (pos < kHvMsrStoreMax && used[pos])
			pos++;   // hvMsrManage keeps the count below kHvMsrStoreMax, so a free position exists
		roSlot[kHvRoMsrPos + idx] = pos;
		writeEntry(roPage, pos, hvMsrNumber(idx), held(ids, idx) ? h.value[idx] : 0);
		setValid(rwSlot, idx, false);
	} else if (was && !now) {
		const uint8_t pos = roSlot[kHvRoMsrPos + idx];
		uint64_t v = held(ids, idx) ? h.value[idx] : 0;
		if (pos != kHvRoMsrPosNone) {
			v = load64(entryAt(roPage, pos) + kHvRoStoreEntryValue);
			__builtin_memset(entryAt(roPage, pos), 0, kHvRoStoreEntryBytes);
		}
		roSlot[kHvRoMsrPos + idx] = kHvRoMsrPosNone;
		store64(valueAt(rwSlot, idx), v);
		setValid(rwSlot, idx, true);
	}
	return kHvSuccess;
}

} // namespace RyzentoshCPUModel
