// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H1 (the _CST parser) and the CPU-capability drops of H5 (ADR-0002 §5.2 step 4, §5.3 steps 7-9).

#include <cstring>

#include "check.h"
#include "../../src/model/CStateTable.h"

using namespace RyzentoshCPUModel;

namespace {
constexpr uint8_t kFfh = 0x7F;
constexpr uint8_t kSysIo = 0x01;
constexpr uint32_t kRegLen = 17;   // the 15-byte Generic Register descriptor plus the 2-byte End Tag
constexpr uint32_t kFixtureEntries = 12;

// A _CST package as the kext adapter would build it from the evaluated object. Global storage, so the test frames
// stay small; each test starts with fxReset().
struct CstFixture {
	uint8_t regs[kFixtureEntries][kRegLen];
	AcpiObject fields[kFixtureEntries][5];   // 5 slots, so a test can give an entry a fifth element
	AcpiObject elems[kFixtureEntries + 1];
	AcpiObject top;
	uint32_t entries;
};
CstFixture fx;

void fxReset() { std::memset(&fx, 0, sizeof fx); }

void setReg(uint8_t *r, uint8_t space, uint8_t width, uint8_t offset, uint8_t access, uint64_t address) {
	r[0] = 0x82;
	r[1] = 0x0C;
	r[2] = 0x00;
	r[3] = space;
	r[4] = width;
	r[5] = offset;
	r[6] = access;
	for (uint32_t i = 0; i < 8; i++)
		r[7 + i] = static_cast<uint8_t>(address >> (8 * i));
	r[15] = 0x79;   // End Tag
	r[16] = 0x00;
}

uint32_t fxAdd(uint8_t space, uint8_t width, uint8_t offset, uint8_t access, uint64_t address, uint64_t type,
               uint64_t latencyUs, uint64_t powerMw = 0) {
	uint32_t i = fx.entries++;
	setReg(fx.regs[i], space, width, offset, access, address);
	fx.fields[i][0] = acpiBuffer(fx.regs[i], kRegLen);
	fx.fields[i][1] = acpiInteger(type);
	fx.fields[i][2] = acpiInteger(latencyUs);
	fx.fields[i][3] = acpiInteger(powerMw);
	fx.fields[i][4] = acpiInteger(0);
	fx.elems[i + 1] = acpiPackage(fx.fields[i], 4);
	return i;
}

const AcpiObject &fxBuild() {
	fx.elems[0] = acpiInteger(fx.entries);
	fx.top = acpiPackage(fx.elems, fx.entries + 1);
	return fx.top;
}

// BIOS 4005 (ADR-0002 §3.7). §3.7 doesn't give C1's access size or C3's width and access size; the parser reads
// neither, so the values below are placeholders.
uint32_t addC1Ffh(uint64_t hint = 0) { return fxAdd(kFfh, 2, 2, 0, hint, 1, 1); }
uint32_t addC2Port() { return fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 18); }
uint32_t addC3Port() { return fxAdd(kSysIo, 8, 0, 1, 0x415, 3, 350); }
const AcpiObject &benchCst() {
	fxReset();
	addC1Ffh();
	addC2Port();
	addC3Port();
	return fxBuild();
}

constexpr CpuIdleCaps kBenchCaps {true, true, true, true, 0x11};

// One entry of an otherwise valid one-entry _CST; returns its verdict and whether a state was kept.
CstVerdict onlyVerdict(CStateTable &t) {
	CstReport r;
	CHECK(parseCst(fxBuild(), t, r));
	CHECK_EQ(r.entriesSeen, fx.entries);
	return r.verdicts[0];
}
} // namespace

TEST(cst_bench_fixture) {
	CStateTable t;
	CstReport r;
	CHECK(parseCst(benchCst(), t, r));
	CHECK(r.status == CstStatus::Ok);
	CHECK_EQ(r.declaredCount, 3u);
	CHECK_EQ(r.entriesSeen, 3u);
	CHECK_EQ(r.kept, 3u);
	CHECK_EQ(t.count, 3u);
	CHECK_EQ(t.states[0].acpiType, 1);
	CHECK(t.states[0].method == CStateMethod::Mwait);
	CHECK_EQ(t.states[0].address, 0u);
	CHECK_EQ(t.states[0].latencyUs, 1u);
	CHECK_EQ(t.states[1].acpiType, 2);
	CHECK(t.states[1].method == CStateMethod::Port);
	CHECK_EQ(t.states[1].address, 0x414u);
	CHECK_EQ(t.states[1].latencyUs, 18u);
	CHECK_EQ(t.states[2].acpiType, 3);
	CHECK(t.states[2].method == CStateMethod::Port);
	CHECK_EQ(t.states[2].address, 0x415u);
	CHECK_EQ(t.states[2].latencyUs, 350u);
	for (uint32_t i = 0; i < 3; i++) {
		CHECK_EQ(t.states[i].powerMw, 0u);
		CHECK(r.verdicts[i] == CstVerdict::Kept);
	}
	CHECK_EQ(r.verdictCount[static_cast<uint32_t>(CstVerdict::Kept)], 3u);
}

TEST(cst_package_level_invalid) {
	CStateTable t;
	CstReport r;
	// Count 0, no entries.
	fxReset();
	CHECK(!parseCst(fxBuild(), t, r));
	CHECK(r.status == CstStatus::BadCount);
	CHECK_EQ(t.count, 0u);
	// Count 0 with one entry.
	fxReset();
	addC2Port();
	fxBuild();
	fx.elems[0].integer = 0;
	CHECK(!parseCst(fx.top, t, r));
	CHECK(r.status == CstStatus::BadCount);
	CHECK_EQ(t.count, 0u);
	// Count != elements - 1, both ways.
	fxReset();
	addC1Ffh();
	addC2Port();
	fxBuild();
	fx.elems[0].integer = 3;
	CHECK(!parseCst(fx.top, t, r));
	CHECK(r.status == CstStatus::CountMismatch);
	CHECK_EQ(r.declaredCount, 3u);
	CHECK_EQ(r.entriesSeen, 0u);
	fx.elems[0].integer = 1;
	CHECK(!parseCst(fx.top, t, r));
	CHECK(r.status == CstStatus::CountMismatch);
	CHECK_EQ(t.count, 0u);
	// A count beyond 32 bits isn't truncated into a match.
	fx.elems[0].integer = (1ULL << 32) | 2;
	CHECK(!parseCst(fx.top, t, r));
	CHECK(r.status == CstStatus::CountMismatch);
}

TEST(cst_top_level_shape) {
	CStateTable t;
	CstReport r;
	benchCst();
	fx.top.kind = AcpiKind::Buffer;
	CHECK(!parseCst(fx.top, t, r));
	CHECK(r.status == CstStatus::NotPackage);
	CHECK_EQ(t.count, 0u);
	// An empty package has no count.
	CHECK(!parseCst(acpiPackage(nullptr, 0), t, r));
	CHECK(r.status == CstStatus::NotPackage);
	// A package claiming elements without storage.
	CHECK(!parseCst(acpiPackage(nullptr, 4), t, r));
	CHECK(r.status == CstStatus::NotPackage);
	// Element 0 isn't an Integer.
	benchCst();
	fx.elems[0].kind = AcpiKind::String;
	CHECK(!parseCst(fx.top, t, r));
	CHECK(r.status == CstStatus::BadCount);
}

TEST(cst_entry_shape) {
	CStateTable t;
	// Not a Package.
	fxReset();
	addC2Port();
	addC3Port();
	fxBuild();
	fx.elems[1] = acpiInteger(7);
	CstReport r;
	CHECK(parseCst(fx.top, t, r));
	CHECK(r.verdicts[0] == CstVerdict::BadShape);
	CHECK(r.verdicts[1] == CstVerdict::Kept);
	CHECK_EQ(t.count, 1u);
	CHECK_EQ(t.states[0].address, 0x415u);
	// 3 and 5 elements.
	fxReset();
	addC2Port();
	fxBuild();
	fx.elems[1].count = 3;
	CHECK(onlyVerdict(t) == CstVerdict::BadShape);
	CHECK_EQ(t.count, 0u);
	fx.elems[1].count = 5;
	CHECK(onlyVerdict(t) == CstVerdict::BadShape);
	// A package entry with no element storage.
	fx.elems[1].count = 4;
	fx.elems[1].elements = nullptr;
	CHECK(onlyVerdict(t) == CstVerdict::BadShape);
	// Wrong element kinds, one at a time.
	const AcpiKind wrong[4] = {AcpiKind::Integer, AcpiKind::Buffer, AcpiKind::String, AcpiKind::Package};
	for (uint32_t k = 0; k < 4; k++) {
		fxReset();
		addC2Port();
		fx.fields[0][k].kind = wrong[k];
		CHECK(onlyVerdict(t) == CstVerdict::BadShape);
		CHECK_EQ(t.count, 0u);
	}
	// Latency or power beyond 32 bits.
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 1ULL << 32);
	CHECK(onlyVerdict(t) == CstVerdict::BadShape);
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 18, 1ULL << 32);
	CHECK(onlyVerdict(t) == CstVerdict::BadShape);
	// The largest 32-bit values are fine.
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 0xFFFFFFFFu, 0xFFFFFFFFu);
	CHECK(onlyVerdict(t) == CstVerdict::Kept);
	CHECK_EQ(t.states[0].latencyUs, 0xFFFFFFFFu);
	CHECK_EQ(t.states[0].powerMw, 0xFFFFFFFFu);
}

TEST(cst_register_descriptor) {
	CStateTable t;
	// Short buffer: 14 bytes can't hold the 64-bit address.
	fxReset();
	addC2Port();
	fx.fields[0][0].length = 14;
	CHECK(onlyVerdict(t) == CstVerdict::BadRegister);
	// Exactly 15 bytes (no End Tag) is enough.
	fx.fields[0][0].length = 15;
	CHECK(onlyVerdict(t) == CstVerdict::Kept);
	// A buffer kind with no bytes.
	fx.fields[0][0].bytes = nullptr;
	CHECK(onlyVerdict(t) == CstVerdict::BadRegister);
	// Not a Generic Register descriptor.
	fxReset();
	addC2Port();
	fx.regs[0][0] = 0x86;
	CHECK(onlyVerdict(t) == CstVerdict::BadRegister);
	// Descriptor length below 12.
	fxReset();
	addC2Port();
	fx.regs[0][1] = 0x0B;
	CHECK(onlyVerdict(t) == CstVerdict::BadRegister);
	// The length is 16-bit little-endian: 0x010B is >= 12.
	fx.regs[0][2] = 0x01;
	CHECK(onlyVerdict(t) == CstVerdict::Kept);
}

TEST(cst_type_range) {
	CStateTable t;
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 0, 18);
	CHECK(onlyVerdict(t) == CstVerdict::BadType);
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 4, 18);
	CHECK(onlyVerdict(t) == CstVerdict::BadType);
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, (1ULL << 32) | 2, 18);
	CHECK(onlyVerdict(t) == CstVerdict::BadType);
	CHECK_EQ(t.count, 0u);
}

TEST(cst_spaces) {
	CStateTable t;
	// SystemMemory, PCI config, FFH-like but wrong id.
	const uint8_t spaces[3] = {0x00, 0x02, 0x7E};
	for (uint32_t k = 0; k < 3; k++) {
		fxReset();
		fxAdd(spaces[k], 8, 0, 1, 0x414, 2, 18);
		CHECK(onlyVerdict(t) == CstVerdict::UnknownSpace);
		CHECK_EQ(t.count, 0u);
	}
}

TEST(cst_ffh_classes) {
	CStateTable t;
	// C1 with FFH class 1 (bit offset 1): HALT. The address is meaningless for HALT and isn't kept.
	fxReset();
	fxAdd(kFfh, 2, 1, 0, 0x20, 1, 1);
	CHECK(onlyVerdict(t) == CstVerdict::Kept);
	CHECK_EQ(t.count, 1u);
	CHECK(t.states[0].method == CStateMethod::Halt);
	CHECK_EQ(t.states[0].address, 0u);
	// C2 and C3 with a class other than 2: dropped.
	fxReset();
	fxAdd(kFfh, 2, 1, 0, 0x10, 2, 18);
	CHECK(onlyVerdict(t) == CstVerdict::UnsupportedFfhClass);
	CHECK_EQ(t.count, 0u);
	fxReset();
	fxAdd(kFfh, 2, 0, 0, 0x20, 3, 350);
	CHECK(onlyVerdict(t) == CstVerdict::UnsupportedFfhClass);
	// The vendor code in bit width isn't checked: Intel's 1 works as AMD's 2.
	fxReset();
	fxAdd(kFfh, 1, 2, 0, 0x10, 2, 18);
	CHECK(onlyVerdict(t) == CstVerdict::Kept);
	CHECK(t.states[0].method == CStateMethod::Mwait);
	CHECK_EQ(t.states[0].address, 0x10u);
}

TEST(cst_ports) {
	CStateTable t;
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0, 2, 18);
	CHECK(onlyVerdict(t) == CstVerdict::BadPort);
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x10000, 2, 18);
	CHECK(onlyVerdict(t) == CstVerdict::BadPort);
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0xFFFF, 2, 18);
	CHECK(onlyVerdict(t) == CstVerdict::Kept);
	CHECK_EQ(t.states[0].address, 0xFFFFu);
}

TEST(cst_duplicates) {
	CStateTable t;
	CstReport r;
	// The same port and type twice: the first is kept, even with another latency.
	fxReset();
	addC2Port();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 5);
	addC3Port();
	CHECK(parseCst(fxBuild(), t, r));
	CHECK(r.verdicts[0] == CstVerdict::Kept);
	CHECK(r.verdicts[1] == CstVerdict::Duplicate);
	CHECK(r.verdicts[2] == CstVerdict::Kept);
	CHECK_EQ(t.count, 2u);
	CHECK_EQ(t.states[0].latencyUs, 18u);
	// Same port, other type: not a duplicate.
	fxReset();
	addC2Port();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 3, 350);
	CHECK(parseCst(fxBuild(), t, r));
	CHECK_EQ(t.count, 2u);
	// Two HALT C1s from different FFH classes or addresses are the same state.
	fxReset();
	fxAdd(kFfh, 2, 1, 0, 0x00, 1, 1);
	fxAdd(kFfh, 2, 0, 0, 0x30, 1, 2);
	CHECK(parseCst(fxBuild(), t, r));
	CHECK(r.verdicts[1] == CstVerdict::Duplicate);
	CHECK_EQ(t.count, 1u);
	// An MWAIT C1 and a HALT C1 differ in method.
	fxReset();
	addC1Ffh();
	fxAdd(kFfh, 2, 1, 0, 0x00, 1, 1);
	CHECK(parseCst(fxBuild(), t, r));
	CHECK_EQ(t.count, 2u);
}

TEST(cst_too_many) {
	CStateTable t;
	CstReport r;
	fxReset();
	for (uint32_t i = 0; i < 10; i++)
		fxAdd(kSysIo, 8, 0, 1, 0x414 + i, 2, 10 + i);
	// A duplicate after the table is full is still a Duplicate.
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 10);
	CHECK(parseCst(fxBuild(), t, r));
	CHECK_EQ(r.entriesSeen, 11u);
	CHECK_EQ(t.count, kMaxCStates);
	CHECK_EQ(r.kept, kMaxCStates);
	CHECK(r.verdicts[7] == CstVerdict::Kept);
	CHECK(r.verdicts[8] == CstVerdict::TooMany);
	CHECK(r.verdicts[9] == CstVerdict::TooMany);
	CHECK(r.verdicts[10] == CstVerdict::Duplicate);
	CHECK_EQ(r.verdictCount[static_cast<uint32_t>(CstVerdict::TooMany)], 2u);
	CHECK_EQ(t.states[7].address, 0x41Bu);
}

TEST(cst_report_beyond_first_entries) {
	// More entries than the report keeps verdicts for: the counters still cover every entry.
	static AcpiObject elems[kCstReportEntries + 5];
	elems[0] = acpiInteger(kCstReportEntries + 4);
	for (uint32_t i = 1; i < kCstReportEntries + 5; i++)
		elems[i] = acpiInteger(i);   // every entry has the wrong shape
	CStateTable t;
	CstReport r;
	CHECK(parseCst(acpiPackage(elems, kCstReportEntries + 5), t, r));
	CHECK_EQ(r.entriesSeen, kCstReportEntries + 4);
	CHECK_EQ(r.verdictCount[static_cast<uint32_t>(CstVerdict::BadShape)], kCstReportEntries + 4);
	CHECK_EQ(t.count, 0u);
}

TEST(cst_sorted_by_latency) {
	CStateTable t;
	CstReport r;
	fxReset();
	addC3Port();
	addC1Ffh();
	addC2Port();
	fxAdd(kSysIo, 8, 0, 1, 0x416, 2, 18);   // same latency as C2, after it in the input
	CHECK(parseCst(fxBuild(), t, r));
	CHECK_EQ(t.count, 4u);
	CHECK_EQ(t.states[0].latencyUs, 1u);
	CHECK_EQ(t.states[1].address, 0x414u);   // stable: input order among equal latencies
	CHECK_EQ(t.states[2].address, 0x416u);
	CHECK_EQ(t.states[3].latencyUs, 350u);
	// The verdicts stay in input order.
	CHECK(r.verdicts[0] == CstVerdict::Kept);
}

TEST(drop_no_arat) {
	CStateTable t;
	CstReport r;
	CHECK(parseCst(benchCst(), t, r));
	CpuIdleCaps caps = kBenchCaps;
	caps.arat = false;
	DropReport d;
	applyCpuIdleCaps(t, caps, d);
	CHECK_EQ(t.count, 1u);
	CHECK_EQ(t.states[0].acpiType, 1);
	CHECK(t.states[0].method == CStateMethod::Mwait);
	CHECK_EQ(d.noArat, 2u);
	CHECK(!hasDeepState(t));
}

TEST(drop_bench_caps_keep_all) {
	CStateTable t;
	CstReport r;
	CHECK(parseCst(benchCst(), t, r));
	DropReport d;
	applyCpuIdleCaps(t, kBenchCaps, d);
	CHECK_EQ(t.count, 3u);
	CHECK(t.states[0].method == CStateMethod::Mwait);   // leaf 5 EDX 0x11: hint 0 is usable
	CHECK_EQ(d.noArat + d.mwaitToHalt + d.mwaitDropped + d.duplicates, 0u);
	CHECK(hasDeepState(t));
}

TEST(drop_mwait_unusable) {
	CpuIdleCaps cases[4] = {kBenchCaps, kBenchCaps, kBenchCaps, kBenchCaps};
	cases[0].monitor = false;
	cases[1].mwaitEmx = false;
	cases[2].mwaitIbe = false;
	cases[3].leaf5Edx = 0x01;   // C0 sub-states only: the C1 nibble is 0
	for (uint32_t k = 0; k < 4; k++) {
		fxReset();
		addC1Ffh(0x00);
		fxAdd(kFfh, 2, 2, 0, 0x10, 2, 18);   // an MWAIT C2
		addC3Port();
		CStateTable t;
		CstReport r;
		CHECK(parseCst(fxBuild(), t, r));
		CHECK_EQ(t.count, 3u);
		DropReport d;
		applyCpuIdleCaps(t, cases[k], d);
		CHECK_EQ(t.count, 2u);
		CHECK_EQ(t.states[0].acpiType, 1);
		CHECK(t.states[0].method == CStateMethod::Halt);
		CHECK_EQ(t.states[0].address, 0u);
		CHECK_EQ(t.states[1].acpiType, 3);
		CHECK(t.states[1].method == CStateMethod::Port);
		CHECK_EQ(d.mwaitToHalt, 1u);
		CHECK_EQ(d.mwaitDropped, 1u);
		CHECK(hasDeepState(t));
	}
}

TEST(drop_mwait_per_hint) {
	// With the bench caps, hint 0 (C1) is usable, hint 0x10 (C2) isn't: EDX 0x11 has no C2 sub-state.
	fxReset();
	addC1Ffh(0x00);
	fxAdd(kFfh, 2, 2, 0, 0x10, 2, 18);
	CStateTable t;
	CstReport r;
	CHECK(parseCst(fxBuild(), t, r));
	DropReport d;
	applyCpuIdleCaps(t, kBenchCaps, d);
	CHECK_EQ(t.count, 1u);
	CHECK(t.states[0].method == CStateMethod::Mwait);
	CHECK_EQ(d.mwaitDropped, 1u);
	CHECK(!hasDeepState(t));
	// With a C2 sub-state advertised, both stay.
	CHECK(parseCst(fx.top, t, r));
	CpuIdleCaps caps = kBenchCaps;
	caps.leaf5Edx = 0x111;
	applyCpuIdleCaps(t, caps, d);
	CHECK_EQ(t.count, 2u);
	CHECK(hasDeepState(t));
}

TEST(mwait_hint_rule) {
	CHECK(mwaitHintUsable(kBenchCaps, 0x00));
	CHECK(mwaitHintUsable(kBenchCaps, 0x01));    // the sub-state bits don't select the nibble
	CHECK(!mwaitHintUsable(kBenchCaps, 0x10));
	CHECK(!mwaitHintUsable(kBenchCaps, 0x20));
	CHECK(mwaitHintUsable(kBenchCaps, 0xF0));    // C-state field 0xF is C0: index 16 & 0xF = 0, EDX nibble 0
	CpuIdleCaps caps = kBenchCaps;
	caps.leaf5Edx = 0x30000000;                  // only C6 (hint 0x60) has sub-states
	CHECK(mwaitHintUsable(caps, 0x60));
	CHECK(!mwaitHintUsable(caps, 0x00));
	// A hint that doesn't fit MWAIT's 32-bit EAX isn't usable.
	CHECK(!mwaitHintUsable(kBenchCaps, 1ULL << 32));
}

TEST(drop_halt_collision_after_fallback) {
	// An MWAIT C1 that falls back to HALT next to a HALT C1 from _CST: one HALT C1 stays, the first by latency.
	fxReset();
	addC1Ffh(0x00);
	fxAdd(kFfh, 2, 1, 0, 0x00, 1, 2);
	addC2Port();
	CStateTable t;
	CstReport r;
	CHECK(parseCst(fxBuild(), t, r));
	CHECK_EQ(t.count, 3u);
	CpuIdleCaps caps = kBenchCaps;
	caps.monitor = false;
	DropReport d;
	applyCpuIdleCaps(t, caps, d);
	CHECK_EQ(t.count, 2u);
	CHECK(t.states[0].method == CStateMethod::Halt);
	CHECK_EQ(t.states[0].latencyUs, 1u);
	CHECK_EQ(t.states[1].acpiType, 2);
	CHECK_EQ(d.mwaitToHalt, 1u);
	CHECK_EQ(d.duplicates, 1u);
}

TEST(has_deep_state) {
	CStateTable t;
	t.count = 0;
	CHECK(!hasDeepState(t));
	CstReport r;
	CHECK(parseCst(benchCst(), t, r));
	CHECK(hasDeepState(t));
	fxReset();
	addC1Ffh();
	CHECK(parseCst(fxBuild(), t, r));
	CHECK(!hasDeepState(t));
	fxReset();
	addC3Port();
	CHECK(parseCst(fxBuild(), t, r));
	CHECK(hasDeepState(t));
}

// ---- State 0 is type 1 after the drops (ADR-0002 §5.5 "C1 is always allowed", §12 item 31) ----------------------

namespace {
// Parse, apply the bench caps, then the C1 rule, as the gate does.
void parseDropAndFix(CStateTable &t, DropReport &d, const CpuIdleCaps &caps = kBenchCaps) {
	CstReport r;
	CHECK(parseCst(fxBuild(), t, r));
	applyCpuIdleCaps(t, caps, d);
	ensureHaltC1(t, d);
}

void checkInsertedHaltC1(const CStateTable &t) {
	CHECK_EQ(t.states[0].acpiType, 1);
	CHECK(t.states[0].method == CStateMethod::Halt);
	CHECK_EQ(t.states[0].address, 0u);
	CHECK_EQ(t.states[0].latencyUs, 0u);
	CHECK_EQ(t.states[0].powerMw, 0u);
}
} // namespace

TEST(c1_inserted_when_cst_has_none) {
	fxReset();
	addC2Port();
	addC3Port();
	CStateTable t;
	DropReport d;
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, 3u);
	checkInsertedHaltC1(t);
	CHECK(t.states[1].acpiType == 2 && t.states[1].address == 0x414);
	CHECK(t.states[2].acpiType == 3 && t.states[2].address == 0x415);
	CHECK_EQ(d.haltC1Inserted, 1u);
	CHECK_EQ(d.droppedForC1, 0u);
	CHECK_EQ(d.duplicates, 0u);
	CHECK(hasDeepState(t));
	// A C3-only _CST: the same, C1 then C3.
	fxReset();
	addC3Port();
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, 2u);
	checkInsertedHaltC1(t);
	CHECK_EQ(t.states[1].acpiType, 3);
}

TEST(c1_inserted_when_c1_dropped_by_parser) {
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0, 1, 1);   // a SystemIO C1 at port 0: BadPort
	addC2Port();
	addC3Port();
	CStateTable t;
	CstReport r;
	CHECK(parseCst(fxBuild(), t, r));
	CHECK(r.verdicts[0] == CstVerdict::BadPort);
	CHECK_EQ(t.count, 2u);
	CHECK_EQ(t.states[0].acpiType, 2);   // what the fix is for
	DropReport d;
	applyCpuIdleCaps(t, kBenchCaps, d);
	ensureHaltC1(t, d);
	CHECK_EQ(t.count, 3u);
	checkInsertedHaltC1(t);
	CHECK_EQ(t.states[1].acpiType, 2);
	CHECK_EQ(t.states[2].acpiType, 3);
	CHECK_EQ(d.haltC1Inserted, 1u);
	// The same with a C1 in an address space B1 doesn't know (SystemMemory, 0).
	fxReset();
	fxAdd(0x00, 8, 0, 1, 0x1000, 1, 1);
	addC2Port();
	CHECK(parseCst(fxBuild(), t, r));
	CHECK(r.verdicts[0] == CstVerdict::UnknownSpace);
	applyCpuIdleCaps(t, kBenchCaps, d);
	ensureHaltC1(t, d);
	CHECK_EQ(t.count, 2u);
	checkInsertedHaltC1(t);
}

TEST(c1_kept_when_present) {
	// The bench: its C1 (FFH MWAIT hint 0) stays state 0, entered by HLT (revision 5, the owner's decision; ADR-0002
	// §12 item 36) with its parsed latency; nothing is inserted.
	CStateTable t;
	DropReport d;
	benchCst();
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, 3u);
	CHECK_EQ(t.states[0].acpiType, 1);
	CHECK(t.states[0].method == CStateMethod::Halt);
	CHECK_EQ(t.states[0].address, 0u);
	CHECK_EQ(t.states[0].latencyUs, 1u);
	CHECK(t.states[1].method == CStateMethod::Port && t.states[1].address == 0x414);
	CHECK(t.states[2].method == CStateMethod::Port && t.states[2].address == 0x415);
	CHECK_EQ(d.c1MwaitToHalt, 1u);
	CHECK_EQ(d.haltC1Inserted, 0u);
	CHECK_EQ(d.droppedForC1, 0u);
	// MWAIT unusable: the HALT fallback is the type-1 state 0, nothing is inserted.
	CpuIdleCaps caps = kBenchCaps;
	caps.monitor = false;
	benchCst();
	parseDropAndFix(t, d, caps);
	CHECK_EQ(t.count, 3u);
	CHECK(t.states[0].method == CStateMethod::Halt);
	CHECK_EQ(t.states[0].latencyUs, 1u);
	CHECK_EQ(d.haltC1Inserted, 0u);
	CHECK_EQ(d.c1MwaitToHalt, 0u);   // already HALT by the MWAIT drop (mwaitToHalt)
	CHECK_EQ(d.mwaitToHalt, 1u);
}

TEST(c1_inserted_into_full_table_drops_deepest) {
	fxReset();
	for (uint32_t i = 0; i < kMaxCStates; i++)
		fxAdd(kSysIo, 8, 0, 1, 0x410 + i, i < 4 ? 2 : 3, 10 * (i + 1));
	CStateTable t;
	DropReport d;
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, kMaxCStates);
	checkInsertedHaltC1(t);
	for (uint32_t i = 1; i < kMaxCStates; i++)
		CHECK_EQ(t.states[i].address, 0x410u + i - 1);   // the old 0..6, in order
	CHECK_EQ(t.states[kMaxCStates - 1].latencyUs, 70u);  // the deepest (0x417, 80 µs) went
	CHECK_EQ(d.haltC1Inserted, 1u);
	CHECK_EQ(d.droppedForC1, 1u);
}

TEST(c1_empty_table_stays_empty) {
	// No state left: the CPU keeps a NULL table and the kernel's hlt (§12 item 12); nothing is inserted.
	CStateTable t;
	t.count = 0;
	DropReport d {};
	ensureHaltC1(t, d);
	CHECK_EQ(t.count, 0u);
	CHECK_EQ(d.haltC1Inserted, 0u);
}

TEST(c1_later_halt_c1_is_a_duplicate) {
	// A firmware whose C2 is faster than its HALT C1: the inserted HALT C1 equals the later one, which goes.
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 0);
	fxAdd(kFfh, 2, 1, 0, 0x00, 1, 1);   // FFH class 1, type 1: HALT
	addC3Port();
	CStateTable t;
	DropReport d;
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, 3u);
	checkInsertedHaltC1(t);
	CHECK_EQ(t.states[1].acpiType, 2);
	CHECK_EQ(t.states[2].acpiType, 3);
	CHECK_EQ(d.haltC1Inserted, 1u);
	CHECK_EQ(d.duplicates, 1u);
	CHECK_EQ(d.droppedForC1, 0u);
}

TEST(c1_full_table_with_later_halt_c1_drops_the_duplicate_not_the_deepest) {
	// Eight states, none a C1 at index 0, the eighth a HALT C1 (latency 100 µs, after seven port states). The inserted
	// HALT C1 equals it, so the later one goes, the table is then 7 + 1 = 8, and no deepest state is dropped (§12 item
	// 31: "A later HALT C1 … is dropped as a duplicate. Otherwise a table already holding 8 states loses its deepest").
	fxReset();
	for (uint32_t i = 0; i < kMaxCStates - 1; i++)
		fxAdd(kSysIo, 8, 0, 1, 0x410 + i, i < 4 ? 2 : 3, 10 * (i + 1));
	fxAdd(kFfh, 2, 1, 0, 0x00, 1, 100);   // FFH class 1, type 1: HALT
	CStateTable t;
	DropReport d;
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, kMaxCStates);
	checkInsertedHaltC1(t);
	for (uint32_t i = 1; i < kMaxCStates; i++) {
		CHECK_EQ(t.states[i].address, 0x410u + i - 1);   // all seven port states kept, in order, deepest included
		CHECK(t.states[i].acpiType >= 2);
	}
	CHECK_EQ(t.states[kMaxCStates - 1].latencyUs, 70u);
	CHECK_EQ(d.haltC1Inserted, 1u);
	CHECK_EQ(d.duplicates, 1u);
	CHECK_EQ(d.droppedForC1, 0u);
}

TEST(c1_later_non_halt_c1_stays_after_the_inserted_one) {
	// [C2 0 µs, C1 by MWAIT 1 µs]: state 0 is a C2, so a HALT C1 goes in front. The MWAIT C1 is a different state
	// (method differs), so it stays: nothing is a duplicate. The result is [HALT C1 0, C2 0, MWAIT C1 1].
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x414, 2, 0);
	addC1Ffh();   // MWAIT, type 1, 1 µs
	CStateTable t;
	DropReport d;
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, 3u);
	checkInsertedHaltC1(t);
	CHECK(t.states[1].acpiType == 2 && t.states[1].address == 0x414 && t.states[1].latencyUs == 0);
	CHECK_EQ(t.states[2].acpiType, 1);
	CHECK(t.states[2].method == CStateMethod::Mwait);
	CHECK_EQ(t.states[2].latencyUs, 1u);
	CHECK_EQ(d.haltC1Inserted, 1u);
	CHECK_EQ(d.duplicates, 0u);
	CHECK_EQ(d.droppedForC1, 0u);
}

TEST(c1_mwait_state0_entered_by_halt) {
	// Revision 5 (ADR-0002 §12 item 36): a type-1 state 0 by FFH MWAIT is entered by HLT, latency and power as parsed.
	// MWAIT stays for deeper states, and a later HALT C1 from _CST is now its duplicate and goes.
	fxReset();
	addC1Ffh(0x00);                       // MWAIT C1, 1 µs
	fxAdd(kFfh, 2, 1, 0, 0x00, 1, 2);     // FFH class 1, type 1: HALT, 2 µs
	fxAdd(kFfh, 2, 2, 0, 0x10, 2, 18);    // MWAIT C2
	addC3Port();
	CpuIdleCaps caps = kBenchCaps;
	caps.leaf5Edx = 0x111;                // C1 and C2 sub-states: both hints usable
	CStateTable t;
	DropReport d;
	parseDropAndFix(t, d, caps);
	CHECK_EQ(t.count, 3u);
	CHECK_EQ(t.states[0].acpiType, 1);
	CHECK(t.states[0].method == CStateMethod::Halt);
	CHECK_EQ(t.states[0].address, 0u);
	CHECK_EQ(t.states[0].latencyUs, 1u);
	CHECK_EQ(t.states[1].acpiType, 2);
	CHECK(t.states[1].method == CStateMethod::Mwait);
	CHECK_EQ(t.states[1].address, 0x10u);
	CHECK_EQ(t.states[2].acpiType, 3);
	CHECK_EQ(d.duplicates, 1u);
	CHECK_EQ(d.c1MwaitToHalt, 1u);
	CHECK_EQ(d.haltC1Inserted, 0u);
	CHECK_EQ(d.mwaitToHalt, 0u);   // that counter stays "MWAIT unusable"
	// A SystemIO C1 is not MWAIT: it stays a port read.
	fxReset();
	fxAdd(kSysIo, 8, 0, 1, 0x413, 1, 1);
	addC3Port();
	parseDropAndFix(t, d);
	CHECK_EQ(t.count, 2u);
	CHECK(t.states[0].method == CStateMethod::Port);
	CHECK_EQ(t.states[0].address, 0x413u);
}
