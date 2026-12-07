// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "RyzentoshCPU.h"
#include "SensorKeys.h"
#include "Platform.h"

#include <libkern/libkern.h>
#include <libkern/OSAtomic.h>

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
// initializer). Once VirtualSMC accepts it, it keeps the pointer for the life of the system (SensorKeys.h).
//
// Ownership: IOKit creates an instance for every host bridge the personality matches and frees the ones whose probe()
// declines, possibly while the real instance is mid-start on another thread. So only the instance that wins
// gPluginClaim (a compare-and-swap in start(), recorded in its ownsPlugin) ever touches gPlugin, the shared cache's
// owner field or gSubmitted; every other instance's free() touches no global. The owner empties an unsubmitted record
// when it stops and frees the claim, so a later instance can start cleanly. A submitted record is never released:
// VirtualSMC can't take a plugin back, and there is no second submission.
[[clang::require_constant_initialization]] VirtualSMCAPI::Plugin gPluginStorage {nullptr, 0, 0, {}, {}};
enum : UInt32 { kClaimFree = 0, kClaimOwned = 1, kClaimRetired = 2 };  // retired: submitted, then the owner stopped
volatile UInt32 gPluginClaim = kClaimFree;
VirtualSMCAPI::Plugin *gPlugin = nullptr;   // the owner's record; written only by the owner
bool gSubmitted = false;                    // written only in vsmcPublished() for the owner, read only by the owner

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
	if (!dev) {
		RCPU_LOG("start: provider is not a PCI device");
		IOService::stop(provider);
		return false;
	}
	if (!OSCompareAndSwap(kClaimFree, kClaimOwned, &gPluginClaim)) {
		// Either another instance owns the keys, or an earlier one submitted them and stopped: VirtualSMC can't take
		// a plugin back or accept it twice, so the keys stay with that submission (reporting "can't be read").
		RCPU_LOG("start: %s", gPluginClaim == kClaimRetired
		                          ? "the keys were submitted by an instance that has stopped; not serving again"
		                          : "another instance owns the keys");
		IOService::stop(provider);
		return false;
	}
	ownsPlugin = true;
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

	uint32_t reg = 0;
	TempReading t = smnRead(kSmnThermalBase, reg) ? decodeTctl(reg) : TempReading {false, 0};

	// The sleep check is in the meter: a change in the asleep-time total drops the window (PackagePower.h).
	auto clocks = RyzentoshCPUPlatform::readClocks();
	uint64_t now = clocks.nowNs;
	auto outcome = PackagePowerMeter::Outcome::NotConfigured;
	if (power.configured()) {
		uint64_t energy = 0;
		bool readOk = RyzentoshCPUPlatform::readMsrSafely(kMsrPkgEnergyStatus, energy);
		if (readOk != lastPowerReadOk) {
			RCPU_LOG("RAPL package energy %s", readOk ? "readable again" : "unreadable, PCPT reports 'not readable'");
			lastPowerReadOk = readOk;
		}
		if (!readOk) {
			// No frozen value: PCPT reads "not readable" until the counter reads again and a new window exists.
			power.drop();
			outcome = PackagePowerMeter::Outcome::TooSoon;   // nothing sampled; no follow-up for a failing MSR
		} else if (!clocks.reliable) {
			// Skipping keeps the baseline; a bad asleep total would cost two re-baselines (Platform.h).
			outcome = PackagePowerMeter::Outcome::TooSoon;
		} else {
			outcome = power.sample(static_cast<uint32_t>(energy), now, clocks.asleepNs);
		}
	}

	if (t.valid != lastTempValid) {
		RCPU_LOG("Tctl %s (SMN 0x%x)", t.valid ? "readable again" : "unreadable, TCXc reports 'can't be read'", reg);
		lastTempValid = t.valid;
	}

	auto step = sequencer.afterRefresh(outcome);

	auto s = RyzentoshCPUKeys::lockThreadSide(cache);
	// After stop() the cache keeps its "can't be read" markers: a refresh that was already running writes nothing.
	bool stopped = cache->owner != this;
	if (!stopped) {
		cache->tcxc = t.valid ? encodeSp78(t.milliC) : kSp78CantBeRead;
		cache->pcptValid = power.hasValue();
		cache->pcpt = power.hasValue() ? encodeSpa5(power.milliwatts()) : 0;
		cache->lastRefreshNs = now;
		cache->refreshArmed = false;
		if (step.armFollowUp) {
			cache->refreshArmed = armRefreshLocked(kFollowUpDelayMs);
			if (!cache->refreshArmed)
				step = sequencer.followUpNotArmed();
		}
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
	// remove() waits for a handler that is already running, so gSubmitted is final after this.
	if (vsmcNotifier) {
		vsmcNotifier->remove();
		vsmcNotifier = nullptr;
	}
	OSSafeReleaseNULL(workLoop);
	OSSafeReleaseNULL(pci);
	releasePlugin();
}

void RyzentoshCPU::releasePlugin() {
	// Only the owner; an instance that never won the claim (a declined or refused one) touches no global here.
	if (!ownsPlugin)
		return;
	ownsPlugin = false;
	if (gSubmitted) {
		// VirtualSMC holds the record now: it stays, and so does the claim, marked retired for the log in start().
		OSCompareAndSwap(kClaimOwned, kClaimRetired, &gPluginClaim);
		return;
	}
	if (gPlugin) {
		// KeyStorage is a Lilu evector: deinit() runs VirtualSMC's deleter on each key value, frees the array and
		// leaves the vector empty, ready for a later owner.
		gPlugin->data.deinit();
		gPlugin->dataHidden.deinit();
		gPlugin = nullptr;
	}
	OSCompareAndSwap(kClaimOwned, kClaimFree, &gPluginClaim);
}

void RyzentoshCPU::stop(IOService *provider) {
	// Not expected in practice (the root complex never goes away and the kext refuses to unload), but defined: the
	// keys stay registered in VirtualSMC; TCXc reports "can't be read" and PCPT "not readable" instead of a frozen
	// value. Under the work loop's gate, so no refresh() is in flight: none can submit after the owner is cleared.
	if (ownsPlugin && workLoop) {
		workLoop->runAction([](OSObject *target, void *, void *, void *, void *) -> IOReturn {
			static_cast<RyzentoshCPU *>(target)->retireCache();
			return kIOReturnSuccess;
		}, this);
	}
	cleanup();
	IOService::stop(provider);
}

void RyzentoshCPU::retireCache() {
	auto cache = RyzentoshCPUKeys::sharedCache();
	if (!cache)
		return;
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

void RyzentoshCPU::free() {
	cleanup();
	IOService::free();
}
