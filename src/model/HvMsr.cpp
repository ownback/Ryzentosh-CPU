// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The MSR traps (HvMsr.h). The index table is numbers only (PR-stage RE 2 item 1, AppleHV `msr_rlut`; PROVENANCE.md).

#include "HvMsr.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

namespace {

// [first, last] index -> first MSR, consecutive (PR-stage RE 2 item 1). Every index 1..0x99 has an MSR.
struct MsrRange {
	uint32_t first;
	uint32_t last;
	uint32_t msr;
};

constexpr MsrRange kRanges[] = {
	{0x01, 0x04, 0xC0000081u}, {0x05, 0x05, 0xC0000102u}, {0x06, 0x06, 0xC0000103u}, {0x07, 0x07, 0x48u},
	{0x08, 0x0F, 0xC1u},       {0x10, 0x17, 0x4C1u},      {0x18, 0x1F, 0x186u},      {0x20, 0x23, 0x309u},
	{0x24, 0x29, 0x38Du},      {0x2A, 0x2A, 0x329u},      {0x2B, 0x2C, 0x1C8u},      {0x2D, 0x2E, 0x1DDu},
	{0x2F, 0x4E, 0x680u},      {0x4F, 0x6E, 0x6C0u},      {0x6F, 0x8E, 0xDC0u},      {0x8F, 0x8F, 0xDA0u},
	{0x90, 0x90, 0x10u},       {0x91, 0x93, 0x174u},      {0x94, 0x95, 0xC0000100u}, {0x96, 0x96, 0x1D9u},
	{0x97, 0x97, 0x10Au},      {0x98, 0x98, 0x49u},       {0x99, 0x99, 0x10Bu},
};

bool bitOf(const uint64_t *words, uint32_t index) { return ((words[index / 64] >> (index % 64)) & 1) != 0; }
void setBit(uint64_t *words, uint32_t index, bool on) {
	const uint64_t m = 1ull << (index % 64);
	words[index / 64] = on ? (words[index / 64] | m) : (words[index / 64] & ~m);
}

bool indexOk(uint32_t index) { return index != 0 && index <= kHvMsrIndexMax; }

// Trap 10's WRITE refusals: 0x18-0x1F, 0x24, 0x26 and DEBUGCTL (0x96).
bool writeRefused(uint32_t index) {
	return (index >= 0x18 && index <= 0x1F) || index == 0x24 || index == 0x26 || index == kHvMsrIndexDebugctl;
}

} // namespace

uint32_t hvMsrNumber(uint32_t index) {
	for (const MsrRange &r : kRanges)
		if (index >= r.first && index <= r.last)
			return r.msr + (index - r.first);
	return 0;
}

bool hvMsrIndexOf(uint32_t msr, uint32_t *index) {
	for (const MsrRange &r : kRanges) {
		const uint32_t count = r.last - r.first + 1;
		if (msr >= r.msr && msr - r.msr < count) {
			*index = r.first + (msr - r.msr);
			return true;
		}
	}
	return false;
}

uint32_t hvDecodeManagedMsr(uint64_t arg, uint32_t *index) {
	if (arg == 0 || arg > kHvMsrIndexMax)
		return kHvBadArgument;
	*index = static_cast<uint32_t>(arg);
	return kHvSuccess;
}

uint32_t hvDecodeMsrAccess(uint64_t arg, HvMsrAccess *out) {
	const uint32_t index = static_cast<uint32_t>(arg);
	const uint32_t flags = static_cast<uint32_t>(arg >> 32);
	if (!indexOk(index))
		return kHvBadArgument;
	out->index = index;
	out->read = (flags & kHvMsrAccessRead) != 0;
	out->write = (flags & kHvMsrAccessWrite) != 0;
	return kHvSuccess;
}

bool hvMsrAllIdsHas(const HvMsrAllIds &ids, uint32_t index) { return index <= kHvMsrIndexMax && bitOf(ids.bits, index); }

void hvMsrAllIdsSet(HvMsrAllIds &ids, uint32_t index) {
	if (index <= kHvMsrIndexMax)
		setBit(ids.bits, index, true);
}

HvMsrAllIds hvMsrAllIdsAmd(const HvMsrCpuFacts &facts) {
	HvMsrAllIds ids = {};
	for (uint32_t i = 0; i <= 6; i++)
		hvMsrAllIdsSet(ids, i);
	for (uint32_t i = 0x90; i <= 0x96; i++)
		hvMsrAllIdsSet(ids, i);
	if (facts.specCtrl)
		hvMsrAllIdsSet(ids, 0x07);
	if (facts.archCapabilities)
		hvMsrAllIdsSet(ids, 0x97);
	if (facts.predCmd)
		hvMsrAllIdsSet(ids, 0x98);
	if (facts.flushCmd)
		hvMsrAllIdsSet(ids, 0x99);
	return ids;
}

HvMsrCpuFacts hvMsrCpuFactsAmd(uint32_t edx7, uint32_t ebx80000008) {
	HvMsrCpuFacts f = {};
	f.specCtrl = hvSpecCtrlMask(ebx80000008, edx7) != 0;
	f.archCapabilities = ((edx7 >> 29) & 1) != 0;
	f.predCmd = ((ebx80000008 >> 12) & 1) != 0 || ((edx7 >> 26) & 1) != 0;
	f.flushCmd = ((edx7 >> 28) & 1) != 0;
	return f;
}

uint64_t hvSpecCtrlMask(uint32_t ebx80000008, uint32_t edx7) {
	const auto has = [](uint32_t w, uint32_t b) { return ((w >> b) & 1) != 0; };
	uint64_t m = 0;
	if (has(ebx80000008, 14) || has(edx7, 26))
		m |= 1u << 0;   // IBRS
	if (has(ebx80000008, 15) || has(edx7, 27))
		m |= 1u << 1;   // STIBP
	if (has(ebx80000008, 24) || has(edx7, 31))
		m |= 1u << 2;   // SSBD
	if (has(ebx80000008, 28))
		m |= 1u << 7;   // PSFD
	return m;
}

uint32_t hvVirtualAddressBits(uint32_t ecx7) { return ((ecx7 >> 16) & 1) != 0 ? 57u : 48u; }

uint32_t hvMsrManage(HvMsrState &state, const HvMsrAllIds &ids, uint64_t arg, bool enable) {
	if (arg == 0 || arg > kHvMsrIndexMax)
		return kHvBadArgument;
	const uint32_t index = static_cast<uint32_t>(arg);
	if (!hvMsrAllIdsHas(ids, index))
		return kHvUnsupported;
	if (index > kHvMsrIndexManagedMax)
		return kHvSuccess;   // a successful no-op (RE 2 item 1)
	if (!enable) {
		if (bitOf(state.managed, index)) {
			setBit(state.managed, index, false);
			state.managedCount--;
		}
		setBit(state.nativeRead, index, false);
		setBit(state.nativeWrite, index, false);
		return kHvSuccess;
	}
	if (bitOf(state.managed, index))
		return kHvSuccess;
	// The PMC twin: 8..0xF (PERFCTR) and 0x10..0x17 (the full-width counters) name the same counters.
	if (index >= 0x08 && index <= 0x17) {
		const uint32_t twin = index < 0x10 ? index + 8 : index - 8;
		if (bitOf(state.managed, twin))
			return kHvBusy;
	}
	if (state.managedCount >= kHvMsrStoreMax)
		return kHvNoResources;
	setBit(state.managed, index, true);
	state.managedCount++;
	return kHvSuccess;
}

uint32_t hvMsrSetAccess(HvMsrState &state, const HvMsrAllIds &ids, uint64_t arg) {
	HvMsrAccess a = {};
	const uint32_t r = hvDecodeMsrAccess(arg, &a);
	if (r != kHvSuccess)
		return r;
	if (!hvMsrAllIdsHas(ids, a.index))
		return kHvUnsupported;
	if (a.index <= kHvMsrIndexManagedMax && !bitOf(state.managed, a.index))
		return kHvBadArgument;
	if (a.index == kHvMsrIndexTsc) {   // only the read bit changes; WRITE is ignored and the trap succeeds
		setBit(state.nativeRead, a.index, a.read);
		return kHvSuccess;
	}
	if (a.write && writeRefused(a.index))
		return kHvBadArgument;
	setBit(state.nativeRead, a.index, a.read);
	setBit(state.nativeWrite, a.index, a.write);
	return kHvSuccess;
}

bool hvMsrIsManaged(const HvMsrState &state, uint32_t index) {
	return index <= kHvMsrIndexMax && bitOf(state.managed, index);
}

HvMsrPassthrough hvMsrNativeOf(const HvMsrState &state, uint32_t index, const HvMsrHw &hw) {
	if (index > kHvMsrIndexMax)
		return {false, false};
	return hvMsrPassthrough(hvMsrNumber(index), bitOf(state.nativeRead, index), bitOf(state.nativeWrite, index), hw);
}

bool hvMsrpmBit(uint32_t msr, uint32_t *byteOffset, uint32_t *bit) {
	uint32_t base = 0;
	uint32_t rel = 0;
	if (msr <= 0x1FFFu) {
		base = 0x000;
		rel = msr;
	} else if (msr >= 0xC0000000u && msr <= 0xC0001FFFu) {
		base = 0x800;
		rel = msr - 0xC0000000u;
	} else if (msr >= 0xC0010000u && msr <= 0xC0011FFFu) {
		base = 0x1000;
		rel = msr - 0xC0010000u;
	} else {
		return false;
	}
	*byteOffset = base + rel / 4;
	*bit = (rel % 4) * 2;
	return true;
}

HvMsrSwitch hvMsrNativeSwitch(uint32_t msr, const HvMsrHw &hw) {
	switch (msr) {
	case kMsrStar:
	case kMsrLstar:
	case kMsrCstar:
	case kMsrSfmask:
	case kMsrKernelGsBase:
	case kMsrSysenterCs:
	case kMsrSysenterEsp:
	case kMsrSysenterEip:
	case kMsrFsBase:
	case kMsrGsBase:
		return HvMsrSwitch::Vmload;
	case kMsrSpecCtrl:
		return hw.vSpecCtrl ? HvMsrSwitch::Vmcb : HvMsrSwitch::Manual;
	case kMsrDebugctl:
		return hw.lbrVirt ? HvMsrSwitch::Vmcb : HvMsrSwitch::Intercept;
	case kMsrTscAux:
		return HvMsrSwitch::Manual;
	case kMsrTsc:
		return HvMsrSwitch::TscOffset;
	case kMsrPredCmd:
	case kMsrFlushCmd:
	case kMsrArchCapabilitiesNum:
		return HvMsrSwitch::Stateless;
	default:
		return HvMsrSwitch::Intercept;
	}
}

uint32_t hvMsrManualSwapList(const HvMsrState &state, const HvMsrHw &hw, uint32_t *out, uint32_t max) {
	uint32_t n = 0;
	if (n < max)
		out[n++] = kMsrTscAux;
	for (uint32_t index = 1; index <= kHvMsrIndexMax && n < max; index++) {
		const uint32_t msr = hvMsrNumber(index);
		if (msr == kMsrTscAux || hvMsrNativeSwitch(msr, hw) != HvMsrSwitch::Manual)
			continue;
		if (bitOf(state.managed, index) || bitOf(state.nativeRead, index) || bitOf(state.nativeWrite, index))
			out[n++] = msr;
	}
	return n;
}

HvMsrPassthrough hvMsrPassthrough(uint32_t msr, bool wantRead, bool wantWrite, const HvMsrHw &hw) {
	switch (hvMsrNativeSwitch(msr, hw)) {
	case HvMsrSwitch::Intercept:
		return {false, false};
	case HvMsrSwitch::TscOffset:   // a guest TSC write always exits to user space (RE 2 item 4)
		return {wantRead, false};
	case HvMsrSwitch::Vmload:
	case HvMsrSwitch::Vmcb:
	case HvMsrSwitch::Manual:
	case HvMsrSwitch::Stateless:
		break;
	}
	return {wantRead, wantWrite};
}

bool hvMsrpmApply(uint8_t *msrpm, uint32_t msr, bool wantRead, bool wantWrite, const HvMsrHw &hw) {
	uint32_t off = 0, bit = 0;
	if (!hvMsrpmBit(msr, &off, &bit))
		return false;
	const HvMsrPassthrough p = hvMsrPassthrough(msr, wantRead, wantWrite, hw);
	const uint32_t rmask = 1u << bit, wmask = 1u << (bit + 1);
	uint32_t v = msrpm[off];
	v = p.readNative ? (v & ~rmask) : (v | rmask);
	v = p.writeNative ? (v & ~wmask) : (v | wmask);
	msrpm[off] = static_cast<uint8_t>(v);
	return true;
}

} // namespace RyzentoshCPUModel
