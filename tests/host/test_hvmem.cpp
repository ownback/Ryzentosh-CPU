// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Criterion 6 (ADR-0004 §4.7, §8; addendum O17; PR-stage RE items 1 and 3; Architect rulings D4, D5 and 7): guest
// memory is bound at hv_vm_map (shared, nothing wired), pinned on the first NPT fault from that binding, unpinned on
// unmap, protect and destroy, under a cap. Every test runs with a 4 KiB and a 2 MiB wire chunk (the kernel's is
// 64 KiB, the 2b/2c rulings; the hvmem_chunk_* tests use it) and checks only what holds for any: a pin never covers a GPA outside its binding, the
// pinned bytes never exceed the cap and are counted exactly, an unmapped GPA is exit 48 with nothing pinned. M2a:
// written before the code (tests first); they fail against the stubs until M2b. The binding table follows ruling 4 on
// the M2b checkpoint (dynamic, merging, HV_NO_RESOURCES when it can't grow).

#include <cstring>
#include <vector>

#include "check.h"
#include "../../src/model/HvGuestMem.h"
#include "../../src/model/HvTraps.h"

using namespace RyzentoshCPUModel;

namespace {

constexpr uint64_t k4K = 0x1000;
constexpr uint64_t k2M = 0x200000;
constexpr uint64_t kWindow = 64ull << 20;   // the fake NPT covers GPAs [0, 64 MiB)
constexpr uint64_t k64K = 0x10000;
constexpr uint64_t kUnits[] = {k4K, k2M};
constexpr uint8_t kR = kHvAccessRead, kW = kHvAccessWrite, kX = kHvAccessExec;
constexpr uint64_t kRwx = kHvMemRead | kHvMemWrite | kHvMemExec;
constexpr uint64_t kPages = kWindow / k4K;

// A fake NPT plus the task's VM: per 4 KiB guest page, the chunk that owns it (0: none, wired otherwise) and whether
// its leaf is entered.
struct Fake {
	uint32_t owner[kPages];
	uint8_t entered[kPages];
	uint32_t nextChunk;
	int binds, unbinds, pins, unpins, enters;
	HvBindResult bindResult;
	bool pinFails;
	uint64_t pinFailsAbove;   // a pin of more bytes than this fails (0: no such rule)
	bool outsideBinding;   // a pin covered a GPA outside the binding it was given, or outside the window
	bool badPin;           // a pin covered an owned page, or an enter an unowned or entered one
	HvBinding lastPinBinding;
	uint64_t lastPinGpa, lastPinBytes;
};

Fake gF;

// The binding table's allocator: the host heap, with a switch to fail. fresh() frees what a test left allocated.
struct Alloc {
	bool fail;
	uint32_t largest;
	std::vector<HvBinding *> live;
};
Alloc gA;

Fake *fk(void *c) { return static_cast<Fake *>(c); }

bool isPinned(uint64_t gpa) {
	const uint64_t page = gpa / k4K;
	return page < kPages && gF.owner[page] != 0;
}

bool isEntered(uint64_t gpa) {
	const uint64_t page = gpa / k4K;
	return page < kPages && gF.entered[page] != 0;
}

uint64_t pinnedIn(uint64_t gpa, uint64_t size) {
	uint64_t n = 0;
	for (uint64_t a = gpa & ~(k4K - 1); a < gpa + size && a < kWindow; a += k4K)
		if (isPinned(a))
			n += k4K;
	return n;
}

uint64_t pinnedTotal() { return pinnedIn(0, kWindow); }

HvBindResult fBind(void *c, const HvBinding &) {
	fk(c)->binds++;
	return fk(c)->bindResult;
}
void fUnbind(void *c, uint64_t, uint64_t) { fk(c)->unbinds++; }
bool fPin(void *c, const HvBinding &b, uint64_t gpa, uint64_t bytes) {
	Fake *f = fk(c);
	f->pins++;
	f->lastPinBinding = b;
	f->lastPinGpa = gpa;
	f->lastPinBytes = bytes;
	if (f->pinFails || (f->pinFailsAbove != 0 && bytes > f->pinFailsAbove))
		return false;
	if (bytes == 0 || gpa < b.gpa || gpa + bytes > b.gpa + b.size || gpa + bytes > kWindow) {
		f->outsideBinding = true;
		return false;
	}
	const uint32_t id = ++f->nextChunk;
	for (uint64_t a = gpa & ~(k4K - 1); a < gpa + bytes; a += k4K) {
		if (f->owner[a / k4K] != 0)
			f->badPin = true;
		f->owner[a / k4K] = id;
	}
	return true;
}
bool fEnter(void *c, const HvBinding &b, uint64_t gpa) {
	Fake *f = fk(c);
	f->enters++;
	const uint64_t page = gpa / k4K;
	if (page >= kPages || f->owner[page] == 0 || f->entered[page] != 0 || gpa < b.gpa || gpa >= b.gpa + b.size)
		f->badPin = true;
	else
		f->entered[page] = 1;
	return true;
}
HvPageState fState(void *c, uint64_t gpa) {
	Fake *f = fk(c);
	const uint64_t page = gpa / k4K;
	if (page >= kPages || f->owner[page] == 0)
		return HvPageState::Free;
	return f->entered[page] != 0 ? HvPageState::Entered : HvPageState::Owned;
}
// Releases every chunk that meets the range, whole.
uint64_t fUnpin(void *c, uint64_t gpa, uint64_t size) {
	Fake *f = fk(c);
	f->unpins++;
	uint64_t n = 0;
	for (uint64_t a = gpa & ~(k4K - 1); a < gpa + size && a < kWindow; a += k4K) {
		const uint32_t id = f->owner[a / k4K];
		if (id == 0)
			continue;
		for (uint64_t p = 0; p < kPages; p++)
			if (f->owner[p] == id) {
				f->owner[p] = 0;
				f->entered[p] = 0;
				n += k4K;
			}
	}
	return n;
}

HvBinding *fAlloc(void *, uint32_t count) {
	if (gA.fail)
		return nullptr;
	if (count > gA.largest)
		gA.largest = count;
	HvBinding *b = new HvBinding[count]();
	gA.live.push_back(b);
	return b;
}
void fFree(void *, HvBinding *b, uint32_t) {
	for (auto it = gA.live.begin(); it != gA.live.end(); ++it)
		if (*it == b) {
			gA.live.erase(it);
			break;
		}
	delete[] b;
}

const HvMemPlatform kPlatform = {&gF, fBind, fUnbind, fPin, fEnter, fState, fUnpin, fAlloc, fFree};

HvGuestMem fresh(uint64_t unit, uint64_t cap = kWindow, uint32_t maxBindings = kHvMaxBindings) {
	for (HvBinding *b : gA.live)
		delete[] b;
	gA.live.clear();
	gA.fail = false;
	gA.largest = 0;
	std::memset(&gF, 0, sizeof gF);
	gF.bindResult = HvBindResult::Ok;
	return {nullptr, 0, 0, maxBindings, 0, cap, unit};
}

HvMapPlan planOf(uint64_t gpa, uint64_t size, uint64_t uva, uint64_t prot = kRwx) {
	return {kHvSuccess, 0, uva, gpa, size, prot};
}

uint32_t mapRange(HvGuestMem &m, uint64_t gpa, uint64_t size, uint64_t prot = kRwx, uint64_t uva = 0x100000000ull) {
	return hvMemMap(m, kPlatform, planOf(gpa, size, uva + gpa, prot));
}

// Counted exactly, never over the cap, never outside a binding.
bool consistent(const HvGuestMem &m) {
	return m.pinnedBytes == pinnedTotal() && m.pinnedBytes <= m.capBytes && !gF.outsideBinding && !gF.badPin;
}

} // namespace

TEST(hvmem_map_binds_and_wires_nothing) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, 4 * k2M) == kHvSuccess);
		CHECK_EQ(gF.binds, 1);
		CHECK_EQ(gF.pins, 0);
		CHECK(m.pinnedBytes == 0);
		CHECK(pinnedTotal() == 0);
	}
}

TEST(hvmem_unmapped_gpa_is_exit_48_with_nothing_pinned) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(hvMemFault(m, kPlatform, 0x5000, kR) == HvNpfResult::NotMapped);
		CHECK(mapRange(m, 0, k2M / 2) == kHvSuccess);   // [0, 1 MiB)
		CHECK(hvMemFault(m, kPlatform, k2M / 2, kR) == HvNpfResult::NotMapped);   // the first GPA past it
		CHECK(hvMemFault(m, kPlatform, 0xfee00000ull, kW) == HvNpfResult::NotMapped);   // MMIO
		CHECK_EQ(gF.pins, 0);
		CHECK(consistent(m));
	}
}

TEST(hvmem_first_fault_pins_from_the_binding) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		const uint64_t uva = 0x7f0000000000ull;
		CHECK(hvMemMap(m, kPlatform, planOf(0, k2M / 2, uva)) == kHvSuccess);   // [0, 1 MiB): smaller than 2 MiB
		CHECK(hvMemFault(m, kPlatform, 0x3456, kW) == HvNpfResult::Resolved);
		CHECK(isPinned(0x3000));
		CHECK(gF.lastPinBinding.uva == uva);   // the binding made at map time
		CHECK(gF.lastPinBinding.gpa == 0);
		CHECK(pinnedIn(k2M / 2, k2M / 2) == 0);   // a 2 MiB unit is clamped to the binding
		CHECK(m.pinnedBytes >= k4K);
		CHECK(consistent(m));
		// The same page again: resolved, nothing more pinned.
		const uint64_t before = m.pinnedBytes;
		CHECK(hvMemFault(m, kPlatform, 0x3000, kR) == HvNpfResult::Resolved);
		CHECK(m.pinnedBytes == before);
		CHECK(consistent(m));
	}
}

TEST(hvmem_protection_failure_is_exit_48) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, k2M, kHvMemRead) == kHvSuccess);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Protection);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kX) == HvNpfResult::Protection);
		CHECK_EQ(gF.pins, 0);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(consistent(m));
	}
}

TEST(hvmem_cap_is_never_exceeded) {
	for (uint64_t unit : kUnits) {
		const uint64_t cap = 4 * k4K;
		HvGuestMem m = fresh(unit, cap);
		CHECK(mapRange(m, 0, 8 * k2M) == kHvSuccess);
		bool overCap = false;
		bool alwaysConsistent = true;
		for (uint64_t gpa = 0; gpa < 8 * k2M; gpa += k2M / 4) {
			const HvNpfResult r = hvMemFault(m, kPlatform, gpa, kR);
			if (r == HvNpfResult::OverCap)
				overCap = true;
			else if (r != HvNpfResult::Resolved)
				alwaysConsistent = false;
			alwaysConsistent = alwaysConsistent && consistent(m);
		}
		CHECK(overCap);
		CHECK(alwaysConsistent);
		CHECK(m.pinnedBytes <= cap);
	}
}

TEST(hvmem_pin_failure_is_failed_and_counts_nothing) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, k2M) == kHvSuccess);
		gF.pinFails = true;
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Failed);
		CHECK(m.pinnedBytes == 0);
		CHECK(consistent(m));
	}
}

TEST(hvmem_unmap_unpins_and_unbinds) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, 2 * k2M) == kHvSuccess);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(hvMemFault(m, kPlatform, k2M + 0x1000, kW) == HvNpfResult::Resolved);
		CHECK(hvMemUnmap(m, kPlatform, 0, 2 * k2M) == kHvSuccess);
		CHECK(pinnedTotal() == 0);
		CHECK(m.pinnedBytes == 0);
		CHECK(gF.unbinds >= 1);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::NotMapped);
		CHECK(consistent(m));
	}
}

TEST(hvmem_unmap_a_sub_range) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, 3 * k2M) == kHvSuccess);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(hvMemFault(m, kPlatform, 2 * k2M + 0x1000, kR) == HvNpfResult::Resolved);
		// The head.
		CHECK(hvMemUnmap(m, kPlatform, 0, k2M) == kHvSuccess);
		CHECK(pinnedIn(0, k2M) == 0);
		CHECK(isPinned(2 * k2M + 0x1000));
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::NotMapped);
		CHECK(hvMemFault(m, kPlatform, k2M, kR) == HvNpfResult::Resolved);
		CHECK(consistent(m));
		// A hole in the middle of a binding.
		HvGuestMem h = fresh(unit);
		CHECK(mapRange(h, 0, 3 * k2M) == kHvSuccess);
		CHECK(hvMemFault(h, kPlatform, k2M + 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(hvMemUnmap(h, kPlatform, k2M, k2M) == kHvSuccess);
		CHECK(pinnedIn(k2M, k2M) == 0);
		CHECK(hvMemFault(h, kPlatform, k2M + 0x1000, kR) == HvNpfResult::NotMapped);
		CHECK(hvMemFault(h, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(hvMemFault(h, kPlatform, 2 * k2M + 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(consistent(h));
	}
}

TEST(hvmem_protect_unpins_and_applies) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, 2 * k2M) == kHvSuccess);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);
		CHECK(hvMemFault(m, kPlatform, k2M + 0x1000, kW) == HvNpfResult::Resolved);
		CHECK(hvMemProtect(m, kPlatform, 0, k2M, kHvMemRead) == kHvSuccess);
		CHECK(pinnedIn(0, k2M) == 0);
		CHECK(isPinned(k2M + 0x1000));   // outside the protected range: kept
		CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Protection);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(hvMemFault(m, kPlatform, k2M + 0x2000, kW) == HvNpfResult::Resolved);
		CHECK(consistent(m));
	}
}

TEST(hvmem_destroy_releases_everything) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, k2M) == kHvSuccess);
		CHECK(mapRange(m, 4 * k2M, k2M) == kHvSuccess);
		CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
		CHECK(hvMemFault(m, kPlatform, 4 * k2M + 0x1000, kR) == HvNpfResult::Resolved);
		hvMemDestroy(m, kPlatform);
		CHECK(pinnedTotal() == 0);
		CHECK(m.pinnedBytes == 0);
		CHECK_EQ(gF.unbinds, 2);
		CHECK_EQ(m.count, 0u);
		CHECK(m.bindings == nullptr);
		CHECK(gA.live.empty());   // the table was freed
	}
}

TEST(hvmem_map_steps_f_and_g) {
	for (uint64_t unit : kUnits) {
		HvGuestMem m = fresh(unit);
		CHECK(mapRange(m, 0, k2M) == kHvSuccess);
		CHECK(mapRange(m, k2M / 2, k2M) == kHvError);   // overlaps a binding (M)
		CHECK(mapRange(m, k2M, k2M) == kHvSuccess);      // adjacent is fine
		// f: the remap fails -> HV_ERROR, nothing bound.
		gF.bindResult = HvBindResult::RemapFailed;
		CHECK(mapRange(m, 8 * k2M, k2M) == kHvError);
		CHECK(hvMemFault(m, kPlatform, 8 * k2M, kR) == HvNpfResult::NotMapped);
		// g: the protection fails -> HV_ERROR, and the remap is not undone.
		gF.bindResult = HvBindResult::ProtectFailed;
		CHECK(mapRange(m, 12 * k2M, k2M) == kHvError);
		CHECK(hvMemFault(m, kPlatform, 12 * k2M, kR) != HvNpfResult::NotMapped);
		gF.bindResult = HvBindResult::Ok;
		CHECK(mapRange(m, 12 * k2M, k2M) == kHvError);   // still bound
		CHECK(consistent(m));
	}
}

TEST(hvmem_ruling4_table_grows_and_its_bound_is_no_resources) {
	// No small fixed capacity: 64 disjoint maps fit (the table grows); the DoS bound and an allocation failure answer
	// HV_NO_RESOURCES with nothing changed (ruling 4 on the M2b checkpoint).
	HvGuestMem m = fresh(k4K);
	bool ok = true;
	for (uint64_t i = 0; i < 64; i++)
		ok = ok && mapRange(m, i * 2 * k4K, k4K, kRwx, 0x100000000ull + i * 0x100000ull) == kHvSuccess;
	CHECK(ok);
	CHECK_EQ(m.count, 64u);
	CHECK(m.capacity >= 64u);
	HvGuestMem b = fresh(k4K, kWindow, 2);
	CHECK(mapRange(b, 0, k4K, kRwx, 0x100000000ull) == kHvSuccess);
	CHECK(mapRange(b, 4 * k4K, k4K, kRwx, 0x200000000ull) == kHvSuccess);
	CHECK(mapRange(b, 8 * k4K, k4K, kRwx, 0x300000000ull) == kHvNoResources);
	CHECK_EQ(gF.binds, 2);   // the third bind never ran
	CHECK_EQ(b.count, 2u);
	HvGuestMem f = fresh(k4K);
	gA.fail = true;
	CHECK(mapRange(f, 0, k4K) == kHvNoResources);
	CHECK_EQ(gF.binds, 0);
	CHECK_EQ(f.count, 0u);
}

TEST(hvmem_ruling4_a_cut_without_room_changes_nothing) {
	HvGuestMem m = fresh(k4K, kWindow, 1);
	CHECK(mapRange(m, 0, k2M) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0x3000, kW) == HvNpfResult::Resolved);
	// A hole in the middle needs a second entry: the bound says no.
	CHECK(hvMemUnmap(m, kPlatform, 0x1000, k4K) == kHvNoResources);
	CHECK(hvMemProtect(m, kPlatform, 0x1000, k4K, kHvMemRead) == kHvNoResources);
	CHECK_EQ(m.count, 1u);
	CHECK(isPinned(0x3000));   // nothing was unpinned either
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);
	// An unmap at the binding's edge needs no cut.
	CHECK(hvMemUnmap(m, kPlatform, 0, k4K) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0, kR) == HvNpfResult::NotMapped);
	CHECK(consistent(m));
}

TEST(hvmem_ruling4_adjacent_maps_merge_only_when_compatible) {
	HvGuestMem m = fresh(k4K);
	// Contiguous in GPA and task VA, same protection: one entry.
	CHECK(mapRange(m, 0, k2M) == kHvSuccess);
	CHECK(mapRange(m, k2M, k2M) == kHvSuccess);
	CHECK_EQ(m.count, 1u);
	// Not contiguous in task VA, or another protection: separate entries.
	CHECK(mapRange(m, 2 * k2M, k2M, kRwx, 0x900000000ull) == kHvSuccess);
	CHECK(mapRange(m, 3 * k2M, k2M, kHvMemRead) == kHvSuccess);
	CHECK_EQ(m.count, 3u);
	CHECK(hvMemFind(m, 2 * k2M)->uva == 0x900000000ull + 2 * k2M);   // mapRange adds the gpa to the uva base
	CHECK(hvMemFind(m, k2M + 0x1000)->uva == 0x100000000ull);          // the merged entry starts at gpa 0
	CHECK(consistent(m));
}

// ---- PR-stage RE 2 item 2 (added in M2b) ---------------------------------------------------------------------------

TEST(hvmem_re2_maxprot) {
	HvGuestMem m = fresh(k4K);
	// MAXPROT R: the max is lowered; the current RW exceeds it -> HV_ERROR, the binding kept, clipped to R.
	CHECK(hvMemMapMax(m, kPlatform, planOf(0, k2M, 0x100000000ull, kRwx), {true, kHvMemRead}) == kHvError);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Protection);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Resolved);
	// Raising the current protection over the max fails; so does raising the max.
	CHECK(hvMemProtect(m, kPlatform, 0, k2M, kRwx) == kHvError);
	CHECK(hvMemProtectMax(m, kPlatform, 0, k2M, kHvMemRead, {true, kRwx}) == kHvError);
	CHECK(hvMemProtectMax(m, kPlatform, 0, k2M, 0, {true, 0}) == kHvSuccess);   // lowering is fine
	CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::Protection);
	CHECK(consistent(m));
	HvGuestMem n = fresh(k4K);
	CHECK(hvMemMapMax(n, kPlatform, planOf(0, k2M, 0x100000000ull, kHvMemRead), {true, kRwx}) == kHvSuccess);
}

TEST(hvmem_re2_unmap_ignores_holes_protect_does_not) {
	HvGuestMem m = fresh(k4K);
	CHECK(hvMemUnmap(m, kPlatform, 0, k2M) == kHvSuccess);   // nothing mapped: the result is ignored (RE 2)
	CHECK(mapRange(m, 0, k2M) == kHvSuccess);
	CHECK(mapRange(m, 2 * k2M, k2M) == kHvSuccess);
	CHECK(hvMemProtect(m, kPlatform, 0, 3 * k2M, kHvMemRead) == kHvError);   // a hole at [2M, 4M) (M)
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);    // unchanged
	CHECK(hvMemUnmap(m, kPlatform, 0, 3 * k2M) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 2 * k2M, kR) == HvNpfResult::NotMapped);
	CHECK(consistent(m));
}

TEST(hvmem_re2_protect_merges_back) {
	// Per-page protect (a dirty-tracking client) cuts bindings; protecting back merges them (ruling 4).
	HvGuestMem m = fresh(k4K);
	CHECK(mapRange(m, 0, k2M) == kHvSuccess);
	// Every other page read-only: 512 pages, 256 cuts, all accepted.
	bool ok = true;
	for (uint64_t page = 0; page < 256; page++)
		ok = ok && hvMemProtect(m, kPlatform, page * k4K * 2, k4K, kHvMemRead) == kHvSuccess;
	CHECK(ok);
	CHECK_EQ(m.count, 512u);
	CHECK(hvMemFault(m, kPlatform, 0x0000, kW) == HvNpfResult::Protection);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);
	// The same protection page by page merges as it goes (the first 256 pages become one entry, the other 256 stay
	// alternating), then the whole range at once.
	for (uint64_t page = 0; page < 128; page++)
		ok = ok && hvMemProtect(m, kPlatform, page * k4K * 2, k4K, kRwx) == kHvSuccess;
	CHECK(ok);
	CHECK_EQ(m.count, 257u);
	CHECK(hvMemProtect(m, kPlatform, 0, k2M, kRwx) == kHvSuccess);
	CHECK_EQ(m.count, 1u);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);
	CHECK(consistent(m));
	hvMemDestroy(m, kPlatform);
	CHECK(m.bindings == nullptr);
	CHECK(gA.live.empty());
}

// ---- The wire chunk (ruling 1, the 2b/2c rulings: up to 64 KiB per descriptor, 4 KiB per NPT fault) ------------------

TEST(hvmem_chunk_window_arithmetic) {
	HvBinding b = {};
	b.gpa = 0x3000;
	b.size = 0x22000;   // [0x3000, 0x25000)
	HvGpaRange w = hvPinWindow(b, 0x4000, k64K);
	CHECK(w.lo == 0x3000 && w.hi == 0x10000);    // clipped below by the binding
	w = hvPinWindow(b, 0x1f000, k64K);
	CHECK(w.lo == 0x10000 && w.hi == 0x20000);   // a whole aligned window
	w = hvPinWindow(b, 0x21000, k64K);
	CHECK(w.lo == 0x20000 && w.hi == 0x25000);   // clipped above
	w = hvPinWindow(b, 0x21000, k4K);
	CHECK(w.lo == 0x21000 && w.hi == 0x22000);
	w = hvPinWindow(b, 0x21000, 0);              // below a page counts as a page
	CHECK(w.lo == 0x21000 && w.hi == 0x22000);
	// GPA-aligned, so a 64 KiB chunk never crosses a 2 MiB page table.
	b.gpa = k2M - 0x8000;
	b.size = 0x10000;
	w = hvPinWindow(b, k2M - 0x1000, k64K);
	CHECK(w.lo == k2M - 0x8000 && w.hi == k2M);
	w = hvPinWindow(b, k2M, k64K);
	CHECK(w.lo == k2M && w.hi == k2M + 0x8000);
}

TEST(hvmem_chunk_pins_once_and_enters_per_fault) {
	HvGuestMem m = fresh(k64K);
	CHECK(mapRange(m, 0, k2M / 2) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0x3456, kW) == HvNpfResult::Resolved);
	CHECK_EQ(gF.pins, 1);
	CHECK(gF.lastPinGpa == 0 && gF.lastPinBytes == k64K);   // one descriptor for 16 pages
	CHECK(m.pinnedBytes == k64K);
	CHECK(isEntered(0x3000));
	CHECK(!isEntered(0x4000));   // only the faulting page enters (Apple's exits)
	CHECK(hvMemFault(m, kPlatform, 0x5000, kR) == HvNpfResult::Resolved);
	CHECK_EQ(gF.pins, 1);        // owned: entered without a new pin
	CHECK(isEntered(0x5000));
	CHECK(m.pinnedBytes == k64K);
	const int enters = gF.enters;
	CHECK(hvMemFault(m, kPlatform, 0x3000, kR) == HvNpfResult::Resolved);   // a vCPU race: already entered
	CHECK_EQ(gF.enters, enters);
	CHECK(hvMemFault(m, kPlatform, k64K, kR) == HvNpfResult::Resolved);     // the next window: its own chunk
	CHECK_EQ(gF.pins, 2);
	CHECK(gF.lastPinGpa == k64K && gF.lastPinBytes == k64K);
	CHECK(consistent(m));
}

TEST(hvmem_chunk_partial_unmap_releases_the_chunk_and_the_rest_refaults) {
	HvGuestMem m = fresh(k64K);
	CHECK(mapRange(m, 0, k2M / 2) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0, kW) == HvNpfResult::Resolved);
	CHECK(hvMemFault(m, kPlatform, 0x6000, kW) == HvNpfResult::Resolved);
	CHECK(hvMemUnmap(m, kPlatform, 0x5000, k4K) == kHvSuccess);
	CHECK(pinnedTotal() == 0);   // the whole chunk went, its pages outside the hole too
	CHECK(m.pinnedBytes == 0);
	CHECK(!isEntered(0) && !isEntered(0x6000));
	CHECK(hvMemFault(m, kPlatform, 0, kR) == HvNpfResult::Resolved);
	CHECK(gF.lastPinGpa == 0 && gF.lastPinBytes == 0x5000);        // clipped to the binding left of the hole
	CHECK(hvMemFault(m, kPlatform, 0x5000, kR) == HvNpfResult::NotMapped);
	CHECK(hvMemFault(m, kPlatform, 0x6000, kR) == HvNpfResult::Resolved);
	CHECK(gF.lastPinGpa == 0x6000 && gF.lastPinBytes == 0xa000);   // and right of it
	CHECK(m.pinnedBytes == 0xf000);
	CHECK(consistent(m));
}

TEST(hvmem_chunk_protect_releases_the_chunk) {
	HvGuestMem m = fresh(k64K);
	CHECK(mapRange(m, 0, k2M / 2) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);
	CHECK(hvMemProtect(m, kPlatform, 0x2000, k4K, kHvMemRead) == kHvSuccess);
	CHECK(pinnedTotal() == 0);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kW) == HvNpfResult::Resolved);
	CHECK(gF.lastPinGpa == 0 && gF.lastPinBytes == 0x2000);
	CHECK(hvMemFault(m, kPlatform, 0x2000, kW) == HvNpfResult::Protection);
	CHECK(hvMemFault(m, kPlatform, 0x2000, kR) == HvNpfResult::Resolved);
	CHECK(gF.lastPinGpa == 0x2000 && gF.lastPinBytes == k4K);
	CHECK(gF.lastPinBinding.prot == kHvMemRead);   // pinned again with the new protection
	CHECK(consistent(m));
}

TEST(hvmem_chunk_never_takes_a_page_another_chunk_owns) {
	HvGuestMem m = fresh(k64K);
	const uint64_t uva = 0x100000000ull;
	CHECK(hvMemMap(m, kPlatform, planOf(0, 0x8000, uva)) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0, kR) == HvNpfResult::Resolved);
	CHECK(gF.lastPinBytes == 0x8000);
	CHECK(hvMemMap(m, kPlatform, planOf(0x8000, 0x8000, uva + 0x8000)) == kHvSuccess);
	CHECK_EQ(m.count, 1u);   // merged into one binding over the whole window
	CHECK(hvMemFault(m, kPlatform, 0xc000, kR) == HvNpfResult::Resolved);
	CHECK(gF.lastPinGpa == 0x8000 && gF.lastPinBytes == 0x8000);   // only the unowned run
	CHECK(hvMemFault(m, kPlatform, 0x2000, kR) == HvNpfResult::Resolved);   // the first chunk's page
	CHECK_EQ(gF.pins, 2);
	CHECK(consistent(m));
}

TEST(hvmem_chunk_cap_and_single_page_fallback) {
	HvGuestMem m = fresh(k64K, 0x8000);
	CHECK(mapRange(m, 0, k2M / 2) == kHvSuccess);
	CHECK(hvMemFault(m, kPlatform, 0x1000, kR) == HvNpfResult::OverCap);   // the chunk is over the cap
	CHECK(pinnedTotal() == 0);
	CHECK(m.pinnedBytes == 0);
	HvGuestMem n = fresh(k64K);
	CHECK(mapRange(n, 0, k2M / 2) == kHvSuccess);
	gF.pinFailsAbove = k4K;   // a hole in the task's range elsewhere in the chunk
	CHECK(hvMemFault(n, kPlatform, 0x3000, kR) == HvNpfResult::Resolved);
	CHECK_EQ(gF.pins, 2);
	CHECK(gF.lastPinGpa == 0x3000 && gF.lastPinBytes == k4K);
	CHECK(n.pinnedBytes == k4K);
	CHECK(consistent(n));
	gF.pinFails = true;
	CHECK(hvMemFault(n, kPlatform, 0x9000, kR) == HvNpfResult::Failed);
	CHECK(n.pinnedBytes == k4K);
	CHECK(consistent(n));
	hvMemDestroy(n, kPlatform);
	CHECK(pinnedTotal() == 0);
	CHECK(gA.live.empty());
}
