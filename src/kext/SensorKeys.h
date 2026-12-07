// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The SMC keys RyzentoshCPU serves through VirtualSMC, and the cache they read from.
//
// VirtualSMC calls VirtualSMCValue::readAccess() while it emulates an SMC transaction, which can be inside its trap
// handler with interrupts disabled. So readAccess() only copies already-encoded bytes out of the cache under a spin
// lock and, at most, arms a one-shot refresh. It never touches PCI config space or MSRs and never blocks.
//
// The cache and the plugin record are allocated once and never freed: VirtualSMC keeps pointers to our key objects
// (and their vtables) for the life of the system, and VirtualSMC plugins can't be unloaded (our kmod stop fails).

#pragma once

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <VirtualSMCSDK/kern_vsmcapi.hpp>

class RyzentoshCPU;

namespace RyzentoshCPUKeys {

// TCXc: "CPU PECI die" temperature, sp78, attributes 0x81 (read, private write), as a real MacPro7,1 publishes it
// (VirtualSMC Docs/SMCDumps/MacPro7,1.txt). Backed by Tctl (== Tdie on family 19h).
constexpr SMC_KEY kKeyTCXc = SMC_MAKE_IDENTIFIER('T', 'C', 'X', 'c');
// PCPT: "CPU package total power (PECI)", sp96, as a real iMac19,1 publishes it (Docs/SMCDumps/iMac19,1.txt).
// Backed by the RAPL package energy counter, the CPU's own telemetry, which is what PECI package power is on Intel.
constexpr SMC_KEY kKeyPCPT = SMC_MAKE_IDENTIFIER('P', 'C', 'P', 'T');

struct Cache {
	IOSimpleLock *lock;
	uint16_t tcxc;           // host-order sp78 code (kSp78CantBeRead until the first good reading)
	uint16_t pcpt;           // host-order sp96 code (0 W until the first valid power window)
	uint64_t lastRefreshNs;  // when the cache was last refreshed (0 = never)
	bool refreshArmed;       // a refresh is already scheduled
	RyzentoshCPU *owner;     // the service that refreshes the cache; nullptr once it has stopped (not retained)
};

// Allocates the never-freed cache on first use. Returns nullptr only if allocation fails.
Cache *sharedCache();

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
