// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "RyzentoshCPU.h"
#include "SensorKeys.h"
#include "Platform.h"

#include "../model/SmcEncoding.h"
#include "../model/ZenThermal.h"

using namespace RyzentoshCPUModel;
using RyzentoshCPUKeys::CachedKey;

// IOPCIDevice is marked deprecated in favour of PCIDriverKit; see RyzentoshCPU.h for why this is a kext.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

OSDefineMetaClassAndStructors(RyzentoshCPU, IOService)

namespace {
// The plugin record VirtualSMC reads our keys from. Created once by the first successful start() and never freed
// (see SensorKeys.h). A second instance can't submit again.
VirtualSMCAPI::Plugin *gPlugin = nullptr;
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
} // namespace

IOService *RyzentoshCPU::probe(IOService *provider, SInt32 *score) {
	auto dev = OSDynamicCast(IOPCIDevice, provider);
	if (!dev)
		return nullptr;
	// Only the root complex of node 0: bus 0, device 0, function 0 (the device Linux's amd_node.c uses for SMN).
	if (dev->getBusNumber() != 0 || dev->getDeviceNumber() != 0 || dev->getFunctionNumber() != 0)
		return nullptr;
	if (!isZen(RyzentoshCPUPlatform::identifyCpu()))
		return nullptr;
	return IOService::probe(provider, score);
}

bool RyzentoshCPU::smnRead(uint32_t address, uint32_t &value) {
	// Index/data pair in the root complex's config space. Only refresh() (gated on our work loop) and start()
	// (before the timer exists) call this, so the pair is never used concurrently by us. Nothing else in macOS
	// uses it (ADR-0001 §3.3).
	pci->configWrite32(kSmnIndexOffset, address);
	value = pci->configRead32(kSmnDataOffset);
	return value != 0xFFFFFFFFu;
}

bool RyzentoshCPU::readMsr(uint32_t msr, uint64_t &value) {
	return RyzentoshCPUPlatform::readMsrSafely(msr, value);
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

	pci = OSDynamicCast(IOPCIDevice, provider);
	if (!pci || gPlugin) {
		RCPU_LOG("start: %s", pci ? "a plugin was already submitted" : "provider is not a PCI device");
		IOService::stop(provider);
		return false;
	}
	pci->retain();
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
	if (cpuidHasRapl(RyzentoshCPUPlatform::cpuidEdx(0x80000007)) && readMsr(kMsrRaplPowerUnit, msr) &&
	    power.configure(msr) && readMsr(kMsrPkgEnergyStatus, msr)) {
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

	gPlugin = new VirtualSMCAPI::Plugin {"RyzentoshCPU", parseModuleVersion("0.1.0"), VirtualSMCAPI::Version, {}, {}};
	if (!gPlugin) {
		cleanup();
		IOService::stop(provider);
		return false;
	}
	// VirtualSMC expects a plugin's keys in ascending key order: 'PCPT' < 'TCXc'.
	bool ok = true;
	if (havePower) {
		uint8_t zero[2] = {0, 0};
		ok &= addCachedKey(RyzentoshCPUKeys::kKeyPCPT, SmcKeyTypeSp96, SMC_KEY_ATTRIBUTE_READ, zero,
		                   CachedKey::Field::PCPT);
	}
	if (haveTemp) {
		uint8_t cant[2];
		storeBigEndian16(cant, kSp78CantBeRead);
		ok &= addCachedKey(RyzentoshCPUKeys::kKeyTCXc, SmcKeyTypeSp78,
		                   SMC_KEY_ATTRIBUTE_READ | SMC_KEY_ATTRIBUTE_PRIVATE_WRITE, cant, CachedKey::Field::TCXc);
	}
	if (!ok)
		RCPU_LOG("start: a key couldn't be added; serving the rest");

	IOSimpleLockLock(cache->lock);
	cache->owner = this;
	IOSimpleLockUnlock(cache->lock);

	// First reading now, in thread context (the timer isn't armed yet, so nothing runs concurrently). It also sets
	// the power baseline and schedules the single follow-up that makes the first power window.
	refresh();

	vsmcNotifier = VirtualSMCAPI::registerHandler(vsmcPublished, this);
	if (!vsmcNotifier) {
		RCPU_LOG("start: couldn't register for VirtualSMC");
		IOSimpleLockLock(cache->lock);
		cache->owner = nullptr;
		IOSimpleLockUnlock(cache->lock);
		cleanup();
		IOService::stop(provider);
		return false;
	}

	setProperty("SMCKeys", (havePower && haveTemp) ? "PCPT TCXc" : havePower ? "PCPT" : "TCXc");
	registerService();
	return true;
}

bool RyzentoshCPU::vsmcPublished(void *target, void *, IOService *vsmc, IONotifier *) {
	if (!target || !vsmc || !gPlugin)
		return false;
	IOReturn ret = vsmc->callPlatformFunction(VirtualSMCAPI::SubmitPlugin, true, target, gPlugin, nullptr, nullptr);
	if (ret != kIOReturnSuccess) {
		RCPU_LOG("VirtualSMC refused the plugin: 0x%x", ret);
		return false;
	}
	return true;
}

bool RyzentoshCPU::armRefreshLocked(uint32_t delayMs) {
	return timer && timer->setTimeoutMS(delayMs) == kIOReturnSuccess;
}

bool RyzentoshCPU::armRefreshForReadLocked(uint64_t lastRefreshNs) {
	uint64_t now = RyzentoshCPUPlatform::nowNs();
	uint64_t age = now > lastRefreshNs ? now - lastRefreshNs : 0;
	uint32_t delayMs = kReadRefreshDelayMs;
	if (lastRefreshNs != 0 && age < kMinRefreshIntervalNs)
		delayMs = static_cast<uint32_t>((kMinRefreshIntervalNs - age) / 1000000) + 1;
	return armRefreshLocked(delayMs);
}

void RyzentoshCPU::refresh() {
	auto cache = RyzentoshCPUKeys::sharedCache();
	if (!cache)
		return;

	uint32_t reg = 0;
	TempReading t = smnRead(kSmnThermalBase, reg) ? decodeTctl(reg) : TempReading {false, 0};

	uint64_t now = RyzentoshCPUPlatform::nowNs();
	auto outcome = PackagePowerMeter::Outcome::NotConfigured;
	uint64_t energy = 0;
	if (power.configured() && readMsr(kMsrPkgEnergyStatus, energy))
		outcome = power.sample(static_cast<uint32_t>(energy), now);

	if (t.valid != lastTempValid) {
		RCPU_LOG("Tctl %s (SMN 0x%x)", t.valid ? "readable again" : "unreadable, TCXc reports 'can't be read'", reg);
		lastTempValid = t.valid;
	}

	IOSimpleLockLock(cache->lock);
	cache->tcxc = t.valid ? encodeSp78(t.milliC) : kSp78CantBeRead;
	if (power.hasValue())
		cache->pcpt = encodeSp96(power.milliwatts());
	cache->lastRefreshNs = now;
	cache->refreshArmed = false;
	bool needWindow = outcome == PackagePowerMeter::Outcome::Baseline ||
	                  outcome == PackagePowerMeter::Outcome::Rejected;
	if (needWindow && !followUpPending && cache->owner) {
		followUpPending = true;
		cache->refreshArmed = armRefreshLocked(kFollowUpDelayMs);
	} else {
		followUpPending = false;
	}
	IOSimpleLockUnlock(cache->lock);
}

void RyzentoshCPU::cleanup() {
	if (vsmcNotifier) {
		vsmcNotifier->remove();
		vsmcNotifier = nullptr;
	}
	if (timer) {
		timer->cancelTimeout();
		if (workLoop)
			workLoop->removeEventSource(timer);
		OSSafeReleaseNULL(timer);
	}
	OSSafeReleaseNULL(workLoop);
	OSSafeReleaseNULL(pci);
}

void RyzentoshCPU::stop(IOService *provider) {
	// Not expected in practice (the root complex never goes away and the kext refuses to unload), but defined:
	// the keys stay registered in VirtualSMC and report "can't be read" / 0 W instead of a frozen value.
	if (auto cache = RyzentoshCPUKeys::sharedCache()) {
		IOSimpleLockLock(cache->lock);
		cache->owner = nullptr;
		cache->tcxc = kSp78CantBeRead;
		cache->pcpt = 0;
		cache->refreshArmed = false;
		IOSimpleLockUnlock(cache->lock);
	}
	cleanup();
	IOService::stop(provider);
}

void RyzentoshCPU::free() {
	cleanup();
	IOService::free();
}
