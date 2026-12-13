// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// ADR-0004 §3.2 and §9 (host): the hv_get_support decoder, the witnesses, and the publish's fail-closed paths with the
// readers, the header lookups, vfs_rootvnode/vnode_put and the store faked (hvfake.h). Every code buffer is built
// here from generic x86-64 idioms; no Apple code bytes.

#include <cstring>

#include "check.h"
#include "hvfake.h"
#include "../../src/model/HvSupportPublish.h"

using namespace RyzentoshCPUModel;
using namespace hvfake;

namespace {

World g;
int gDummyVnode;
void *const kVnode = &gDummyVnode;

HvPublishResult publish() {
	return hvPublishSupport(publishPlatform(g), kHvSupportShapes);
}

bool decode(const uint8_t *code, uint32_t available, uint64_t fn, uint64_t *out) {
	return hvDecodeSupportAddress(code, available, fn, kHvSupportShapes, out);
}

// A refusal: nothing written, exactly one fault naming the check, HVSupportPublished false.
void checkRefused(const HvPublishResult &r, HvPublishReason reason) {
	CHECK(!r.published);
	CHECK(r.reason == reason);
	CHECK_EQ(g.stores, 0);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::PublishRefused);
	CHECK(g.lastFault.publishReason == reason);
	CHECK_EQ(g.putCalls, g.roots[0] != nullptr && g.rootCalls > 0 ? 1 : 0);
	CHECK_EQ(g.publishedInfos, 0);
}

// A read-back failure: 1 stored, then 0 stored back, one fault.
void checkReadBack(const HvPublishResult &r) {
	CHECK(!r.published);
	CHECK(r.reason == HvPublishReason::ReadBack);
	CHECK_EQ(g.stores, 2);
	CHECK_EQ(g.storeValue[0], 1);
	CHECK_EQ(g.storeValue[1], 0);
	CHECK(g.storeAddr[0] == kVarAddr && g.storeAddr[1] == kVarAddr);
	CHECK_EQ(g.var, 0);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::PublishRefused);
	CHECK(g.lastFault.publishReason == HvPublishReason::ReadBack);
	CHECK_EQ(g.publishedInfos, 0);
}

} // namespace

// ---- The decoder (condition 2) ------------------------------------------------------------------------------------

TEST(hvdecode_frame_positive_and_negative_displacement) {
	uint8_t code[12];
	uint64_t a = 1;
	makeFrame(code, kFnAddr, kVarAddr);
	CHECK(decode(code, 12, kFnAddr, &a));
	CHECK(a == kVarAddr);
	const uint64_t below = kFnAddr + 10 - 0x2000;
	makeFrame(code, kFnAddr, below);
	CHECK(decode(code, 12, kFnAddr, &a));
	CHECK(a == below);
}

TEST(hvdecode_frameless_positive_and_negative_displacement) {
	uint8_t code[12];
	std::memset(code, 0xcc, sizeof code);
	uint64_t a = 1;
	makeFrameless(code, kFnAddr, kVarAddr);
	CHECK(decode(code, 12, kFnAddr, &a));   // the bytes after its ret are the next function's
	CHECK(a == kVarAddr);
	const uint64_t below = kFnAddr + 6 - 0x10;
	makeFrameless(code, kFnAddr, below);
	CHECK(decode(code, 7, kFnAddr, &a));
	CHECK(a == below);
}

TEST(hvdecode_extreme_displacements) {
	uint8_t code[12];
	uint64_t a = 0;
	makeFrame(code, kFnAddr, kFnAddr + 10 + 0x7fffffffull);
	CHECK(decode(code, 12, kFnAddr, &a));
	CHECK(a == kFnAddr + 10 + 0x7fffffffull);
	makeFrame(code, kFnAddr, kFnAddr + 10 - 0x80000000ull);
	CHECK(decode(code, 12, kFnAddr, &a));
	CHECK(a == kFnAddr + 10 - 0x80000000ull);
}

TEST(hvdecode_every_single_byte_change_of_the_frame_form_refused) {
	static const uint8_t kFlips[3] = {0x01, 0x80, 0xff};
	uint8_t code[12];
	for (uint32_t i = 0; i < 12; i++) {
		if (i >= 6 && i < 10)
			continue;   // the disp32
		for (uint8_t f : kFlips) {
			makeFrame(code, kFnAddr, kVarAddr);
			code[i] = static_cast<uint8_t>(code[i] ^ f);
			uint64_t a = 1;
			CHECK(!decode(code, 12, kFnAddr, &a));
			CHECK(a == 0);
		}
	}
}

TEST(hvdecode_every_single_byte_change_of_the_frameless_form_refused) {
	static const uint8_t kFlips[3] = {0x01, 0x80, 0xff};
	uint8_t code[12];
	for (uint32_t i = 0; i < 7; i++) {
		if (i >= 2 && i < 6)
			continue;
		for (uint8_t f : kFlips) {
			std::memset(code, 0xcc, sizeof code);
			makeFrameless(code, kFnAddr, kVarAddr);
			code[i] = static_cast<uint8_t>(code[i] ^ f);
			uint64_t a = 1;
			CHECK(!decode(code, 12, kFnAddr, &a));
			CHECK(a == 0);
		}
	}
}

TEST(hvdecode_truncated_input_refused) {
	uint8_t code[12];
	uint64_t a = 1;
	makeFrame(code, kFnAddr, kVarAddr);
	CHECK(!decode(code, 11, kFnAddr, &a));
	CHECK(a == 0);
	CHECK(!decode(code, 0, kFnAddr, &a));
	makeFrameless(code, kFnAddr, kVarAddr);
	a = 1;
	CHECK(!decode(code, 6, kFnAddr, &a));
	CHECK(a == 0);
	a = 1;
	CHECK(!decode(nullptr, 12, kFnAddr, &a));
	CHECK(a == 0);
}

TEST(hvdecode_near_misses_one_byte_short_refused) {
	uint8_t code[12];
	uint64_t a = 1;
	// The frame form without its pop rbp: push; mov rbp,rsp; mov eax,[rip+d]; ret; int3.
	makeFrame(code, kFnAddr, kVarAddr);
	code[10] = 0xc3;
	code[11] = 0xcc;
	CHECK(!decode(code, 12, kFnAddr, &a));
	CHECK(a == 0);
	// The frameless form without its ret.
	std::memset(code, 0xcc, sizeof code);
	makeFrameless(code, kFnAddr, kVarAddr);
	code[6] = 0xcc;
	a = 1;
	CHECK(!decode(code, 12, kFnAddr, &a));
	CHECK(a == 0);
}

TEST(hvdecode_t16a_changed_shape_refuses_the_release_bytes) {
	uint8_t expected[12];
	std::memcpy(expected, kHvSupportFrameBytes, sizeof expected);
	expected[3] = 0xe4;   // one byte of the frame form changed, as a new macOS build would present
	const HvSupportShapes changed = {{expected, 12, 6}, kHvSupportShapes.frameless};
	uint8_t code[12];
	makeFrame(code, kFnAddr, kVarAddr);
	uint64_t a = 1;
	CHECK(!hvDecodeSupportAddress(code, 12, kFnAddr, changed, &a));
	CHECK(a == 0);
}

// ---- The witnesses ------------------------------------------------------------------------------------------------

TEST(hvwitness_agree) {
	CHECK(hvCheckWitnesses({0, true, sizeof(int32_t), 0}, 0) == HvWitnessVerdict::Agree);
	CHECK(hvCheckWitnesses({1, true, sizeof(int32_t), 1}, 1) == HvWitnessVerdict::Agree);
}

TEST(hvwitness_each_disagreement) {
	CHECK(hvCheckWitnesses({1, true, 4, 0}, 0) == HvWitnessVerdict::GetSupportValue);
	CHECK(hvCheckWitnesses({0, false, 4, 0}, 0) == HvWitnessVerdict::SysctlError);
	CHECK(hvCheckWitnesses({0, true, 8, 0}, 0) == HvWitnessVerdict::SysctlLength);
	CHECK(hvCheckWitnesses({0, true, 0, 0}, 0) == HvWitnessVerdict::SysctlLength);
	CHECK(hvCheckWitnesses({1, true, 4, 0}, 1) == HvWitnessVerdict::SysctlValue);
	CHECK(hvCheckWitnesses({0x5a5a, true, 4, 0x5a5a}, 0) == HvWitnessVerdict::GetSupportValue);
	// The first failure in the declared order.
	CHECK(hvCheckWitnesses({2, false, 8, 3}, 1) == HvWitnessVerdict::GetSupportValue);
	CHECK(hvCheckWitnesses({1, false, 8, 3}, 1) == HvWitnessVerdict::SysctlError);
}

// ---- The publish --------------------------------------------------------------------------------------------------

TEST(hvpublish_success) {
	reset(g);
	const HvPublishResult r = publish();
	CHECK(r.published);
	CHECK(r.ordered);
	CHECK(r.reason == HvPublishReason::None);
	CHECK(r.address == kVarAddr);
	CHECK(r.publishTime == kNow);
	CHECK_EQ(g.var, 1);
	CHECK_EQ(g.stores, 1);
	CHECK(g.storeAddr[0] == kVarAddr && g.storeValue[0] == 1);
	CHECK_EQ(faultCount(g), 0);
	CHECK_EQ(g.publishedInfos, 1);
	CHECK_EQ(g.rootCalls, 2);
	CHECK_EQ(g.putCalls, 0);
}

TEST(hvpublish_step_order) {
	reset(g);
	(void)publish();
	// decode -> bounds -> step 1 -> step 2 (both witnesses) -> store -> step 4 (both) -> step 5.
	static const Call kOrder[] = {PubAddress, PubCode, PubSection, PubRoot, PubGetSupport, PubSysctl,
	                              PubStore, PubGetSupport, PubSysctl, PubRoot};
	constexpr int kN = static_cast<int>(sizeof kOrder / sizeof kOrder[0]);
	CHECK_EQ(g.seqLen, kN);
	bool same = g.seqLen == kN;
	for (int i = 0; same && i < kN; i++)
		same = g.seq[i] == kOrder[i];
	CHECK(same);
}

TEST(hvpublish_unslid_header) {
	reset(g);
	const uint64_t slide = 0x1000000;
	g.header = kTextVmaddr + slide;
	g.sectAddr = kCommonStart - slide;   // the header's own (unslid) section address
	const HvPublishResult r = publish();
	CHECK(r.published && r.reason == HvPublishReason::None);
	CHECK_EQ(g.var, 1);
}

TEST(hvpublish_shape_refused) {
	reset(g);
	g.code[0] = 0x90;
	const HvPublishResult r = publish();
	checkRefused(r, HvPublishReason::Shape);
	CHECK(r.address == 0);
	CHECK_EQ(g.calls[PubSection] + g.calls[PubRoot] + g.calls[PubGetSupport] + g.calls[PubSysctl], 0);
}

TEST(hvpublish_unreadable_code_is_a_shape_refusal) {
	reset(g);
	g.codeReadable = false;
	checkRefused(publish(), HvPublishReason::Shape);
	CHECK_EQ(g.calls[PubRoot], 0);
}

TEST(hvpublish_section_not_found) {
	reset(g);
	g.sectionFound = false;
	checkRefused(publish(), HvPublishReason::Bounds);
	CHECK_EQ(g.calls[PubRoot] + g.calls[PubGetSupport] + g.calls[PubSysctl], 0);
}

TEST(hvpublish_section_under_4_bytes) {
	reset(g);
	retarget(g, kCommonStart);
	g.sectSize = 3;
	checkRefused(publish(), HvPublishReason::Bounds);
}

TEST(hvpublish_header_below_text) {
	reset(g);
	g.header = kTextVmaddr - 0x1000;
	checkRefused(publish(), HvPublishReason::Bounds);
}

TEST(hvpublish_section_edges) {
	const uint64_t end = kCommonStart + kCommonSize;
	struct Case { uint64_t addr; bool inside; };
	static const Case kCases[] = {
		{kCommonStart, true}, {end - 4, true},
		{kCommonStart - 4, false}, {kCommonStart - 1, false}, {end, false}, {end - 3, false},
	};
	for (const Case &k : kCases) {
		reset(g);
		retarget(g, k.addr);
		const HvPublishResult r = publish();
		if (k.inside) {
			CHECK(r.published && r.reason == HvPublishReason::None);
			CHECK_EQ(g.var, 1);
		} else {
			checkRefused(r, HvPublishReason::Bounds);
		}
	}
}

TEST(hvpublish_misaligned_address) {
	reset(g);
	retarget(g, kCommonStart + 0x102);
	checkRefused(publish(), HvPublishReason::Bounds);
}

TEST(hvpublish_t16b_data_section_instead_of_common) {
	reset(g);
	// The T16 (b) build checks against __DATA,__data, which doesn't hold the variable.
	g.sectAddr = 0xffffff8000a00000ull;
	g.sectSize = 0x80000;
	checkRefused(publish(), HvPublishReason::Bounds);
}

TEST(hvpublish_t16c_root_mounted_at_step_1) {
	reset(g);
	g.roots[0] = kVnode;
	g.roots[1] = kVnode;
	checkRefused(publish(), HvPublishReason::RootMounted);
	CHECK_EQ(g.putCalls, 1);
	CHECK(g.lastPut == kVnode);
	CHECK_EQ(g.rootCalls, 1);
	CHECK_EQ(g.calls[PubGetSupport] + g.calls[PubSysctl], 0);
}

TEST(hvpublish_initial_value_through_either_reader) {
	// Both read 1.
	reset(g);
	g.var = 1;
	HvPublishResult r = publish();
	CHECK(!r.published && r.reason == HvPublishReason::InitialValue);
	CHECK_EQ(g.stores, 0);
	CHECK_EQ(faultCount(g), 1);
	// hv_get_support reads 1, the OID 0.
	reset(g);
	g.getSupportScripted = 1;
	g.getSupportScript[0] = 1;
	checkRefused(publish(), HvPublishReason::InitialValue);
	// hv_get_support reads 0, the OID an arbitrary value.
	reset(g);
	g.oidAddr = kVarAddr + 4;
	g.other = 0x12345;
	checkRefused(publish(), HvPublishReason::InitialValue);
	// An arbitrary value through hv_get_support.
	reset(g);
	g.getSupportScripted = 1;
	g.getSupportScript[0] = -7;
	checkRefused(publish(), HvPublishReason::InitialValue);
}

TEST(hvpublish_initial_sysctl_failure_or_wrong_length) {
	reset(g);
	g.sysctlOk[0] = false;
	checkRefused(publish(), HvPublishReason::InitialValue);
	reset(g);
	g.sysctlLen[0] = 8;
	checkRefused(publish(), HvPublishReason::InitialValue);
}

TEST(hvpublish_readback_through_hv_get_support) {
	reset(g);
	g.getSupportScripted = 2;
	g.getSupportScript[0] = 0;
	g.getSupportScript[1] = 0;   // the store didn't land where hv_get_support reads
	checkReadBack(publish());
}

TEST(hvpublish_readback_through_the_oid) {
	reset(g);
	g.oidAddr = kVarAddr + 4;   // the OID reports another variable, still 0
	checkReadBack(publish());
}

TEST(hvpublish_readback_sysctl_failure) {
	reset(g);
	g.sysctlOk[1] = false;
	checkReadBack(publish());
	reset(g);
	g.sysctlLen[1] = 2;
	checkReadBack(publish());
}

TEST(hvpublish_step5_root_appears_is_not_a_refusal) {
	reset(g);
	g.roots[1] = kVnode;
	const HvPublishResult r = publish();
	CHECK(r.published);
	CHECK(!r.ordered);
	CHECK(r.reason == HvPublishReason::None);
	CHECK_EQ(g.var, 1);
	CHECK_EQ(g.stores, 1);
	CHECK_EQ(faultCount(g), 1);
	CHECK(g.lastFault.event == HvLogEvent::NotOrdered);
	CHECK_EQ(g.putCalls, 1);
	CHECK(g.lastPut == kVnode);
}

TEST(hvpublish_reason_strings) {
	static const char *const kNames[kHvPublishReasonCount] = {
		"none", "shape", "bounds", "initial-value", "root-mounted", "read-back",
	};
	for (uint32_t i = 0; i < kHvPublishReasonCount; i++) {
		const char *s = hvPublishReasonString(static_cast<HvPublishReason>(i));
		CHECK(s != nullptr && std::strcmp(s, kNames[i]) == 0);
	}
}
