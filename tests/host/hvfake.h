// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A fake kernel for the §3.2 publish and RyzentoshCPUHV's start() (ADR-0004 §3.2, §4.2). It models the 25G241
// addresses of §3.2: hv_get_support at 0xffffff80003ffd30, hv_support_available at 0xffffff8000e296d0 inside
// __DATA,__common (0xffffff8000c9e000, size 0x1bcda0), a slid header. The code bytes are generic x86-64 idioms built
// here (push rbp / mov rbp,rsp / mov eax,[rip+disp32] / pop rbp / ret), no Apple code.
//
// Memory: one int at varAddr (the variable). store() writes it only at varAddr. hv_get_support() reads it unless a
// script overrides a call; sysctlbyname reads the int at oidAddr (varAddr, or a different int `other`).

#pragma once

#include <cstring>

#include "../../src/model/HvStart.h"
#include "../../src/model/HvSupportPublish.h"

namespace hvfake {

using namespace RyzentoshCPUModel;

constexpr uint64_t kFnAddr = 0xffffff80003ffd30ull;
constexpr uint64_t kVarAddr = 0xffffff8000e296d0ull;
constexpr uint64_t kCommonStart = 0xffffff8000c9e000ull, kCommonSize = 0x1bcda0ull;
constexpr uint64_t kTextVmaddr = 0xffffff8000200000ull;
constexpr uint64_t kNow = 0x123456789ull;

// Start-platform and publish hook ids, in the order they were called.
enum Call : uint8_t {
	AllocRegistries, FreeRegistries, SetCallbacks, ReleaseCallbacks, AllocCommpage, FreeCommpage, RegisterSysctls,
	UnregisterSysctls, SetProperties, RemoveProperties, SetTaskTraps, SetThreadTraps, DisableTaskTraps, PublishResultCall,
	SchedulePublish, RegisterService,
	PubAddress, PubCode, PubSection, PubRoot, PubPut, PubGetSupport, PubSysctl, PubStore, CallCount
};

// The 12-byte frame form whose mov targets `target`.
inline void makeFrame(uint8_t *out, uint64_t fn, uint64_t target) {
	static const uint8_t kHead[6] = {0x55, 0x48, 0x89, 0xe5, 0x8b, 0x05};
	std::memcpy(out, kHead, 6);
	const uint32_t disp = static_cast<uint32_t>(target - (fn + 10));
	for (int i = 0; i < 4; i++)
		out[6 + i] = static_cast<uint8_t>(disp >> (8 * i));
	out[10] = 0x5d;
	out[11] = 0xc3;
}

// The 7-byte frameless form whose mov targets `target`.
inline void makeFrameless(uint8_t *out, uint64_t fn, uint64_t target) {
	out[0] = 0x8b;
	out[1] = 0x05;
	const uint32_t disp = static_cast<uint32_t>(target - (fn + 6));
	for (int i = 0; i < 4; i++)
		out[2 + i] = static_cast<uint8_t>(disp >> (8 * i));
	out[6] = 0xc3;
}

struct World {
	// ---- publish side ----
	uint8_t code[16];
	bool codeReadable;
	bool sectionFound;
	uint64_t header, text, sectAddr, sectSize;
	void *roots[2];            // what the first and second vfs_rootvnode() return
	int rootCalls, putCalls;
	void *lastPut;
	uint64_t varAddr;
	int32_t var;
	uint64_t oidAddr;
	int32_t other;
	int getSupportCalls;
	int getSupportScripted;    // the first N calls return getSupportScript[i] instead of the variable
	int32_t getSupportScript[4];
	int sysctlCalls;
	bool sysctlOk[4];          // per call
	size_t sysctlLen[4];       // per call
	int stores;
	uint64_t storeAddr[4];
	int32_t storeValue[4];
	// ---- start side ----
	bool fail[CallCount];      // a bool hook returns false
	int publishResults;
	HvPublishResult lastPublish;
	// ---- both ----
	Call seq[64];
	int seqLen;
	int calls[CallCount];
	int faults, infos;
	HvLogLine lastFault;
	HvLogLine lastInfo;
	int publishedInfos;
};

inline World *w(void *ctx) { return static_cast<World *>(ctx); }
inline void note(World *x, Call c) {
	x->calls[c]++;
	if (x->seqLen < 64)
		x->seq[x->seqLen++] = c;
}

// The bench state: frame form, variable 0 in __common, nothing mounted, both witnesses healthy.
inline void reset(World &x) {
	std::memset(&x, 0, sizeof x);
	makeFrame(x.code, kFnAddr, kVarAddr);
	x.code[12] = 0xcc;
	x.code[13] = 0xcc;
	x.code[14] = 0xcc;
	x.code[15] = 0xcc;
	x.codeReadable = true;
	x.sectionFound = true;
	x.header = kTextVmaddr;
	x.text = kTextVmaddr;
	x.sectAddr = kCommonStart;
	x.sectSize = kCommonSize;
	x.varAddr = kVarAddr;
	x.oidAddr = kVarAddr;
	for (int i = 0; i < 4; i++) {
		x.sysctlOk[i] = true;
		x.sysctlLen[i] = sizeof(int32_t);
	}
}

// Point the code at another variable address (for the bounds cases).
inline void retarget(World &x, uint64_t addr) {
	x.varAddr = addr;
	x.oidAddr = addr;
	makeFrame(x.code, kFnAddr, addr);
}

inline int faultCount(const World &x) { return x.faults; }

// ---- publish hooks ----
inline uint64_t pAddress(void *c) { note(w(c), PubAddress); return kFnAddr; }
inline const uint8_t *pCode(void *c, uint64_t address, uint32_t length) {
	World *x = w(c);
	note(x, PubCode);
	if (!x->codeReadable || address != kFnAddr || length > sizeof x->code)
		return nullptr;
	return x->code;
}
inline bool pSection(void *c, uint64_t *h, uint64_t *t, uint64_t *a, uint64_t *s) {
	World *x = w(c);
	note(x, PubSection);
	if (!x->sectionFound)
		return false;
	*h = x->header;
	*t = x->text;
	*a = x->sectAddr;
	*s = x->sectSize;
	return true;
}
inline void *pRoot(void *c) {
	World *x = w(c);
	note(x, PubRoot);
	void *r = x->rootCalls < 2 ? x->roots[x->rootCalls] : nullptr;
	x->rootCalls++;
	return r;
}
inline void pPut(void *c, void *vnode) {
	World *x = w(c);
	note(x, PubPut);
	x->putCalls++;
	x->lastPut = vnode;
}
inline int32_t pGetSupport(void *c) {
	World *x = w(c);
	note(x, PubGetSupport);
	const int i = x->getSupportCalls++;
	if (i < x->getSupportScripted && i < 4)
		return x->getSupportScript[i];
	return x->var;
}
inline bool pSysctl(void *c, int32_t *value, size_t *length) {
	World *x = w(c);
	note(x, PubSysctl);
	const int i = x->sysctlCalls++;
	const bool ok = i < 4 ? x->sysctlOk[i] : true;
	*length = i < 4 ? x->sysctlLen[i] : sizeof(int32_t);
	*value = x->oidAddr == x->varAddr ? x->var : x->other;
	return ok;
}
inline void pStore(void *c, uint64_t address, int32_t value) {
	World *x = w(c);
	note(x, PubStore);
	if (x->stores < 4) {
		x->storeAddr[x->stores] = address;
		x->storeValue[x->stores] = value;
	}
	x->stores++;
	if (address == x->varAddr)
		x->var = value;
}
inline uint64_t pNow(void *) { return kNow; }
inline void pLog(void *c, const HvLogLine *line) {
	World *x = w(c);
	if (line->kind == HvLogKind::Fault) {
		x->faults++;
		x->lastFault = *line;
	} else {
		x->infos++;
		x->lastInfo = *line;
		if (line->event == HvLogEvent::Published)
			x->publishedInfos++;
	}
}

inline HvPublishPlatform publishPlatform(World &x) {
	return {&x, pAddress, pCode, pSection, pRoot, pPut, pGetSupport, pSysctl, pStore, pNow, pLog};
}

// ---- start hooks ----
inline bool sStep(void *c, Call id) {
	World *x = w(c);
	note(x, id);
	return !x->fail[id];
}
inline bool sAllocRegistries(void *c) { return sStep(c, AllocRegistries); }
inline void sFreeRegistries(void *c) { note(w(c), FreeRegistries); }
inline bool sSetCallbacks(void *c) { return sStep(c, SetCallbacks); }
inline void sReleaseCallbacks(void *c) { note(w(c), ReleaseCallbacks); }
inline bool sAllocCommpage(void *c) { return sStep(c, AllocCommpage); }
inline void sFreeCommpage(void *c) { note(w(c), FreeCommpage); }
inline bool sRegisterSysctls(void *c) { return sStep(c, RegisterSysctls); }
inline void sUnregisterSysctls(void *c) { note(w(c), UnregisterSysctls); }
inline bool sSetProperties(void *c) { return sStep(c, SetProperties); }
inline void sRemoveProperties(void *c) { note(w(c), RemoveProperties); }
inline bool sSetTaskTraps(void *c) { return sStep(c, SetTaskTraps); }
inline bool sSetThreadTraps(void *c) { return sStep(c, SetThreadTraps); }
inline void sDisableTaskTraps(void *c) { note(w(c), DisableTaskTraps); }
inline void sPublishResult(void *c, const HvPublishResult *r) {
	World *x = w(c);
	note(x, PublishResultCall);
	x->publishResults++;
	x->lastPublish = *r;
}
inline void sSchedulePublish(void *c) { note(w(c), SchedulePublish); }
inline void sRegisterService(void *c) { note(w(c), RegisterService); }

inline HvStartPlatform startPlatform(World &x) {
	return {&x, sAllocRegistries, sFreeRegistries, sSetCallbacks, sReleaseCallbacks, sAllocCommpage, sFreeCommpage,
	        sRegisterSysctls, sUnregisterSysctls, sSetProperties, sRemoveProperties, sSetTaskTraps, sSetThreadTraps,
	        sDisableTaskTraps, sPublishResult, sSchedulePublish, sRegisterService, pLog};
}

// The number of publish hooks called (any of them).
inline int publishCalls(const World &x) {
	int n = 0;
	for (int c = PubAddress; c <= PubStore; c++)
		n += x.calls[c];
	return n;
}

} // namespace hvfake
