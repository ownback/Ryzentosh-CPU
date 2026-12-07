// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "RyzentoshCPU.h"
#include "SensorKeys.h"
#include "Platform.h"

#include <IOKit/IOMessage.h>
#include <libkern/libkern.h>
#include <IOKit/pwr_mgt/RootDomain.h>

#include "../model/SmcEncoding.h"
#include "../model/ZenThermal.h"

using namespace RyzentoshCPUModel;
using RyzentoshCPUKeys::Cache;
using RyzentoshCPUKeys::CachedKey;

// IOPCIDevice is marked deprecated in favour of PCIDriverKit; see RyzentoshCPU.h for why this is a kext.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

OSDefineMetaClassAndStructors(RyzentoshCPU, IOService)

namespace {
// The plugin record VirtualSMC reads our keys from: static storage, constant-initialised (empty key vectors, no static
// initializer). Once VirtualSMC accepts it, it keeps the pointer for the life of the system (SensorKeys.h). Until then
// it belongs to the instance that filled it (gPlugin points at it), which empties it when it stops: a later instance
// can then start cleanly.
[[clang::require_constant_initialization]] VirtualSMCAPI::Plugin gPluginStorage {nullptr, 0, 0, {}, {}};
VirtualSMCAPI::Plugin *gPlugin = nullptr;
bool gSubmitted = false;

void releaseUnsubmittedPlugin() {
	if (!gPlugin || gSubmitted)
		return;
	// KeyStorage is a Lilu evector: deinit() runs VirtualSMC's deleter on each key value, frees the array and leaves
	// the vector empty.
	gPlugin->data.deinit();
	gPlugin->dataHidden.deinit();
	gPlugin = nullptr;
}

// Adds one cache-backed key to gPlugin. Ownership: valueWithData() initialises our object in place and deletes it if
// that fails; addKey() takes it over and deletes it if the insert fails (VirtualSMC 1.3.8 kern_vsmcapi.cpp). Our own
// allocation is checked first: given nullptr, valueWithData() would quietly create a static value instead.
bool addCachedKey(SMC_KEY key, SMC_KEY_TYPE type, SMC_KEY_ATTRIBUTES attr, const uint8_t init[2], CachedKey::Field field) {
	auto value = new CachedKey(field);
	if (!value)
		return false;
	// From here VirtualSMC owns the object on every path (it deletes it on its failures); the analyzer can't see
	// across these calls, hence the two suppressions.
	VirtualSMCValue *initialised = nullptr;
	[[clang::suppress]] initialised = VirtualSMCAPI::valueWithData(init, 2, type, value, attr);
	if (!initialised)
		return false;
	[[clang::suppress]] return VirtualSMCAPI::addKey(key, gPlugin->data, initialised);
}

// Thread-side locked update of the cache's owner pointer.
void setOwner(Cache *c, RyzentoshCPU *owner) {
	auto s = RyzentoshCPUKeys::lockThreadSide(c);
	c->owner = owner;
	RyzentoshCPUKeys::unlockThreadSide(c, s);
}
} // namespace

IOService *RyzentoshCPU::probe(IOService *provider, SInt32 *score) {
	auto dev = OSDynamicCast(IOPCIDevice, provider);
	if (!dev)
		return nullptr;
	// Only the root complex of node 0: bus 0, device 0, function 0 (the device Linux's amd_node.c uses for SMN).
	if (dev->getBusNumber() != 0 || dev->getDeviceNumber() != 0 || dev->getFunctionNumber() != 0)
		return nullptr;
	// Family 19h only: its Tctl needs no per-model offset, and its RAPL MSRs are the documented ones (ADR-0001 §3).
	if (!isSupportedForSensors(RyzentoshCPUPlatform::identifyCpu()))
		return nullptr;
	return IOService::probe(provider, score);
}

bool RyzentoshCPU::smnRead(uint32_t address, uint32_t &value) {
	// Index/data pair in the root complex's config space. Only start() (before the timer exists) and refresh() (on
	// our work loop, gated) call this, so we never use the pair concurrently. Nothing else in macOS uses it
	// (ADR-0001 §3.3).
	pci->configWrite32(kSmnIndexOffset, address);
	value = pci->configRead32(kSmnDataOffset);
	return value != 0xFFFFFFFFu;
}

void RyzentoshCPU::detectCcds() {
	uint32_t offset = ccdTempOffset(cpu);
	uint32_t count = 0;
	if (offset != 0) {
		for (uint32_t i = 0; i < kMaxCcds; i++) {
			uint32_t reg = 0;
			if (smnRead(ccdTempAddress(offset, i), reg) && decodeCcd(reg).valid)
				count++;
		}
	}
	// Static diagnostic for the bench check and the topology work; not read by any Apple client.
	setProperty("CCDTemperatureSensors", count, 32);
}

bool RyzentoshCPU::start(IOService *provider) {
	if (!IOService::start(provider))
		return false;

	auto dev = OSDynamicCast(IOPCIDevice, provider);
	if (!dev || gPlugin) {
		RCPU_LOG("start: %s", dev ? "another instance owns the VirtualSMC plugin" : "provider is not a PCI device");
		IOService::stop(provider);
		return false;
	}
	dev->retain();
	pci = dev;
	cpu = RyzentoshCPUPlatform::identifyCpu();

	auto cache = RyzentoshCPUKeys::sharedCache();
	if (!cache) {
		RCPU_LOG("start: no memory for the sensor cache");
		cleanup();
		IOService::stop(provider);
		return false;
	}

	// Serve only what the hardware actually backs right now.
	uint32_t reg = 0;
	bool haveTemp = smnRead(kSmnThermalBase, reg) && decodeTctl(reg).valid;
	if (!haveTemp)
		RCPU_LOG("start: Tctl unreadable (SMN 0x%x = 0x%x), TCXc not published", kSmnThermalBase, reg);

	bool havePower = false;
	uint64_t msr = 0;
	if (cpuidHasRapl(RyzentoshCPUPlatform::cpuidEdx(0x80000007)) &&
	    RyzentoshCPUPlatform::readMsrSafely(kMsrRaplPowerUnit, msr) && power.configure(msr) &&
	    RyzentoshCPUPlatform::readMsrSafely(kMsrPkgEnergyStatus, msr)) {
		havePower = true;
	} else {
		RCPU_LOG("start: RAPL package energy unavailable, PCPT not published");
	}

	if (!haveTemp && !havePower) {
		cleanup();
		IOService::stop(provider);
		return false;
	}

	workLoop = IOWorkLoop::workLoop();
	timer = IOTimerEventSource::timerEventSource(this, [](OSObject *owner, IOTimerEventSource *) {
		if (auto self = OSDynamicCast(RyzentoshCPU, owner))
			self->refresh();
	});
	if (!workLoop || !timer || workLoop->addEventSource(timer) != kIOReturnSuccess) {
		RCPU_LOG("start: work loop or timer unavailable");
		cleanup();
		IOService::stop(provider);
		return false;
	}

	detectCcds();

	gPluginStorage.product = xStringify(PRODUCT_NAME);
	gPluginStorage.version = parseModuleVersion(xStringify(MODULE_VERSION));
	gPluginStorage.apiver = VirtualSMCAPI::Version;
	gPlugin = &gPluginStorage;
	// VirtualSMC expects a plugin's keys in ascending key order: 'PCPT' < 'TCXc'. The initial bytes are never served
	// (PCPT is "not readable" until pcptValid; TCXc's cache starts at "can't be read").
	bool addedPower = false, addedTemp = false;
	if (havePower) {
		uint8_t zero[2] = {0, 0};
		addedPower = addCachedKey(RyzentoshCPUKeys::kKeyPCPT, SmcKeyTypeSpa5,
		                          SMC_KEY_ATTRIBUTE_READ | SMC_KEY_ATTRIBUTE_PRIVATE_WRITE, zero, CachedKey::Field::PCPT);
	}
	if (haveTemp) {
		uint8_t cant[2];
		storeBigEndian16(cant, kSp78CantBeRead);
		addedTemp = addCachedKey(RyzentoshCPUKeys::kKeyTCXc, SmcKeyTypeSp78,
		                         SMC_KEY_ATTRIBUTE_READ | SMC_KEY_ATTRIBUTE_PRIVATE_WRITE, cant, CachedKey::Field::TCXc);
	}
	if (!addedPower && !addedTemp) {
		RCPU_LOG("start: no key could be added");
		cleanup();
		IOService::stop(provider);
		return false;
	}
	if (havePower != addedPower || haveTemp != addedTemp)
		RCPU_LOG("start: a key couldn't be added; serving the rest");
	snprintf(servedKeys, sizeof(servedKeys), "%s%s%s", addedPower ? "PCPT" : "", addedPower && addedTemp ? " " : "",
	         addedTemp ? "TCXc" : "");

	// Re-baseline the power meter on every wake: the energy counter's value across S3 is not defined, and a counter
	// that came back above the old baseline would give a plausible but wrong first window.
	powerNotifier = registerPrioritySleepWakeInterest(powerEvent, this, nullptr);
	if (!powerNotifier && addedPower)
		RCPU_LOG("start: no sleep/wake notifications; PCPT may be wrong for one window after a wake");

	setOwner(cache, this);

	// First reading, on the work loop like every later one. It sets the power baseline and arms the follow-up that
	// makes the first window; the keys are submitted to VirtualSMC after it (or now, when there is no power key).
	workLoop->runAction([](OSObject *target, void *, void *, void *, void *) -> IOReturn {
		static_cast<RyzentoshCPU *>(target)->refresh();
		return kIOReturnSuccess;
	}, this);

	registerService();
	return true;
}

void RyzentoshCPU::submitKeys() {
	// Runs on the work loop, once (RefreshSequencer). If VirtualSMC is already published, the handler runs now.
	vsmcNotifier = VirtualSMCAPI::registerHandler(vsmcPublished, this);
	if (!vsmcNotifier)
		RCPU_LOG("couldn't register for VirtualSMC; no keys are served");
}

bool RyzentoshCPU::vsmcPublished(void *target, void *, IOService *vsmc, IONotifier *) {
	auto self = static_cast<RyzentoshCPU *>(target);
	if (!self || !vsmc || !gPlugin || gSubmitted)
		return false;
	IOReturn ret = vsmc->callPlatformFunction(VirtualSMCAPI::SubmitPlugin, true, self, gPlugin, nullptr, nullptr);
	if (ret != kIOReturnSuccess) {
		RCPU_LOG("VirtualSMC refused the plugin: 0x%x", ret);
		return false;
	}
	gSubmitted = true;
	self->setProperty("SMCKeys", self->servedKeys);
	RCPU_LOG("serving %s through VirtualSMC", self->servedKeys);
	return true;
}

IOReturn RyzentoshCPU::powerEvent(void *target, void *, UInt32 messageType, IOService *, void *, vm_size_t) {
	if (messageType != kIOMessageSystemHasPoweredOn)
		return kIOReturnSuccess;
	auto self = static_cast<RyzentoshCPU *>(target);
	auto cache = RyzentoshCPUKeys::sharedCache();
	if (!self || !cache)
		return kIOReturnSuccess;
	auto s = RyzentoshCPUKeys::lockThreadSide(cache);
	if (cache->owner == self) {
		cache->wakePending = true;
		cache->pcptValid = false;
		// One refresh now that takes the new baseline (and arms its follow-up); an already-armed one does the same.
		if (!cache->refreshArmed)
			cache->refreshArmed = self->armRefreshLocked(kReadRefreshDelayMs);
	}
	RyzentoshCPUKeys::unlockThreadSide(cache, s);
	return kIOReturnSuccess;
}

bool RyzentoshCPU::armRefreshLocked(uint32_t delayMs) {
	return timer && timer->setTimeoutMS(delayMs) == kIOReturnSuccess;
}

bool RyzentoshCPU::armRefreshForReadLocked(uint64_t lastRefreshNs) {
	return armRefreshLocked(readRefreshDelayMs(lastRefreshNs, RyzentoshCPUPlatform::nowNs()));
}

void RyzentoshCPU::refresh() {
	auto cache = RyzentoshCPUKeys::sharedCache();
	if (!cache)
		return;

	auto s = RyzentoshCPUKeys::lockThreadSide(cache);
	bool woke = cache->wakePending;
	cache->wakePending = false;
	RyzentoshCPUKeys::unlockThreadSide(cache, s);
	if (woke)
		power.invalidate();

	uint32_t reg = 0;
	TempReading t = smnRead(kSmnThermalBase, reg) ? decodeTctl(reg) : TempReading {false, 0};

	uint64_t now = RyzentoshCPUPlatform::nowNs();
	auto outcome = PackagePowerMeter::Outcome::NotConfigured;
	uint64_t energy = 0;
	if (power.configured() && RyzentoshCPUPlatform::readMsrSafely(kMsrPkgEnergyStatus, energy))
		outcome = power.sample(static_cast<uint32_t>(energy), now);

	if (t.valid != lastTempValid) {
		RCPU_LOG("Tctl %s (SMN 0x%x)", t.valid ? "readable again" : "unreadable, TCXc reports 'can't be read'", reg);
		lastTempValid = t.valid;
	}

	auto step = sequencer.afterRefresh(outcome);

	s = RyzentoshCPUKeys::lockThreadSide(cache);
	cache->tcxc = t.valid ? encodeSp78(t.milliC) : kSp78CantBeRead;
	cache->pcptValid = power.hasValue();
	cache->pcpt = power.hasValue() ? encodeSpa5(power.milliwatts()) : 0;
	cache->lastRefreshNs = now;
	cache->refreshArmed = false;
	bool stopped = cache->owner != this;
	if (step.armFollowUp && !stopped) {
		cache->refreshArmed = armRefreshLocked(kFollowUpDelayMs);
		if (!cache->refreshArmed)
			step = sequencer.followUpNotArmed();
	}
	RyzentoshCPUKeys::unlockThreadSide(cache, s);

	if (step.submitNow && !stopped)
		submitKeys();
}

void RyzentoshCPU::cleanup() {
	// Timer first: removeEventSource() takes the work loop's gate, so no refresh() is running or can start after it,
	// and nothing can call submitKeys() concurrently with the notifier removal below.
	if (timer) {
		timer->cancelTimeout();
		if (workLoop)
			workLoop->removeEventSource(timer);
		OSSafeReleaseNULL(timer);
	}
	if (powerNotifier) {
		powerNotifier->remove();
		powerNotifier = nullptr;
	}
	if (vsmcNotifier) {
		vsmcNotifier->remove();
		vsmcNotifier = nullptr;
	}
	OSSafeReleaseNULL(workLoop);
	OSSafeReleaseNULL(pci);
	releaseUnsubmittedPlugin();
}

void RyzentoshCPU::stop(IOService *provider) {
	// Not expected in practice (the root complex never goes away and the kext refuses to unload), but defined: the
	// keys stay registered in VirtualSMC; TCXc reports "can't be read" and PCPT "not readable" instead of a frozen
	// value.
	if (auto cache = RyzentoshCPUKeys::sharedCache()) {
		auto s = RyzentoshCPUKeys::lockThreadSide(cache);
		if (cache->owner == this) {
			cache->owner = nullptr;
			cache->tcxc = kSp78CantBeRead;
			cache->pcptValid = false;
			cache->pcpt = 0;
			cache->refreshArmed = false;
		}
		RyzentoshCPUKeys::unlockThreadSide(cache, s);
	}
	cleanup();
	IOService::stop(provider);
}

void RyzentoshCPU::free() {
	cleanup();
	IOService::free();
}
