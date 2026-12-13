// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// kmod_info for every binary (the Makefile sets RCPU_BUNDLE_ID, MODULE_VERSION and RCPU_REFUSE_UNLOAD or
// RCPU_UNLOAD_GATE). IOKit C++ kexts start through libkmodc++'s _start/_stop (constructors, then personalities).
//
// RyzentoshCPU refuses the unload (_antimain fails, and libkmodc++'s _stop honours that): VirtualSMC keeps our key
// objects (and so our vtables and code) for the life of the system, the same reason VirtualSMC's own plugins refuse
// to stop. It also owns the machdep.ryzentosh sysctl parents, which the PlugIns' nodes hang under and which are never
// unregistered (RyzentoshCPUSysctl.cpp). The MCE block PlugIn holds no such references and unloads normally.
//
// RCPU_UNLOAD_GATE (the HV PlugIn, ADR-0004 §4.2, Architect ruling 4 on PR CPU#14): a runtime gate. The stop routine
// asks rcpu_hv_unload_allowed() (src/hv/HvAdapter.cpp), which refuses once hv_set_traps(HV_TASK_TRAP) was called:
// xnu's hv_release_traps isn't synchronised with traps running on other CPUs, so a registered table is never
// released. Before that (probe declined, or start() failed and was undone) the PlugIn unloads normally.

#include <mach/mach_types.h>

#define RCPU_STR_(x) #x
#define RCPU_STR(x) RCPU_STR_(x)

extern kern_return_t _start(kmod_info_t *info, void *data);
extern kern_return_t _stop(kmod_info_t *info, void *data);

#if RCPU_UNLOAD_GATE
extern int rcpu_hv_unload_allowed(void);
static kern_return_t gateUnload(kmod_info_t *info, void *data) {
	(void)info;
	(void)data;
	return rcpu_hv_unload_allowed() ? KERN_SUCCESS : KERN_FAILURE;
}
__private_extern__ kmod_stop_func_t *_antimain = gateUnload;
#elif RCPU_REFUSE_UNLOAD
static kern_return_t refuseUnload(kmod_info_t *info, void *data) {
	(void)info;
	(void)data;
	return KERN_FAILURE;
}
__private_extern__ kmod_stop_func_t *_antimain = refuseUnload;
#else
__private_extern__ kmod_stop_func_t *_antimain = 0;
#endif
__private_extern__ kmod_start_func_t *_realmain = 0;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;

// KMOD_EXPLICIT_DECL stringifies its name argument directly, which would give the literal "RCPU_BUNDLE_ID": one more
// macro level expands RCPU_BUNDLE_ID first. The Makefile checks each binary carries its own bundle id.
#define RCPU_KMOD_DECL(id, version, start, stop) KMOD_EXPLICIT_DECL(id, version, start, stop)
__attribute__((visibility("default"))) RCPU_KMOD_DECL(RCPU_BUNDLE_ID, RCPU_STR(MODULE_VERSION), _start, _stop)
