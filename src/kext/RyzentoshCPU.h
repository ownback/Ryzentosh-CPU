// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPU: the CPU sensor service. It attaches to the AMD root complex (PCI 00:00.0, host bridge class), the
// device whose config space holds the SMN index/data pair (offsets 0x60/0x64), and serves the CPU's die temperature
// and package power to VirtualSMC as the SMC keys a real Mac has (SensorKeys.h).
//
// Refresh model (ADR-0001 §4): nothing runs while nobody reads a key. A key read copies the cached value and arms a
// one-shot timer on our work loop; the timer reads the hardware once and updates the cache. The only self-scheduled
// refresh is a single follow-up after a power baseline, so the next read has a power window. No polling thread,
// no per-CPU threads, no rendezvous.
//
// Hooks for later releases (not used in v0.1): smnRead() is the one place SMN is accessed, and the per-CCD
// temperature sensors are detected at start (property "CCDTemperatureSensors") for the topology work.

#pragma once

#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pci/IOPCIDevice.h>

#include "../model/CpuIdentity.h"
#include "../model/PackagePower.h"

// The SDK marks IOPCIDevice "Use PCIDriverKit". A VirtualSMC plugin has to live in the kernel next to VirtualSMC, and
// DriverKit has no SMC family, so this is a kext (ADR-0001 §4).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

class RyzentoshCPU : public IOService {
	OSDeclareDefaultStructors(RyzentoshCPU)

public:
	IOService *probe(IOService *provider, SInt32 *score) override;
	bool start(IOService *provider) override;
	void stop(IOService *provider) override;
	void free() override;

	// Called from a key's readAccess() with the cache lock held (any context, possibly interrupts off): arms the
	// one-shot refresh, no sooner than kMinRefreshIntervalNs after the last one. Returns true if one is scheduled.
	bool armRefreshForReadLocked(uint64_t lastRefreshNs);

private:
	static constexpr uint8_t kSmnIndexOffset = 0x60;
	static constexpr uint8_t kSmnDataOffset  = 0x64;
	// A read arms the refresh this far out. Several keys read in one burst share one refresh.
	static constexpr uint32_t kReadRefreshDelayMs = 10;
	// However often a client reads, the hardware is read at most this often.
	static constexpr uint64_t kMinRefreshIntervalNs = 100ULL * 1000 * 1000;
	// After a power baseline, one follow-up refresh this far out gives the next read a valid power window.
	static constexpr uint32_t kFollowUpDelayMs = 500;

	bool armRefreshLocked(uint32_t delayMs);
	bool smnRead(uint32_t address, uint32_t &value);
	bool readMsr(uint32_t msr, uint64_t &value);
	void refresh();
	void detectCcds();
	bool publishKeys();
	void cleanup();
	static bool vsmcPublished(void *target, void *refCon, IOService *vsmc, IONotifier *notifier);

	IOPCIDevice *pci {nullptr};
	IOWorkLoop *workLoop {nullptr};
	IOTimerEventSource *timer {nullptr};
	IONotifier *vsmcNotifier {nullptr};
	RyzentoshCPUModel::CpuIdentity cpu {};
	RyzentoshCPUModel::PackagePowerMeter power {};
	bool followUpPending {false};
	bool lastTempValid {true};   // for logging the valid/invalid transitions once each
};

#pragma clang diagnostic pop
