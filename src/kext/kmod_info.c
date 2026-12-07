// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The kext's kmod_info. IOKit C++ kexts start through libkmodc++'s _start/_stop (constructors, then personalities).
// _antimain refuses the unload: VirtualSMC keeps our key objects (and so our vtables and code) for the life of the
// system, the same reason VirtualSMC's own plugins refuse to stop.

#include <mach/mach_types.h>

extern kern_return_t _start(kmod_info_t *info, void *data);
extern kern_return_t _stop(kmod_info_t *info, void *data);

static kern_return_t refuseUnload(kmod_info_t *info, void *data) {
	(void)info;
	(void)data;
	return KERN_FAILURE;
}

__private_extern__ kmod_start_func_t *_realmain = 0;
__private_extern__ kmod_stop_func_t *_antimain = refuseUnload;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;

__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL(com.ryzentosh.cpu, "0.1.0", _start, _stop)
