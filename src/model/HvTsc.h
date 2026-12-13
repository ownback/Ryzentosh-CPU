// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The guest TSC (M2b 2e; ADR-0004 §4.11; A0 Q4, addendum O10). Pure logic, host-testable, kernel-safe. Derived from
// amdhv kext/Source/svm/TscOffset.hpp @ 627b9f1 (guestOffset, relativeApplies, chooseOffset, SyncCell; PROVENANCE.md),
// adapted to this backend's global clock commpage.
//
// Every vCPU keeps a relative value r: guest TSC = hv_tsc_clock() + r, where hv_tsc_clock() = rdtsc - tsc_base +
// tsc_clock_last (the commpage, HvAdapter.cpp). The VMCB TSC_OFFSET is recomputed from the page at every entry, so the
// resume side needs no walk of the VMs: the commpage hides the sleep, and every guest TSC continues from its suspend
// value (addendum O10, M/H; AppleHV keeps vm+0x2a0 / vcpu+0x188 for this, which this design doesn't mirror).
//  - set_tsc_relative (pending 0x100, rw+0xc78): r = that value, once (amdhv, M).
//  - vm_sync_tsc(tsc) (task trap 7): a VM-wide r = tsc - hv_tsc_clock() now, published with a generation; a vCPU whose
//    applied generation lags takes it at its next entry, and a sync wins over a relative request captured before it
//    (amdhv, M). amdhv's flags-after-sync (a write to the client's flags word from another thread) is not taken: the
//    generation decides.
//  - Neither: the guest TSC is 0 at the VM's first entry (addendum O10, M/H: the shared snapshot taken by the first
//    vCPU to enter, guest TSC = base - snapshot). The initial base is not recorded: 0 is OPEN (Architect; AppleHV RE
//    pending). amdhv starts at offset 0 (the host TSC) instead.
// amdhv's host-TSC-loss bookkeeping (sleepLoss, syncedOffset) is not taken: the commpage already carries it.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

// hv_tsc_clock() at host TSC `hostTsc`.
uint64_t hvTscClock(uint64_t hostTsc, uint64_t tscBase, uint64_t clockLast);
// VMCB TSC_OFFSET so that guest TSC = rdtsc + result = hv_tsc_clock() + relative (amdhv guestOffset). Unsigned, wraps
// exactly as the hardware's offset does.
uint64_t hvTscOffset(uint64_t tscBase, uint64_t clockLast, uint64_t relative);
// The guest TSC at host TSC `hostTsc` under `offset`.
uint64_t hvTscGuest(uint64_t hostTsc, uint64_t offset);
// vm_sync_tsc(tsc) at host TSC `hostTsc`: the relative value under which the guest reads tsc then.
uint64_t hvTscSyncRelative(uint64_t tsc, uint64_t hostTsc, uint64_t tscBase, uint64_t clockLast);
// The default relative value: the guest TSC is 0 when hv_tsc_clock() reads `clockNow` (the VM's first entry).
uint64_t hvTscZeroRelative(uint64_t clockNow);

// Whether a pending set_tsc_relative request is live in a flags word (amdhv relativeApplies).
bool hvTscRelativeApplies(uint64_t flags);
// A VM-wide sync after the run's flags snapshot wins over the captured relative request.
bool hvTscRelativeApplies(uint64_t flags, uint64_t genAtEntry, uint64_t genNow);

// Which relative value this run takes (amdhv chooseOffset): `appliedGen` is the sync generation the vCPU already
// holds. A sync not yet applied wins even when it completed before the run (a vCPU created before, or after, the sync
// must still get it); otherwise a live relative request; otherwise nothing changes.
enum class HvTscChoice : uint8_t { None, Relative, Sync };
HvTscChoice hvTscChoose(uint64_t flags, uint64_t genAtEntry, uint64_t genNow, uint64_t appliedGen);

struct HvTscSync {
	uint64_t relative;
	uint64_t generation;
};

// The VM's last vm_sync_tsc: a sequence lock (amdhv SyncCell, the host-TSC-loss word dropped). Writers are serialised
// by the VM lock; readers (the run loop, any thread) retry or skip while a write is in progress.
class HvTscSyncCell {
public:
	void publishSerialised(uint64_t relative) {
		const uint64_t seq = __atomic_load_n(&fSeq, __ATOMIC_RELAXED);
		__atomic_store_n(&fSeq, seq + 1, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		__atomic_store_n(&fRelative, relative, __ATOMIC_RELAXED);
		__atomic_store_n(&fSeq, seq + 2, __ATOMIC_RELEASE);
	}

	bool readUnlessPublishing(HvTscSync *out) const {
		const uint64_t before = __atomic_load_n(&fSeq, __ATOMIC_ACQUIRE);
		out->relative = __atomic_load_n(&fRelative, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		const uint64_t after = __atomic_load_n(&fSeq, __ATOMIC_RELAXED);
		out->generation = before / 2;
		return before == after && (before & 1) == 0;
	}

	uint64_t generation() const { return __atomic_load_n(&fSeq, __ATOMIC_ACQUIRE) / 2; }

private:
	uint64_t fSeq = 0;
	uint64_t fRelative = 0;
};

} // namespace RyzentoshCPUModel
