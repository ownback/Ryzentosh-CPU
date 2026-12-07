// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The SMC keys RyzentoshCPU serves through VirtualSMC, and the cache they read from.
//
// VirtualSMC calls VirtualSMCValue::readAccess() while it emulates an SMC transaction, which can be inside its trap
// handler with interrupts disabled. So readAccess() only copies already-encoded bytes out of the cache under a spin
// lock and, at most, arms a one-shot refresh. It never touches PCI config space or MSRs and never blocks. The thread
// side takes the same lock with interrupts disabled, so a reader on the same CPU can never spin on it.
//
// The cache and the plugin record are allocated once and never freed: VirtualSMC keeps pointers to our key objects
// (and their vtables) for the life of the system, and VirtualSMC plugins can't be unloaded (our kmod stop fails).

#pragma once

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <VirtualSMCSDK/kern_vsmcapi.hpp>

class RyzentoshCPU;

namespace RyzentoshCPUKeys {

// TCXc, sp78, attributes 0x81 (read, private write), exactly as a real MacPro7,1 publishes it
// (VirtualSMC Docs/SMCDumps/MacPro7,1.txt). Apple's key reference: "CPU max package core absolute raw temp (PECI)".
// Backed by Tctl, the CPU's control temperature (== Tdie on family 19h).
constexpr SMC_KEY kKeyTCXc = SMC_MAKE_IDENTIFIER('T', 'C', 'X', 'c');
// PCPT, "CPU package total power (PECI)", spa5, attributes 0x81, exactly as a real iMacPro1,1 publishes it
// (Docs/SMCDumps/iMacPro1,1.txt; the same T2 generation as MacPro7,1, which has no package-power key of this kind).
// Backed by the RAPL package energy counter, the CPU's own power telemetry.
constexpr SMC_KEY kKeyPCPT = SMC_MAKE_IDENTIFIER('P', 'C', 'P', 'T');

struct Cache {
	IOSimpleLock *lock;
	uint16_t tcxc;            // host-order sp78 code (kSp78CantBeRead when Tctl is unreadable)
	uint16_t pcpt;            // host-order spa5 code, meaningful only when pcptValid
	bool pcptValid;           // false until the first power window, after a wake, and after stop
	uint64_t lastRefreshNs;   // when the cache was last refreshed (0 = never)
	bool refreshArmed;        // a refresh is already scheduled
	bool wakePending;         // the system woke: the power meter must drop its window before the next sample
	RyzentoshCPU *owner;      // the service that refreshes the cache; nullptr once it has stopped (not retained)
};

// Allocates the never-freed cache on first use. Returns nullptr only if allocation fails.
Cache *sharedCache();

// Thread-side locking (interrupts disabled while held). readAccess() uses the plain lock.
inline IOInterruptState lockThreadSide(Cache *c) { return IOSimpleLockLockDisableInterrupt(c->lock); }
inline void unlockThreadSide(Cache *c, IOInterruptState s) { IOSimpleLockUnlockEnableInterrupt(c->lock, s); }

class CachedKey : public VirtualSMCValue {
public:
	enum class Field { TCXc, PCPT };
	explicit CachedKey(Field field) : field_(field) {}
protected:
	SMC_RESULT readAccess() override;
private:
	Field field_;
};

} // namespace RyzentoshCPUKeys
