// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The kern.hv_support publish (ADR-0004 §3.2, §3.2.2; the sequence and the facts are in HvSupportPublish.h). The
// slide, the bounds and the RIP-target arithmetic are KernelShape's (slideSection, rangeHolds), shared with B1.

#include "HvSupportPublish.h"

#include "KernelShape.h"

namespace RyzentoshCPUModel {

namespace {

constexpr uint64_t kVarSize = sizeof(int32_t);

bool shapeWellFormed(const HvSupportShape &s) {
	return s.bytes != nullptr && s.length >= 1 && s.length <= kHvSupportMaxShapeLength &&
	       static_cast<uint32_t>(s.dispOffset) + 4 <= s.length;
}

// Exactly shape.length bytes match, every byte compared except the disp32.
bool matchShape(const uint8_t *code, uint32_t available, const HvSupportShape &s) {
	if (!shapeWellFormed(s) || available < s.length)
		return false;
	for (uint32_t i = 0; i < s.length; i++) {
		if (i >= s.dispOffset && i < static_cast<uint32_t>(s.dispOffset) + 4)
			continue;
		if (code[i] != s.bytes[i])
			return false;
	}
	return true;
}

uint64_t decodeTarget(const uint8_t *code, uint64_t fnAddr, const HvSupportShape &s) {
	const ShapeMask mask = {s.dispOffset, static_cast<uint16_t>(s.dispOffset + 4), ShapeMaskKind::RipDisp32};
	return ripTarget(fnAddr, code, mask);
}

void logLine(const HvPublishPlatform &p, HvLogKind kind, HvLogEvent event, HvPublishReason reason, uint64_t a,
             uint64_t b) {
	if (p.log == nullptr)
		return;
	const HvLogLine line = {kind, event, reason, HvStartStep::None, a, b};
	p.log(p.ctx, &line);
}

HvSupportWitness readWitnesses(const HvPublishPlatform &p) {
	HvSupportWitness w = {};
	// Both are read every time, in this order, even when the first already disagrees.
	w.viaGetSupport = p.hvGetSupport(p.ctx);
	int32_t value = 0;
	size_t length = 0;
	w.sysctlOk = p.sysctlHvSupport(p.ctx, &value, &length);
	w.sysctlLength = length;
	w.viaSysctl = value;
	return w;
}

HvPublishResult refuse(const HvPublishPlatform &p, HvPublishReason reason, uint64_t address) {
	logLine(p, HvLogKind::Fault, HvLogEvent::PublishRefused, reason, address, 0);
	return {false, false, reason, address, 0};
}

} // namespace

const char *hvPublishReasonString(HvPublishReason reason) {
	switch (reason) {
	case HvPublishReason::None: return "none";
	case HvPublishReason::Shape: return "shape";
	case HvPublishReason::Bounds: return "bounds";
	case HvPublishReason::InitialValue: return "initial-value";
	case HvPublishReason::RootMounted: return "root-mounted";
	case HvPublishReason::ReadBack: return "read-back";
	case HvPublishReason::Count: break;
	}
	return "unknown";
}

bool hvDecodeSupportAddress(const uint8_t *code, uint32_t available, uint64_t fnAddr, const HvSupportShapes &shapes,
                            uint64_t *address) {
	if (address != nullptr)
		*address = 0;
	if (code == nullptr || address == nullptr)
		return false;
	const HvSupportShape *const kForms[2] = {&shapes.frame, &shapes.frameless};
	for (const HvSupportShape *s : kForms) {
		if (matchShape(code, available, *s)) {
			*address = decodeTarget(code, fnAddr, *s);
			return true;
		}
	}
	return false;
}

HvWitnessVerdict hvCheckWitnesses(const HvSupportWitness &witness, int32_t expected) {
	if (witness.viaGetSupport != expected)
		return HvWitnessVerdict::GetSupportValue;
	if (!witness.sysctlOk)
		return HvWitnessVerdict::SysctlError;
	if (witness.sysctlLength != sizeof(int32_t))
		return HvWitnessVerdict::SysctlLength;
	if (witness.viaSysctl != expected)
		return HvWitnessVerdict::SysctlValue;
	return HvWitnessVerdict::Agree;
}

HvPublishResult hvPublishSupport(const HvPublishPlatform &p, const HvSupportShapes &shapes) {
	// Decode (condition 2).
	const uint64_t fn = p.hvGetSupportAddress(p.ctx);
	const uint8_t *code = p.codeBytes(p.ctx, fn, kHvSupportMaxShapeLength);
	uint64_t address = 0;
	if (!hvDecodeSupportAddress(code, code != nullptr ? kHvSupportMaxShapeLength : 0, fn, shapes, &address))
		return refuse(p, HvPublishReason::Shape, 0);

	// Bounds (condition 3): aligned, inside the running kernel's __DATA,__common.
	uint64_t header = 0, text = 0, sectAddr = 0, sectSize = 0;
	if (!p.commonSection(p.ctx, &header, &text, &sectAddr, &sectSize))
		return refuse(p, HvPublishReason::Bounds, address);
	logLine(p, HvLogKind::Info, HvLogEvent::HeaderSlide, HvPublishReason::None, header, text);
	KernelRange common = {0, 0};
	if (!slideSection(header, text, sectAddr, sectSize, common) || !rangeHolds(common, address, kVarSize, kVarSize))
		return refuse(p, HvPublishReason::Bounds, address);

	// Step 1: the root isn't mounted yet.
	if (void *root = p.rootVnode(p.ctx)) {
		p.vnodePut(p.ctx, root);
		return refuse(p, HvPublishReason::RootMounted, address);
	}

	// Step 2: both witnesses read 0.
	if (hvCheckWitnesses(readWitnesses(p), 0) != HvWitnessVerdict::Agree)
		return refuse(p, HvPublishReason::InitialValue, address);

	// Step 3: one sequentially consistent store.
	p.store(p.ctx, address, 1);
	const uint64_t publishTime = p.now(p.ctx);

	// Step 4: both witnesses read 1, else 0 goes back.
	if (hvCheckWitnesses(readWitnesses(p), 1) != HvWitnessVerdict::Agree) {
		p.store(p.ctx, address, 0);
		return refuse(p, HvPublishReason::ReadBack, address);
	}

	logLine(p, HvLogKind::Info, HvLogEvent::Published, HvPublishReason::None, address, publishTime);

	// Step 5: still no root, so the store preceded every user-space reader.
	bool ordered = true;
	if (void *root = p.rootVnode(p.ctx)) {
		p.vnodePut(p.ctx, root);
		ordered = false;
		logLine(p, HvLogKind::Fault, HvLogEvent::NotOrdered, HvPublishReason::None, address, publishTime);
	}
	return {true, ordered, HvPublishReason::None, address, publishTime};
}

} // namespace RyzentoshCPUModel
