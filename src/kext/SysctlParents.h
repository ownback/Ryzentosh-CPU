// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The handoff of the machdep.ryzentosh sysctl parents (docs/LLMs/INTERFACES.md, "sysctl"; review N1 of B1). The main
// kext owns the machdep.ryzentosh and machdep.ryzentosh.cpu nodes (RyzentoshCPUSysctl.cpp). A PlugIn never links the
// main kext (each PlugIn loads and links alone, without Lilu or VirtualSMC; make kclink, pm-alone), so it finds the
// parent at run time: it waits for the published RyzentoshCPUSysctl service and calls
//   callPlatformFunction(kRcpuSysctlCpuListFunction, false, &list, nullptr, nullptr, nullptr)
// which stores the machdep.ryzentosh.cpu children list (a `struct sysctl_oid_list *`) in `list`. The PlugIn sets its
// own node's oid_parent to it and registers the node; it never registers a parent itself.
//
// Lifetime: the main kext registers the parents once, never unregisters them, and refuses to unload, so the list
// outlives every child. A PlugIn that can unload must unregister its own children first.

#pragma once

// The IOService class that answers, published on IOResources once the parents are registered.
#define kRcpuSysctlServiceClass "RyzentoshCPUSysctl"
// The platform function: param1 is a `struct sysctl_oid_list **`; returns kIOReturnSuccess and stores the list.
#define kRcpuSysctlCpuListFunction "RyzentoshCPUSysctlCpuList"
