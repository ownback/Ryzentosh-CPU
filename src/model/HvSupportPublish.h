// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The kern.hv_support publish (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md §3.2, §3.2.1, §3.2.2, conditions
// 1-9). Pure logic over an abstract platform, host-testable, kernel-safe: no heap, no RTTI, no exceptions, no floating
// point, no static initializers. Every external call is a hook in HvPublishPlatform.
//
// The sequence, strictly in §3.2's order; every refusal comes before the store:
//  decode   hv_get_support's bytes match one accepted whole-function shape exactly; the address is the end of the
//           mov plus the sign-extended disp32 (condition 2)                                       -> else Shape
//  bounds   4-aligned, inside __DATA,__common from the in-memory header, slid by header - __TEXT vmaddr
//           (condition 3; slideSection and rangeHolds of KernelShape.h)                           -> else Bounds
//  step 1   vfs_rootvnode() is NULL; a vnode is released with vnode_put                           -> else RootMounted
//  step 2   both witnesses read 0: hv_get_support() and sysctlbyname("kern.hv_support")          -> else InitialValue
//  step 3   one sequentially consistent store of 1
//  step 4   both witnesses read 1                                       -> else store 0 back, ReadBack
//  step 5   vfs_rootvnode() is still NULL: HVSupportOrdered = true. A vnode (released) is not a refusal: the value
//           stays 1, HVSupportOrdered = false, one fault.
// Every refusal and the step-5 case log exactly one fault line; a clean publish logs none. vnode_put runs exactly once
// for every non-NULL vfs_rootvnode().
//
// Facts (§3.2): in 25G241 hv_get_support is the 12 bytes 55 48 89 e5 8b 05 <disp32> 5d c3 (push rbp; mov rbp,rsp;
// mov eax,[rip+disp32]; pop rbp; ret). The frameless form 8b 05 <disp32> c3 is the only other shape accepted.
// x86-64 (Intel SDM vol. 2 §2.2.1.6): a RIP-relative address is the end of the instruction plus the disp32.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "HvLog.h"

namespace RyzentoshCPUModel {

// ---- The decode (condition 2) -------------------------------------------------------------------------------------

constexpr uint32_t kHvSupportMaxShapeLength = 12;

// A whole function: every byte compared except the four at dispOffset, which hold the mov's disp32. The mov ends at
// dispOffset + 4.
struct HvSupportShape {
	const uint8_t *bytes;
	uint8_t length;       // 1..kHvSupportMaxShapeLength
	uint8_t dispOffset;   // dispOffset + 4 <= length
};

struct HvSupportShapes {
	HvSupportShape frame;
	HvSupportShape frameless;
};

inline constexpr uint8_t kHvSupportFrameBytes[12] = {0x55, 0x48, 0x89, 0xe5, 0x8b, 0x05, 0, 0, 0, 0, 0x5d, 0xc3};
inline constexpr uint8_t kHvSupportFramelessBytes[7] = {0x8b, 0x05, 0, 0, 0, 0, 0xc3};
// The release shapes. T16 (a) builds a copy with one byte of the frame form changed (§9).
inline constexpr HvSupportShapes kHvSupportShapes = {
	{kHvSupportFrameBytes, 12, 6},
	{kHvSupportFramelessBytes, 7, 2},
};

// code holds `available` readable bytes of hv_get_support at fnAddr. True, with *address set, only when the first
// shape.length bytes are exactly one of the two shapes (fewer bytes available is a refusal). On refusal *address is 0.
bool hvDecodeSupportAddress(const uint8_t *code, uint32_t available, uint64_t fnAddr, const HvSupportShapes &shapes,
                            uint64_t *address);

// ---- The witnesses (steps 2 and 4) --------------------------------------------------------------------------------

// One read through each witness.
struct HvSupportWitness {
	int32_t viaGetSupport;   // hv_get_support()
	bool sysctlOk;           // sysctlbyname("kern.hv_support") returned 0
	size_t sysctlLength;     // the length it reported
	int32_t viaSysctl;       // the value it read
};

// Agree: both read `expected`, and the sysctl succeeded with exactly sizeof(int32_t) bytes. Otherwise the first
// failure in this order.
enum class HvWitnessVerdict : uint8_t { Agree, GetSupportValue, SysctlError, SysctlLength, SysctlValue, Count };
HvWitnessVerdict hvCheckWitnesses(const HvSupportWitness &witness, int32_t expected);

// ---- The publish --------------------------------------------------------------------------------------------------

struct HvPublishPlatform {
	void *ctx;
	// The address RyzentoshCPUHV was linked against for hv_get_support, and a view of `length` bytes of kernel code
	// at an address (NULL if it can't be read: a Shape refusal).
	uint64_t (*hvGetSupportAddress)(void *ctx);
	const uint8_t *(*codeBytes)(void *ctx, uint64_t address, uint32_t length);
	// From _mh_execute_header: its address, the __TEXT vmaddr in it (getsegbynamefromheader), and the __DATA,__common
	// address and size (getsectdatafromheader). False if either isn't found: a Bounds refusal.
	bool (*commonSection)(void *ctx, uint64_t *headerAddr, uint64_t *textVmaddr, uint64_t *sectAddr,
	                      uint64_t *sectSize);
	// vfs_rootvnode(): NULL, or a vnode with an iocount that vnodePut releases.
	void *(*rootVnode)(void *ctx);
	void (*vnodePut)(void *ctx, void *vnode);
	// The two witnesses.
	int32_t (*hvGetSupport)(void *ctx);
	bool (*sysctlHvSupport)(void *ctx, int32_t *value, size_t *length);
	// The sequentially consistent 4-byte store (xchg), to an address the bounds check accepted.
	void (*store)(void *ctx, uint64_t address, int32_t value);
	// mach_absolute_time().
	uint64_t (*now)(void *ctx);
	void (*log)(void *ctx, const HvLogLine *line);
};

struct HvPublishResult {
	bool published;          // HVSupportPublished: kern.hv_support is 1
	bool ordered;            // HVSupportOrdered (only meaningful when published)
	HvPublishReason reason;  // HVSupportReason when !published, else None
	uint64_t address;        // the decoded address, 0 if the decode was refused
	uint64_t publishTime;    // now() right after the store, 0 if nothing stayed published
};

HvPublishResult hvPublishSupport(const HvPublishPlatform &platform, const HvSupportShapes &shapes);

} // namespace RyzentoshCPUModel
