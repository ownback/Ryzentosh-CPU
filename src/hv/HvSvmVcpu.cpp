// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A vCPU on SVM: its objects and the run loop (HvSvmVcpu.h; ADR-0004 §4.7-§4.10; criterion 4; M2b items 2d2, 2d3).
// Every decision comes from the model (src/model/Hv*.h); this file only does what needs the CPU or the kernel.
//
// One run trap:
//  1. Interrupts on. Single fetch from the shared RW slot (§4.9): the dirty slot-cache words (controls checked against
//     the capability words; slots 81..92 are read-only), the register file (GPRs, CR2, DR0-3, DR6, TPR, XCR0 through
//     the O14 rule), under pending 0x4 the MSR cache (HvMsrCache.h: STAR, LSTAR, CSTAR, SFMASK, KERNEL_GS_BASE into
//     the VMCB save area, TSC_AUX and SPEC_CTRL; a value WRMSR/VMLOAD would refuse fails entry with 0x80000022) and,
//     when the client changed it, the FP image, copied, header-fixed and checked before it can reach XRSTOR. The TSC
//     (HvTsc.h): a vm_sync_tsc the vCPU doesn't hold, else a set_tsc_relative request (pending 0x100, rw+0xc78), else
//     the VM's zero point. The run's time stops (HvDeadline.h) arm the vCPU's thread_call.
//  2. Each iteration: the VMCB control area is rebuilt from the model (HvSvmControls.h, never client state) and the
//     save area from the slots (HvVmcsState.h). Then, with interrupts off: SVM on this CPU (HvSvmCpu.h); the CPU's bit
//     in the VM's guest mask and inGuestCpu published (seq_cst) before the space's NPT generation, the kick bit, the
//     AST and the deadline flag are read (the handshakes of §4.7 and §4.8: a remover, a kicker or the deadline callout
//     either is seen here or sees the CPU and interrupts it); the ASID (HvNpt.h); TSC_OFFSET from the clock commpage
//     (a resume shows up at the next entry; a sync published meanwhile is taken first); FLUSH_CMD when mitigation 0x01
//     is on; host XCR0, XSAVE host, the guest image with the kernel-held PKRU, the exact guest XCR0; host DR6/DR7 (and
//     DR0-3 when the guest owns them); the hand swaps (HvMsr.h: TSC_AUX always, SPEC_CTRL without V_SPEC_CTRL);
//     VMRUN (HvSvmRun.S: CLGI ... STGI, the host IF set only inside the GIF-clear window). After #VMEXIT, still with
//     interrupts off: the hand swaps back, the guest TSC at the exit, #MC re-raised
//     with INT 18, DRs back, the return-stack buffer refilled, the guest FP state saved and PKRU taken back and zeroed,
//     the host FP state and XCR0 back; the CPU's bit cleared; interrupts restored. Only then is the exit handled, so a
//     physical interrupt or NMI that ended the run reaches the host's IDT first (§4.8, O22). No lock, no fault and no
//     allocation with interrupts off.
//  3. The exit (HvExit.h): the slots read back, the exit information written to slots 81..91, and the kernel-resolved
//     set exactly (criterion 4): exit 1 under run_until unless an AST or the kick bit is pending, MOV-DR (emulated), an
//     NPT fault under run_until that loaded the page, the deadline/timer before it passed; plus what never reaches a VMX
//     client: the forced #DB/#AC re-injected, #UD and the AMD-only instructions as #UD (ruling 3), INVPCID and RDTSCP as
//     #UD without their enable, host NMI/SMI/INIT/#MC, a CR0/CR4 write that changes no owned bit, the IRET that ends an
//     injected NMI. Everything else goes to user space with HV_SUCCESS; going there clears the kick bit and writes the
//     slot cache (every slot 1..92 valid, 92 the TSC offset, also at rw+0xc70 with the guest TSC at the exit at
//     rw+0xc68), the register file, the MSR cache and store list (HvMsrCache.h), the FP image
//     (RW and RO areas, PKRU scrubbed) and the RO exit reason.
// Design, not RE (decisions recorded in STATE.md for the Architect): a kick, an AST or a passed deadline found before
// VMRUN reports its exit without entering (AppleHV enters and exits at once; the guest runs no instruction either
// way, and an event the client set to inject stays pending); a control slot outside the capability words, or an FP
// image that fails the check, makes the run return HV_ERROR; NMI-window exiting reports exit 8 at the first entry with
// no NMI blocking (blocking is tracked from the NMIs this backend injects until the guest's IRET), not after a
// single-stepped IRET (ADR §4.8 steps 3-4 remain); the run loop needs NPT, NRIP save and XSAVE.

#include "HvSvmVcpu.h"

#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/hv_support.h>
#include <kern/thread_call.h>

#include "../kext/Platform.h"
#include "../model/HvDeadline.h"
#include "../model/HvExit.h"
#include "../model/HvFpu.h"
#include "../model/HvGuestWalk.h"
#include "../model/HvMitigations.h"
#include "../model/HvMsr.h"
#include "../model/HvMsrCache.h"
#include "../model/HvNpt.h"
#include "../model/HvPio.h"
#include "../model/HvSvmControls.h"
#include "../model/HvTpr.h"
#include "../model/HvTraps.h"
#include "../model/HvTsc.h"
#include "../model/HvVmcb.h"
#include "../model/HvVmcsState.h"
#include "../model/HvXcr0.h"
#include "HvCore.h"
#include "HvSvmCpu.h"

using namespace RyzentoshCPUModel;
using namespace RyzentoshCPUModel::hvslot;

// Exported, without a public prototype (KDK symbol sets, 25G241): ml_set_interrupts_enabled (com.apple.kpi.libkern),
// cpu_number (com.apple.kpi.unsupported), mp_cpus_kick (com.apple.kpi.private; KDK disassembly: takes x86_topo_lock,
// sends the KICK IPI to each running CPU in the mask, waits for nothing).
extern "C" {
boolean_t ml_set_interrupts_enabled(boolean_t enable);
int cpu_number(void);
void mp_cpus_kick(uint64_t cpus);
void rcpu_hv_svm_vmrun(RyzentoshCPUModel::HvGuestGprs *regs, uint64_t guestVmcbPa, uint64_t hostVmcbPa);
}

#define RCPU_HV_LOG(fmt, ...) os_log(logHandle(), "RyzentoshCPUHV: " fmt, ##__VA_ARGS__)

// HvSvmRun.S's offsets.
static_assert(offsetof(HvGuestGprs, rbx) == 0 && offsetof(HvGuestGprs, rcx) == 8 && offsetof(HvGuestGprs, rdx) == 16,
              "G_RBX G_RCX G_RDX");
static_assert(offsetof(HvGuestGprs, rsi) == 24 && offsetof(HvGuestGprs, rdi) == 32 && offsetof(HvGuestGprs, rbp) == 40,
              "G_RSI G_RDI G_RBP");
static_assert(offsetof(HvGuestGprs, r8) == 48 && offsetof(HvGuestGprs, r12) == 80 && offsetof(HvGuestGprs, r15) == 104,
              "G_R8 .. G_R15");

namespace RcpuHv {

struct HvSvmState {
	IOBufferMemoryDescriptor *vmcbMd;
	IOBufferMemoryDescriptor *hostMd;
	IOBufferMemoryDescriptor *msrpmMd;
	vmcb::Vmcb *vmcb;
	uint64_t vmcbPa;
	uint64_t hostPa;
	uint8_t *msrpm;
	uint64_t msrpmPa;
	uint8_t *hostFp;    // gFpBytes, 64-byte aligned
	uint8_t *guestFp;   // the guest's image, PKRU scrubbed outside the run window
	uint8_t *stageFp;   // the client's image, copied once
	thread_call_t timer;
	HvGuestGprs gprs;
	HvAsidVcpu asid;
	uint64_t epoch;
	uint64_t cr2;
	uint64_t rax;
	uint64_t tpr;        // the register file's TPR at the last entry
	uint64_t xcr0;       // the guest's, validated (HvXcr0.h)
	uint64_t pkru;       // kernel-held (§4.9)
	uint64_t tscOffset;       // the VMCB TSC_OFFSET of the last entry (slot 92, rw+0xc70)
	uint64_t tscRelative;     // guest TSC = hv_tsc_clock() + tscRelative (HvTsc.h)
	uint64_t tscAppliedGen;   // the VM's sync generation this vCPU holds
	uint64_t tscLastExit;     // the guest TSC right after the last #VMEXIT (rw+0xc68)
	bool tscSet;              // tscRelative chosen (else the VM's zero point at the first run)
	RyzentoshCPUModel::HvMsrState msrs;    // managed set and native access (thread traps 3/4/10)
	RyzentoshCPUModel::HvMsrHeld msr;      // indices 1..7: STAR..KERNEL_GS_BASE (VMCB), TSC_AUX, SPEC_CTRL
	uint32_t msrLoadFail;                  // this run's pending-0x4 refusal (an index), 0 if none
	uint32_t swapCount;                    // the hand swaps of this run (hvMsrManualSwapList)
	uint32_t swapMsr[4];
	uint32_t swapIdx[4];
	HvRunStop stop;
	volatile int32_t inGuestCpu;   // -1 outside guest mode
	volatile uint8_t deadlineHit;
};

namespace {

// ---- CPU facts (svmRunInit) -----------------------------------------------------------------------------------------

constexpr uint32_t kMaxCpus = 64;   // the guest masks are 64 bits wide; cpu_number() >= 64 can't run a guest
constexpr uint32_t kIopmBytes = 3 * 4096;
constexpr uint32_t kSvmFeatLbrVirt = 1u << 1, kSvmFeatVSpecCtrl = 1u << 20;
constexpr uint64_t kVirtExtLbr = 1;
constexpr uint32_t kIntCtlVIrq = 1u << 8, kIntCtlVIgnTpr = 1u << 20, kIntCtlVIntrPrioShift = 16;
constexpr uint64_t kCr0Ts = 1ull << 3;
constexpr uint32_t kVmxProcNmiWindowBit = 1u << 22;
constexpr uint32_t kVmxNmiWindowReason = 8, kVmxInvalidState = kVmxEntryFailure | 33, kVmxInvpcidReason = 58;
constexpr uint32_t kMsrFlushCmdL1d = 1;
constexpr uint64_t kSvmExitIretCode = 0x74, kSvmExitSmiCode = 0x62, kSvmExitInitCode = 0x63;
constexpr uint64_t kSvmExitCr0Write = 0x10, kSvmExitCr4Write = 0x14, kSvmExitCr8Write = 0x18;
constexpr uint32_t kExcDb = 1, kExcUd = 6, kExcAc = 17;
constexpr uint64_t kInterruptibilityNmi = 1u << 3, kInterruptibilityMovSs = 1u << 1;
constexpr uint64_t kCr4De = 1ull << 3;

bool gReady;
uint64_t gTscHz;
uint32_t gAsidCount;
uint32_t gSvmFeatures;
uint32_t gFpBytes;
bool gPkru;
uint32_t gPkruOffset;
uint32_t gMxcsrMask;
uint64_t gGuestXcr0Mask;
IOBufferMemoryDescriptor *gIopmMd;
uint64_t gIopmPa;
HvAsidCpu gAsidCpu[kMaxCpus];   // touched only with interrupts off, on its own CPU
HvMsrAllIds gMsrIds;            // msr_all_ids on this CPU (HvMsr.h)
HvMsrHw gMsrHw;
HvMsrLoadRules gMsrRules;

// ---- Instructions ---------------------------------------------------------------------------------------------------

inline uint64_t rdmsr(uint32_t msr) {
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return static_cast<uint64_t>(hi) << 32 | lo;
}

inline void wrmsr(uint32_t msr, uint64_t v) {
	__asm__ volatile("wrmsr" : : "c"(msr), "a"(static_cast<uint32_t>(v)), "d"(static_cast<uint32_t>(v >> 32))
	                 : "memory");
}

inline uint64_t rdtsc() {
	uint32_t lo, hi;
	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return static_cast<uint64_t>(hi) << 32 | lo;
}

// The VMCB TSC_OFFSET for this vCPU now (HvTsc.h): from the commpage, so a resume shows up at the next entry.
uint64_t tscOffsetNow(const HvSvmState *s) {
	uint64_t base = 0, last = 0;
	(void)clockRead(&base, &last);
	return hvTscOffset(base, last, s->tscRelative);
}

// A vm_sync_tsc this vCPU doesn't hold yet (lock-free; a sync being published is taken at the next entry).
void tscTakeSync(HvVm *vm, HvSvmState *s) {
	HvTscSync sync = {};
	if (vm->tscSync.readUnlessPublishing(&sync) && sync.generation != s->tscAppliedGen) {
		s->tscRelative = sync.relative;
		s->tscAppliedGen = sync.generation;
		s->tscSet = true;
	}
}

inline uint64_t xgetbv0() {
	uint32_t lo, hi;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	return static_cast<uint64_t>(hi) << 32 | lo;
}

inline void xsetbv0(uint64_t v) {
	__asm__ volatile("xsetbv" : : "c"(0), "a"(static_cast<uint32_t>(v)), "d"(static_cast<uint32_t>(v >> 32))
	                 : "memory");
}

inline void xsave(void *area, uint64_t mask) {
	__asm__ volatile("xsave64 (%0)" : : "r"(area), "a"(static_cast<uint32_t>(mask)),
	                 "d"(static_cast<uint32_t>(mask >> 32)) : "memory");
}

inline void xrstor(const void *area, uint64_t mask) {
	__asm__ volatile("xrstor64 (%0)" : : "r"(area), "a"(static_cast<uint32_t>(mask)),
	                 "d"(static_cast<uint32_t>(mask >> 32)) : "memory");
}

inline uint64_t readCr0() {
	uint64_t v;
	__asm__ volatile("mov %%cr0, %0" : "=r"(v));
	return v;
}

inline void writeCr0(uint64_t v) { __asm__ volatile("mov %0, %%cr0" : : "r"(v) : "memory"); }

#define RCPU_DR_RW(n)                                                                                                  \
	inline uint64_t readDr##n() {                                                                                      \
		uint64_t v;                                                                                                    \
		__asm__ volatile("mov %%dr" #n ", %0" : "=r"(v));                                                              \
		return v;                                                                                                      \
	}                                                                                                                  \
	inline void writeDr##n(uint64_t v) { __asm__ volatile("mov %0, %%dr" #n : : "r"(v) : "memory"); }
RCPU_DR_RW(0)
RCPU_DR_RW(1)
RCPU_DR_RW(2)
RCPU_DR_RW(3)
RCPU_DR_RW(6)
RCPU_DR_RW(7)
#undef RCPU_DR_RW

// Overwrites the return-stack buffer with harmless entries after #VMEXIT (32 calls, each to a speculation trap).
inline void fillRsb() {
	__asm__ volatile("mov $16, %%ecx\n"
	                 "1: call 2f\n"
	                 "3: pause\n lfence\n jmp 3b\n"
	                 "2: call 4f\n"
	                 "5: pause\n lfence\n jmp 5b\n"
	                 "4: dec %%ecx\n"
	                 "jnz 1b\n"
	                 "add $256, %%rsp\n"
	                 :
	                 :
	                 : "ecx", "memory", "cc");
}

inline void raiseMc() { __asm__ volatile("int $0x12" : : : "memory"); }

uint64_t load64(const uint8_t *p) {
	uint64_t v;
	__builtin_memcpy(&v, p, 8);
	return v;
}

void store64(uint8_t *p, uint64_t v) { __builtin_memcpy(p, &v, 8); }

uint64_t *rwWord(HvVcpu *v, uint32_t off) { return reinterpret_cast<uint64_t *>(v->rw + off); }

// ---- Allocation -----------------------------------------------------------------------------------------------------

IOBufferMemoryDescriptor *contiguous(uint32_t bytes, uint64_t *pa, uint8_t fill) {
	IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
		kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone, bytes,
		0x000FFFFFFFFFF000ull);
	if (md == nullptr)
		return nullptr;
	IOByteCount len = 0;
	*pa = md->getPhysicalSegment(0, &len, kIOMemoryMapperNone);
	if (*pa == 0 || len < bytes) {
		md->release();
		return nullptr;
	}
	__builtin_memset(md->getBytesNoCopy(), fill, bytes);
	return md;
}

void timerFire(thread_call_param_t p0, thread_call_param_t) {
	HvSvmState *s = static_cast<HvSvmState *>(p0);
	__atomic_store_n(&s->deadlineHit, static_cast<uint8_t>(1), __ATOMIC_SEQ_CST);
	const int32_t cpu = __atomic_load_n(&s->inGuestCpu, __ATOMIC_SEQ_CST);
	if (cpu >= 0 && static_cast<uint32_t>(cpu) < kMaxCpus)
		mp_cpus_kick(1ull << cpu);
}

// ---- The run ---------------------------------------------------------------------------------------------------------

enum class Step : uint8_t { Resume, ToUser, Error };

struct RunCtx {
	HvVcpu *v;
	HvSvmState *s;
	HvSpaceMem *space;
	bool until;
};

// A guest GPR by its encoding (0 RAX .. 15 R15).
uint64_t *gprRef(RunCtx &c, uint32_t n) {
	HvGuestGprs &g = c.s->gprs;
	uint64_t *const map[16] = {&c.s->rax, &g.rcx, &g.rdx, &g.rbx, &c.v->vmcs[kRsp], &g.rbp, &g.rsi, &g.rdi,
	                           &g.r8, &g.r9, &g.r10, &g.r11, &g.r12, &g.r13, &g.r14, &g.r15};
	return map[n & 15];
}

void injectException(uint64_t *vmcs, uint32_t vector, bool hasError, uint32_t error) {
	vmcs[kEntryIntrInfo] = kVmxIntrValid | kVmxIntrTypeHwException << 8 | (hasError ? kVmxIntrErrorCode : 0u) | vector;
	vmcs[kEntryExcError] = error;
}

// #UD as on Intel (ruling 3): exit 0 vector 6 when the client's exception bitmap has it, else injected.
Step undefinedOpcode(RunCtx &c, HvVmxExit &x) {
	if (((c.v->vmcs[kExceptionBitmap] >> kExcUd) & 1) != 0) {
		x = {kVmxExceptionNmi, 0, 0, kVmxIntrValid | kVmxIntrTypeHwException << 8 | kExcUd, 0, 0, 0};
		return Step::ToUser;
	}
	injectException(c.v->vmcs, kExcUd, false, 0);
	return Step::Resume;
}

bool readGuest64(void *space, uint64_t gpa, uint64_t *out) {
	return memRead(static_cast<HvSpaceMem *>(space), gpa, out, sizeof *out);
}

// A #UD intercept outside event delivery (2d4, ruling 3): VMCALL (0F 01 C1, #UD on AMD) is exit 18 whatever the
// client's exception bitmap says; anything else is undefinedOpcode's. The bytes at RIP go through the guest's own
// tables (HvGuestWalk.h) to pinned memory, one byte at a time (they may straddle a page); what can't be read ends the
// fetch, and a short fetch isn't VMCALL.
Step udIntercept(RunCtx &c, HvVmxExit &x) {
	const uint64_t *vmcs = c.v->vmcs;
	const HvWalkRegs regs = {vmcs[kCr0], vmcs[kCr3], vmcs[kCr4], vmcs[kEfer]};
	const bool code64 = (vmcs[kEfer] & kEferLma) != 0 && (vmcs[kAccessRights + 1] & (1u << 13)) != 0;
	const uint64_t linear = hvInstructionLinear(vmcs[kBase + 1], vmcs[kRip], code64);
	uint8_t bytes[kHvVmcallLength] = {};
	uint32_t n = 0;
	for (; n < kHvVmcallLength; n++) {
		uint64_t gpa = 0;
		if (!hvGuestLinearToGpa(regs, linear + n, c.space, readGuest64, &gpa) || !memRead(c.space, gpa, &bytes[n], 1))
			break;
	}
	const bool client = ((vmcs[kExceptionBitmap] >> kExcUd) & 1) != 0;
	if (hvUdAction(false, bytes, n, client) == HvUdAction::Vmcall) {
		x = {kVmxVmcall, 0, 0, 0, 0, kHvVmcallLength, 0};
		return Step::ToUser;
	}
	return undefinedOpcode(c, x);
}

// MOV to CR0/CR4 under a guest/host mask: VMX exits only when an owned bit would change (Intel SDM vol. 3 §26.1.3).
Step crWrite(RunCtx &c, const vmcb::Control &ctl, uint32_t cr, HvVmxExit &x) {
	if ((gSvmFeatures & vmcb::kSvmFeatDecodeAssists) == 0 || (ctl.exitInfo1 >> 63) == 0)
		return Step::ToUser;
	uint64_t *vmcs = c.v->vmcs;
	const uint64_t value = *gprRef(c, static_cast<uint32_t>(ctl.exitInfo1 & 0xF));
	const uint32_t regSlot = cr == 0 ? kCr0 : kCr4, maskSlot = cr == 0 ? kCr0Mask : kCr4Mask;
	const uint32_t shadowSlot = cr == 0 ? kCr0Shadow : kCr4Shadow;
	const uint64_t mask = vmcs[maskSlot];
	if (((value ^ vmcs[shadowSlot]) & mask) != 0)
		return Step::ToUser;
	vmcs[regSlot] = (vmcs[regSlot] & mask) | (value & ~mask);
	vmcs[kRip] = ctl.nextRip;
	__atomic_store_n(&c.v->flushRequested, static_cast<uint8_t>(1), __ATOMIC_RELEASE);
	(void)x;
	return Step::Resume;
}

// MOV to CR8 under the TPR shadow with a non-zero threshold (the only case HvSvmControls intercepts it with the
// shadow on): the TPR takes the class, RIP advances, and exit 43 follows when the class is below the threshold
// (trap-like, as on VMX; HvTpr.h). Without the shadow the write is the client's CR-access exit.
Step cr8Write(RunCtx &c, const vmcb::Control &ctl, HvVmxExit &x) {
	uint64_t *vmcs = c.v->vmcs;
	if ((vmcs[kProc] & kVmxProcTprShadow) == 0 || (gSvmFeatures & vmcb::kSvmFeatDecodeAssists) == 0 ||
	    (ctl.exitInfo1 >> 63) == 0)
		return Step::ToUser;
	c.s->tpr = hvTprFromCr8(*gprRef(c, static_cast<uint32_t>(ctl.exitInfo1 & 0xF)));
	vmcb::Control &live = c.s->vmcb->control;   // publish reads V_TPR back (hvTprAfterExit)
	live.intCtl = (live.intCtl & ~vmcb::kIntCtlVTprMask) | hvVTprForEntry(c.s->tpr);
	vmcs[kRip] = ctl.nextRip;
	if (hvTprBelowThreshold(c.s->tpr, vmcs[kTprThreshold])) {
		x = {kVmxTprBelowThreshold, 0, 0, 0, 0, 0, 0};
		return Step::ToUser;
	}
	return Step::Resume;
}

// MOV-DR, always resolved (AppleHV handle_exit): DR0-3 and DR6 are the kernel's, DR7 the slot's; DR4/5 alias 6/7
// without CR4.DE and raise #UD with it.
Step movDr(RunCtx &c, const vmcb::Control &ctl, HvVmxExit &x) {
	uint64_t *vmcs = c.v->vmcs;
	const bool write = ctl.exitCode >= kSvmExitDrWrite;
	uint32_t dr = static_cast<uint32_t>(ctl.exitCode & 0xF);
	if (dr == 4 || dr == 5) {
		if ((vmcs[kCr4] & kCr4De) != 0)
			return undefinedOpcode(c, x);
		dr += 2;
	}
	if (dr > 7 || (gSvmFeatures & vmcb::kSvmFeatDecodeAssists) == 0)
		return Step::ToUser;
	uint64_t *gpr = gprRef(c, static_cast<uint32_t>(ctl.exitInfo1 & 0xF));
	uint64_t *target = dr < 4 ? &c.v->drs[dr] : dr == 6 ? &c.v->drs[4] : &vmcs[kDr7];
	if (write)
		*target = dr == 6 ? (*gpr & 0xFFFFFFFFull) | 0xFFFF0FF0ull : dr == 7 ? (*gpr & 0xFFFFFFFFull) | 0x400 : *gpr;
	else
		*gpr = *target;
	vmcs[kRip] = ctl.nextRip;
	return Step::Resume;
}

// The kernel-resolved set (criterion 4) and what never reaches a VMX client.
Step handleExit(RunCtx &c, const vmcb::Control &ctl, HvVmxExit &x, uint64_t now) {
	uint64_t *vmcs = c.v->vmcs;
	HvVm *vm = c.v->vm;
	const uint64_t code = ctl.exitCode;
	const uint64_t kickBit = 1ull << c.v->id;
	HvExitContext ec = {};
	ec.runUntil = c.until;

	if (code == kSvmExitIntr || code == kSvmExitNmi) {
		// A host interrupt or NMI (taken through the host's IDT already). The deadline callout ends up here too.
		if (__atomic_exchange_n(&c.s->deadlineHit, static_cast<uint8_t>(0), __ATOMIC_SEQ_CST) != 0 &&
		    hvRunStopCheck(c.s->stop, now) != HvStopVerdict::Run) {
			x = {kVmxPreemptionTimer, 0, 0, 0, 0, 0, 0};
			return Step::ToUser;
		}
		x = {kVmxExternalInterrupt, 0, 0, 0, 0, 0, 0};
		ec.astPending = hv_ast_pending() != 0;
		ec.kickPending = (__atomic_load_n(&vm->kickMask, __ATOMIC_SEQ_CST) & kickBit) != 0;
		const HvExitDecision d = hvDecideExit(kVmxExternalInterrupt, ec);
		return d.action == HvExitAction::Resume ? Step::Resume : Step::ToUser;
	}
	if (code == kSvmExitSmiCode || code == kSvmExitInitCode || code == kSvmExitException + 18)
		return Step::Resume;   // the host's (an #MC was re-raised before interrupts came back)
	if (code == kSvmExitIretCode) {
		// The guest's IRET from an NMI this backend injected: blocking ends once it retires (the intercept is off at
		// the next entry, so the IRET runs natively).
		vmcs[kInterruptibility] &= ~kInterruptibilityNmi;
		return Step::Resume;
	}
	if (hvSvmExitIsAmdOnly(code))
		return undefinedOpcode(c, x);
	if (code == kSvmExitInvpcid) {
		const bool enabled = (vmcs[kProc] & kVmxProcSecondary) != 0 && (vmcs[kProc2] & kVmxProc2Invpcid) != 0;
		if (!enabled)
			return undefinedOpcode(c, x);
		x.reason = kVmxInvpcidReason;
		return Step::ToUser;
	}
	if (code == kSvmExitRdtscp) {
		const bool enabled = (vmcs[kProc] & kVmxProcSecondary) != 0 && (vmcs[kProc2] & kVmxProc2Rdtscp) != 0;
		return enabled ? Step::ToUser : undefinedOpcode(c, x);
	}
	if (code >= kSvmExitException && code <= kSvmExitException + 31) {
		const uint32_t vector = static_cast<uint32_t>(code - kSvmExitException);
		const bool client = ((vmcs[kExceptionBitmap] >> vector) & 1) != 0;
		const bool delivering = (ctl.exitIntInfo & kVmxIntrValid) != 0;
		if (vector == kExcUd && !delivering)
			return udIntercept(c, x);   // VMCALL before the client's bitmap
		if (client || delivering)
			return Step::ToUser;   // exit 0 (or an interrupted delivery the client must see)
		if (vector == kExcDb || vector == kExcAc) {
			injectException(vmcs, vector, vector == kExcAc, vector == kExcAc ? static_cast<uint32_t>(ctl.exitInfo1) : 0);
			return Step::Resume;
		}
		return Step::ToUser;
	}
	if (code == kSvmExitCr0Write || code == kSvmExitCr4Write)
		return crWrite(c, ctl, code == kSvmExitCr0Write ? 0 : 4, x);
	if (code == kSvmExitCr8Write)
		return cr8Write(c, ctl, x);
	if (code >= kSvmExitDrRead && code <= kSvmExitDrWrite + 0xF)
		return movDr(c, ctl, x);
	if (code == kSvmExitNpf) {
		uint8_t access = kHvAccessRead;
		if ((ctl.exitInfo1 & (1u << 4)) != 0)
			access = kHvAccessExec;
		else if ((ctl.exitInfo1 & (1u << 1)) != 0)
			access = kHvAccessWrite;
		ec.npf = memFault(c.space, ctl.exitInfo2, access);
		const HvExitDecision d = hvDecideExit(kVmxEptViolation, ec);
		return d.action == HvExitAction::Resume ? Step::Resume
		     : d.action == HvExitAction::ToUser ? Step::ToUser
		                                         : Step::Error;
	}
	if (code == kSvmExitIoio) {
		// RE 2 item 3: a plain OUT goes to the VM's notifiers with the full RAX; xnu answers KERN_SUCCESS when one matched
		// and none failed (EXIT_FULL on a full queue): RIP advances. Anything else is exit 30 with RIP unchanged. No APIC
		// VM before A2, so no port is withheld.
		const HvSvmIo io = hvSvmIoDecode(ctl.exitInfo1);
		if (io.size != 0 && hvPioNotifierEligible(io.in, io.string, io.rep) &&
		    hv_io_notifier_grp_fire(vm->ion, io.port, io.size, hvPioNotifierValue(c.s->rax)) == KERN_SUCCESS) {
			vmcs[kRip] = ctl.exitInfo2;   // the next RIP (APM vol. 2 §15.10.2)
			return Step::Resume;
		}
		return Step::ToUser;
	}
	return Step::ToUser;   // the exit as translated (I/O, MSR, CPUID, HLT, ...)
}

// The register file and the FP image from the RW slot (step 1). False: HV_ERROR.
bool prepare(RunCtx &c) {
	HvVcpu *v = c.v;
	HvSvmState *s = c.s;
	// Consumed: the run reads what it needs below. 0x4: the client wrote MSR values (HvMsrCache.h); the other flags'
	// state is always taken from the slot (dirty bits, register file, FP image comparison).
	const uint64_t flags = __atomic_exchange_n(rwWord(v, kHvRwFlags), 0ull, __ATOMIC_ACQ_REL);
	s->msrLoadFail = (flags & kHvPendMsrApply) != 0 ? hvMsrCacheTake(v->rw, gMsrIds, gMsrRules, s->msr) : 0;
	// The TSC (HvTsc.h; amdhv chooseOffset): a sync this vCPU doesn't hold wins, then a set_tsc_relative request
	// (pending 0x100, rw+0xc78 read once), then the VM's zero point for a vCPU that has neither. A sync published while
	// the cell is being written is taken by the loop's next tscTakeSync.
	HvTscSync sync = {s->tscRelative, s->tscAppliedGen};
	if (!v->vm->tscSync.readUnlessPublishing(&sync))
		sync = {s->tscRelative, s->tscAppliedGen};
	switch (hvTscChoose(flags, sync.generation, sync.generation, s->tscAppliedGen)) {
	case HvTscChoice::Sync:
		s->tscRelative = sync.relative;
		s->tscAppliedGen = sync.generation;
		s->tscSet = true;
		break;
	case HvTscChoice::Relative:
		s->tscRelative = __atomic_load_n(rwWord(v, kHvRwTscRelative), __ATOMIC_RELAXED);
		s->tscSet = true;
		break;
	case HvTscChoice::None:
		break;
	}
	if (!s->tscSet) {
		IOLockLock(v->vm->lock);
		if (!v->vm->tscZeroTaken) {
			uint64_t base = 0, last = 0;
			(void)clockRead(&base, &last);
			v->vm->tscZeroRelative = hvTscZeroRelative(hvTscClock(rdtsc(), base, last));
			v->vm->tscZeroTaken = true;
		}
		s->tscRelative = v->vm->tscZeroRelative;
		IOLockUnlock(v->vm->lock);
		s->tscSet = true;
	}
	s->tscOffset = tscOffsetNow(s);
	s->swapCount = hvMsrManualSwapList(s->msrs, gMsrHw, s->swapMsr, sizeof s->swapMsr / sizeof s->swapMsr[0]);
	for (uint32_t i = 0; i < s->swapCount; i++) {
		uint32_t idx = 0;
		s->swapIdx[i] = hvMsrIndexOf(s->swapMsr[i], &idx) && idx >= kHvMsrHeldFirst && idx <= kHvMsrHeldLast ? idx : 0;
	}
	const uint64_t dirty[2] = {*rwWord(v, kHvRwDirty), *rwWord(v, kHvRwDirty + 8)};
	*rwWord(v, kHvRwDirty) = 0;
	*rwWord(v, kHvRwDirty + 8) = 0;
	bool ok = true;
	for (uint32_t w = 0; w < 2; w++) {
		for (uint64_t m = dirty[w]; m != 0; m &= m - 1) {
			const uint32_t slot = w * 64 + static_cast<uint32_t>(__builtin_ctzll(m));
			if (slot == 0 || slot > kHvSlotGuestLast)
				continue;   // 81..92 are the kernel's
			const uint64_t value = *rwWord(v, kHvRwCache + slot * 8);
			if (!hvSlotWriteAllowed(slot, value, v->vm->caps)) {
				ok = false;
				continue;
			}
			v->vmcs[slot] = value;
		}
	}
	if (!ok) {
		RCPU_HV_LOG("run: a control slot outside the capability words");
		return false;
	}
	uint64_t regs[kHvRegCount];
	__builtin_memcpy(regs, v->rw + kHvRwRegs, sizeof regs);
	hvGprsFromRegs(s->gprs, &s->rax, regs);
	s->cr2 = regs[kHvRegCr2];
	for (uint32_t i = 0; i < 4; i++)
		v->drs[i] = regs[kHvRegDr0 + i];
	v->drs[4] = regs[kHvRegDr6];
	s->tpr = regs[kHvRegTpr];
	s->xcr0 = hvGuestXcr0Apply(s->xcr0, regs[kHvRegXcr0], gGuestXcr0Mask);
	// The FP image: taken when the client changed it (the kernel wrote its own there at the last exit).
	const HvVcpuIfLayout &l = v->vm->layout;
	const uint8_t *rwFp = v->vm->rw + hvRwFpOffset(l, v->id);
	__builtin_memcpy(s->stageFp, rwFp, gFpBytes);
	if (__builtin_memcmp(s->stageFp, s->guestFp, gFpBytes) != 0) {
		uint64_t xstateBv = load64(s->stageFp + kHvXsaveXstateBv), xcompBv = load64(s->stageFp + kHvXsaveXcompBv);
		hvGuestXsaveHeaderFix(&xstateBv, &xcompBv, s->xcr0, gFpBytes);
		store64(s->stageFp + kHvXsaveXstateBv, xstateBv);
		store64(s->stageFp + kHvXsaveXcompBv, xcompBv);
		if (!hvXsaveImageValid(s->stageFp, gFpBytes, true, s->xcr0 | kXcr0Sse, false, gMxcsrMask)) {
			RCPU_HV_LOG("run: the vCPU's FP image fails the XRSTOR check");
			return false;
		}
		__builtin_memcpy(s->guestFp, s->stageFp, gFpBytes);
	}
	return true;
}

// Going to user space: the slot cache, the register file, the FP image, the RO slot.
void publish(RunCtx &c, const HvVmxExit &x) {
	HvVcpu *v = c.v;
	HvSvmState *s = c.s;
	v->vmcs[kTscOffset] = s->tscOffset;
	*rwWord(v, kHvRwTscOffset) = s->tscOffset;
	*rwWord(v, kHvRwTscLastExit) = s->tscLastExit;
	for (uint32_t slot = 1; slot < kHvSlotCached; slot++)
		*rwWord(v, kHvRwCache + slot * 8) = v->vmcs[slot];
	*rwWord(v, kHvRwValid) = ~1ull;                                     // slots 1..63
	*rwWord(v, kHvRwValid + 8) = (1ull << (kHvSlotCached - 64)) - 1;    // 64..92
	uint64_t regs[kHvRegCount];
	__builtin_memcpy(regs, v->rw + kHvRwRegs, sizeof regs);
	hvRegsFromGprs(regs, s->gprs, s->rax);
	regs[kHvRegCr2] = s->cr2;
	for (uint32_t i = 0; i < 4; i++)
		regs[kHvRegDr0 + i] = v->drs[i];
	regs[kHvRegDr6] = v->drs[4];
	regs[kHvRegTpr] = hvTprAfterExit(s->tpr, static_cast<uint8_t>(s->vmcb->control.intCtl & vmcb::kIntCtlVTprMask));
	regs[kHvRegXcr0] = s->xcr0;
	__builtin_memcpy(v->rw + kHvRwRegs, regs, sizeof regs);
	v->ro[kHvRoDrsSynced] = static_cast<uint8_t>(v->ro[kHvRoDrsSynced] | 1);
	hvMsrCachePublish(v->rw, v->ro, v->roPage, gMsrIds, s->msr);
	const HvVcpuIfLayout &l = v->vm->layout;
	__builtin_memcpy(v->vm->rw + hvRwFpOffset(l, v->id), s->guestFp, gFpBytes);
	__builtin_memcpy(v->vm->ro + hvRoFpOffset(l, v->id), s->guestFp, gFpBytes);
	const uint32_t reason = x.reason, ran = 1;
	__builtin_memcpy(v->ro + kHvRoExitReason, &reason, 4);
	__builtin_memcpy(v->ro + kHvRoRan, &ran, 4);
}

void buildVmcb(RunCtx &c) {
	HvVcpu *v = c.v;
	HvSvmState *s = c.s;
	const uint64_t *vmcs = v->vmcs;
	vmcb::Control &ctl = s->vmcb->control;
	const uint32_t proc = static_cast<uint32_t>(vmcs[kProc]);
	HvSvmControlInputs in = {};
	in.proc = proc;
	in.proc2 = static_cast<uint32_t>(vmcs[kProc2]);
	in.exceptionBitmap = static_cast<uint32_t>(vmcs[kExceptionBitmap]);
	in.cr0Mask = vmcs[kCr0Mask];
	in.cr4Mask = vmcs[kCr4Mask];
	in.hostDebugState = __atomic_load_n(&v->debugState, __ATOMIC_ACQUIRE) != 0;
	in.tprThreshold = (vmcs[kTprThreshold] & 0xF) != 0 && (proc & kVmxProcTprShadow) != 0;
	in.iretIntercept = (vmcs[kInterruptibility] & kInterruptibilityNmi) != 0;
	const HvSvmIntercepts ic = hvSvmIntercepts(in);
	ctl.interceptCr = ic.cr;
	ctl.interceptDr = ic.dr;
	ctl.interceptExc = ic.exc;
	ctl.interceptVec3 = ic.vec3;
	ctl.interceptVec4 = ic.vec4;
	ctl.interceptVec5 = ic.vec5;
	ctl.iopmBasePa = gIopmPa;
	ctl.msrpmBasePa = s->msrpmPa;   // TSC_OFFSET: in the interrupts-off window (enterGuest)
	uint32_t intCtl = vmcb::kIntCtlVIntrMasking | hvVTprForEntry(s->tpr);
	if ((proc & kVmxProcIntrWindow) != 0)
		intCtl |= kIntCtlVIrq | kIntCtlVIgnTpr | 0xFu << kIntCtlVIntrPrioShift;
	ctl.intCtl = intCtl;
	ctl.intVector = 0;
	ctl.intState = hvIntStateFromSlots(vmcs);
	ctl.nestedCtl = vmcb::kNestedCtlNpEnable;
	ctl.nestedCr3 = memRootPa(c.space);
	ctl.virtExt = (gSvmFeatures & kSvmFeatLbrVirt) != 0 ? kVirtExtLbr : 0;
	ctl.clean = 0;   // the save area is rebuilt every entry
	const HvEventInj inj = hvEventInjFromSlots(vmcs);
	ctl.eventInj = inj.eventInj;
	ctl.eventInjErr = inj.error;
	ctl.nextRip = inj.soft ? vmcs[kRip] + inj.instrLen : 0;
	vmcb::Save &save = s->vmcb->save;
	hvVmcbFromSlots(save, vmcs);
	save.rax = s->rax;
	save.cr2 = s->cr2;
	save.dr6 = v->drs[4];
	// The SYSCALL MSRs and KERNEL_GS_BASE: VMLOAD loads them (HvSvmRun.S), VMSAVE stores the guest's back.
	save.star = s->msr.value[1];
	save.lstar = s->msr.value[2];
	save.cstar = s->msr.value[3];
	save.sfmask = s->msr.value[4];
	save.kernelGsBase = s->msr.value[5];
	if (gMsrHw.vSpecCtrl)
		save.specCtrl = s->msr.value[7];
}

struct Window {
	bool entered;
	HvVmxExit forced;   // the exit reported without entering (entered false)
};

// Step 2's interrupts-off window. Returns with interrupts restored.
uint32_t enterGuest(RunCtx &c, Window &w) {
	HvVcpu *v = c.v;
	HvVm *vm = v->vm;
	HvSvmState *s = c.s;
	w.entered = false;
	const boolean_t intr = ml_set_interrupts_enabled(FALSE);
	const int cpu = cpu_number();
	uint64_t hsave = 0;
	if (cpu < 0 || static_cast<uint32_t>(cpu) >= kMaxCpus || !hvSvmEnsureThisCpu(&hsave)) {
		ml_set_interrupts_enabled(intr);
		return kHvError;
	}
	const uint64_t cpuBit = 1ull << cpu;
	__atomic_store_n(&s->inGuestCpu, static_cast<int32_t>(cpu), __ATOMIC_SEQ_CST);
	(void)__atomic_fetch_or(&vm->guestCpus, cpuBit, __ATOMIC_SEQ_CST);
	const uint64_t generation = memGeneration(c.space);
	const bool kick = (__atomic_load_n(&vm->kickMask, __ATOMIC_SEQ_CST) & (1ull << v->id)) != 0;
	const bool ast = hv_ast_pending() != 0;
	bool deadline = false;
	if (__atomic_exchange_n(&s->deadlineHit, static_cast<uint8_t>(0), __ATOMIC_SEQ_CST) != 0)
		deadline = hvRunStopCheck(s->stop, mach_absolute_time()) != HvStopVerdict::Run;
	if (kick || ast || deadline) {
		(void)__atomic_fetch_and(&vm->guestCpus, ~cpuBit, __ATOMIC_SEQ_CST);
		__atomic_store_n(&s->inGuestCpu, -1, __ATOMIC_SEQ_CST);
		ml_set_interrupts_enabled(intr);
		w.forced = {deadline ? kVmxPreemptionTimer : kVmxExternalInterrupt, 0, 0, 0, 0, 0, 0};
		return kHvSuccess;
	}
	if (s->epoch != hvSvmSleepEpoch()) {
		s->epoch = hvSvmSleepEpoch();
		s->asid = {-1, 0, 0, 0};
	}
	const bool flush = __atomic_exchange_n(&v->flushRequested, static_cast<uint8_t>(0), __ATOMIC_ACQ_REL) != 0;
	const HvAsidEntry a = hvAsidOnEntry(gAsidCpu[cpu], cpu, gAsidCount,
	                                    (gSvmFeatures & vmcb::kSvmFeatFlushByAsid) != 0, s->asid, generation, flush);
	s->vmcb->control.asid = a.asid;
	s->vmcb->control.tlbCtl = a.tlbControl;
	s->tscOffset = tscOffsetNow(s);   // with interrupts off: no suspend between this and VMRUN
	s->vmcb->control.tscOffset = s->tscOffset;
	if ((vm->mitigations & kHvMitL1dFlush) != 0)
		wrmsr(kMsrFlushCmd, kMsrFlushCmdL1d);

	// FP state (§4.9, §4.10): the host's out, the guest's in with the kernel-held PKRU, then the exact guest XCR0.
	const uint64_t cr0 = readCr0();
	if ((cr0 & kCr0Ts) != 0)
		writeCr0(cr0 & ~kCr0Ts);
	const uint64_t hostXcr0 = xgetbv0();
	xsave(s->hostFp, hostXcr0);
	const uint64_t pkruBit = gPkru ? kXcr0Pkru : 0;
	const uint64_t guestMask = (s->xcr0 | kXcr0Sse) | pkruBit;
	// XRSTOR #GPs (a panic in ring 0) on an XSTATE_BV bit outside XCR0: the image may hold a component of an earlier,
	// wider guest XCR0, so its XSTATE_BV is clipped to this entry's mask (those components restore to their init state).
	uint64_t bv = load64(s->guestFp + kHvXsaveXstateBv) & (s->xcr0 | kXcr0Sse);
	if (gPkru) {
		const uint32_t pkru = static_cast<uint32_t>(s->pkru);
		__builtin_memcpy(s->guestFp + gPkruOffset, &pkru, 4);
		bv |= kXcr0Pkru;
	}
	store64(s->guestFp + kHvXsaveXstateBv, bv);
	xsetbv0(guestMask);
	xrstor(s->guestFp, guestMask);
	xsetbv0(s->xcr0);

	const uint64_t hostDr7 = readDr7(), hostDr6 = readDr6();
	const bool guestDrs = (static_cast<uint32_t>(v->vmcs[kProc]) & kVmxProcMovDr) == 0 &&
	                      __atomic_load_n(&v->debugState, __ATOMIC_ACQUIRE) == 0;
	uint64_t hostDr[4] = {0, 0, 0, 0};
	if (guestDrs) {
		writeDr7(0x400);   // no host breakpoint armed on the guest's addresses before VMRUN loads the guest's DR7
		hostDr[0] = readDr0();
		hostDr[1] = readDr1();
		hostDr[2] = readDr2();
		hostDr[3] = readDr3();
		writeDr0(v->drs[0]);
		writeDr1(v->drs[1]);
		writeDr2(v->drs[2]);
		writeDr3(v->drs[3]);
	}
	// The hand swaps (HvMsr.h "Manual"): TSC_AUX always (RDTSCP and RDPID read it natively), SPEC_CTRL without
	// V_SPEC_CTRL while managed or native. The guest values passed hvMsrValueLoadable or came from the guest itself.
	uint64_t hostMsr[sizeof s->swapMsr / sizeof s->swapMsr[0]] = {};
	const uint32_t swaps = s->swapCount;
	for (uint32_t i = 0; i < swaps; i++) {
		hostMsr[i] = rdmsr(s->swapMsr[i]);
		wrmsr(s->swapMsr[i], s->msr.value[s->swapIdx[i]]);
	}

	rcpu_hv_svm_vmrun(&s->gprs, s->vmcbPa, s->hostPa);

	for (uint32_t i = 0; i < swaps; i++) {
		s->msr.value[s->swapIdx[i]] = rdmsr(s->swapMsr[i]);
		wrmsr(s->swapMsr[i], hostMsr[i]);
	}
	s->tscLastExit = hvTscGuest(rdtsc(), s->tscOffset);
	if (s->vmcb->control.exitCode == kSvmExitException + 18)
		raiseMc();
	if (guestDrs) {
		v->drs[0] = readDr0();
		v->drs[1] = readDr1();
		v->drs[2] = readDr2();
		v->drs[3] = readDr3();
		writeDr0(hostDr[0]);
		writeDr1(hostDr[1]);
		writeDr2(hostDr[2]);
		writeDr3(hostDr[3]);
	}
	writeDr7(hostDr7);
	writeDr6(hostDr6);
	fillRsb();

	xsetbv0(guestMask);
	xsave(s->guestFp, guestMask);
	if (gPkru) {
		const uint64_t saved = load64(s->guestFp + kHvXsaveXstateBv);
		uint32_t pkru = 0;
		if ((saved & kXcr0Pkru) != 0)
			__builtin_memcpy(&pkru, s->guestFp + gPkruOffset, 4);
		s->pkru = pkru;
		__builtin_memset(s->guestFp + gPkruOffset, 0, 8);
		store64(s->guestFp + kHvXsaveXstateBv, saved & ~kXcr0Pkru);
	}
	// The host image's XSTATE_BV never has PKRU unless the host's XCR0 does: restoring with the bit initializes it (0).
	xsetbv0(hostXcr0 | pkruBit);
	xrstor(s->hostFp, hostXcr0 | pkruBit);
	if (pkruBit != 0 && (hostXcr0 & pkruBit) == 0)
		xsetbv0(hostXcr0);
	if ((cr0 & kCr0Ts) != 0)
		writeCr0(cr0);

	(void)__atomic_fetch_and(&vm->guestCpus, ~cpuBit, __ATOMIC_SEQ_CST);
	__atomic_store_n(&s->inGuestCpu, -1, __ATOMIC_SEQ_CST);
	ml_set_interrupts_enabled(intr);
	w.entered = true;
	return kHvSuccess;
}

} // namespace

// ---- Entry points ---------------------------------------------------------------------------------------------------

bool svmRunInit(uint64_t tscHz) {
	gTscHz = tscHz;
	uint32_t a, b, c, d;
	RyzentoshCPUPlatform::cpuid(0x8000000A, 0, a, b, c, d);
	gAsidCount = b;
	gSvmFeatures = d;
	gMsrHw = {(d & kSvmFeatVSpecCtrl) != 0, (d & kSvmFeatLbrVirt) != 0};
	uint32_t a7, b7, c7, d7, a8, b8, c8, d8;
	RyzentoshCPUPlatform::cpuid(7, 0, a7, b7, c7, d7);
	RyzentoshCPUPlatform::cpuid(0x80000008, 0, a8, b8, c8, d8);
	gMsrIds = hvMsrAllIdsAmd(hvMsrCpuFactsAmd(d7, b8));
	gMsrRules = {hvVirtualAddressBits(c7), hvSpecCtrlMask(b8, d7)};
	RyzentoshCPUPlatform::cpuid(1, 0, a, b, c, d);
	const bool xsaveOn = (c & (1u << 26)) != 0 && (c & (1u << 27)) != 0;
	RyzentoshCPUPlatform::cpuid(0xD, 0, a, b, c, d);
	gGuestXcr0Mask = hvGuestXcr0Mask(xsaveOn, xsaveOn, a);
	gPkru = (a & (1u << 9)) != 0;
	gFpBytes = (c + 63u) & ~63u;
	uint32_t a9 = 0, b9 = 0, c9 = 0, d9 = 0;
	RyzentoshCPUPlatform::cpuid(0xD, 9, a9, b9, c9, d9);
	gPkruOffset = b9;
	if (gPkru && (a9 < 4 || gPkruOffset + 8 > gFpBytes))
		gPkru = false;
	// MXCSR_MASK from one FXSAVE (HvFpu.h).
	alignas(16) static uint8_t fx[512];
	const uint64_t cr0 = readCr0();
	if ((cr0 & kCr0Ts) != 0)
		writeCr0(cr0 & ~kCr0Ts);
	__asm__ volatile("fxsave64 (%0)" : : "r"(fx) : "memory");
	if ((cr0 & kCr0Ts) != 0)
		writeCr0(cr0);
	uint32_t mask = 0;
	__builtin_memcpy(&mask, fx + kHvFxMxcsrMask, 4);
	gMxcsrMask = hvMxcsrMask(mask);
	const bool np = (gSvmFeatures & vmcb::kSvmFeatNp) != 0, nrip = (gSvmFeatures & vmcb::kSvmFeatNrips) != 0;
	if (!np || !nrip || !xsaveOn || gFpBytes < kHvXsaveHeaderEnd || gAsidCount < 2) {
		RCPU_HV_LOG("run: no NPT, NRIP save or XSAVE here; vm_create will answer HV_ERROR");
		return true;   // start() goes on; svmRunReady() says no
	}
	gIopmMd = contiguous(kIopmBytes, &gIopmPa, 0xFF);
	if (gIopmMd == nullptr)
		return false;
	gReady = true;
	return true;
}

bool svmRunReady() { return gReady; }

void svmRunFree() {
	if (gIopmMd != nullptr)
		gIopmMd->release();
	gIopmMd = nullptr;
	gReady = false;
}

HvSvmState *svmStateAlloc(HvVcpu *v) {
	if (!gReady || v->vm->layout.fpSize != gFpBytes)
		return nullptr;   // the regions' FP areas are the run loop's images (both CPUID.(0xD,0).ECX rounded to 64)
	HvSvmState *s = static_cast<HvSvmState *>(IOMallocZero(sizeof(HvSvmState)));
	if (s == nullptr)
		return nullptr;
	s->inGuestCpu = -1;
	s->asid = {-1, 0, 0, 0};
	s->epoch = hvSvmSleepEpoch();
	s->xcr0 = kHvXcr0Initial;
	s->vmcbMd = contiguous(4096, &s->vmcbPa, 0);
	s->hostMd = contiguous(4096, &s->hostPa, 0);
	s->msrpmMd = contiguous(kHvMsrpmBytes, &s->msrpmPa, 0xFF);   // every MSR intercepted until thread trap 10
	s->hostFp = static_cast<uint8_t *>(IOMallocAligned(gFpBytes, 64));
	s->guestFp = static_cast<uint8_t *>(IOMallocAligned(gFpBytes, 64));
	s->stageFp = static_cast<uint8_t *>(IOMallocAligned(gFpBytes, 64));
	s->timer = thread_call_allocate_with_options(timerFire, s, THREAD_CALL_PRIORITY_HIGH, THREAD_CALL_OPTIONS_ONCE);
	if (s->vmcbMd == nullptr || s->hostMd == nullptr || s->msrpmMd == nullptr || s->hostFp == nullptr ||
	    s->guestFp == nullptr || s->stageFp == nullptr || s->timer == nullptr) {
		svmStateFree(s);
		return nullptr;
	}
	s->vmcb = static_cast<vmcb::Vmcb *>(s->vmcbMd->getBytesNoCopy());
	s->msrpm = static_cast<uint8_t *>(s->msrpmMd->getBytesNoCopy());
	__builtin_memset(s->hostFp, 0, gFpBytes);
	hvXsaveImageInit(s->guestFp, gFpBytes);
	const HvVcpuIfLayout &l = v->vm->layout;
	__builtin_memcpy(v->vm->rw + hvRwFpOffset(l, v->id), s->guestFp, gFpBytes);
	__builtin_memcpy(v->vm->ro + hvRoFpOffset(l, v->id), s->guestFp, gFpBytes);
	v->vmcs[kPat] = kHvPatDefault;
	v->drs[4] = 0xFFFF0FF0ull;
	v->vmcs[kDr7] = 0x400;
	*rwWord(v, kHvRwRegs + kHvRegDr6 * 8) = v->drs[4];
	hvMsrCacheInit(v->rw, v->ro, v->roPage, gMsrIds, s->msr);   // every held MSR 0 and readable, none managed
	return s;
}

void svmStateFree(HvSvmState *s) {
	if (s == nullptr)
		return;
	if (s->timer != nullptr) {
		(void)thread_call_cancel_wait(s->timer);
		(void)thread_call_free(s->timer);
	}
	if (s->stageFp != nullptr)
		IOFreeAligned(s->stageFp, gFpBytes);
	if (s->guestFp != nullptr)
		IOFreeAligned(s->guestFp, gFpBytes);
	if (s->hostFp != nullptr)
		IOFreeAligned(s->hostFp, gFpBytes);
	IOBufferMemoryDescriptor *mds[3] = {s->msrpmMd, s->hostMd, s->vmcbMd};
	for (IOBufferMemoryDescriptor *md : mds)
		if (md != nullptr)
			md->release();
	IOFree(s, sizeof(HvSvmState));
}

uint32_t svmMsrTrap(HvVcpu *v, uint32_t index, uint64_t arg) {
	HvSvmState *s = v->svm;
	if (s == nullptr)
		return kHvError;
	uint32_t r;
	uint32_t idx;
	if (index == 10) {
		r = hvMsrSetAccess(s->msrs, gMsrIds, arg);
		idx = static_cast<uint32_t>(arg);
	} else {
		r = hvMsrManageSlots(s->msrs, gMsrIds, arg, index == 3, v->rw, v->ro, v->roPage, s->msr);
		idx = static_cast<uint32_t>(arg);
	}
	if (r != kHvSuccess)
		return r;
	// The index's permission bits follow its native access now (trap 4 drops it; trap 10 sets it), after the host-
	// safety rule (hvMsrPassthrough). The MSRPM is this vCPU's and its run is on this thread: no race with VMRUN.
	const HvMsrPassthrough p = hvMsrNativeOf(s->msrs, idx, gMsrHw);
	(void)hvMsrpmApply(s->msrpm, hvMsrNumber(idx), p.readNative, p.writeNative, gMsrHw);
	return kHvSuccess;
}

void svmKick(HvVm *vm, uint64_t mask) {
	uint64_t cpus = 0;
	for (uint64_t m = mask; m != 0; m &= m - 1) {
		const HvVcpu *v = vm->vcpus[__builtin_ctzll(m)];
		if (v == nullptr || v->svm == nullptr)
			continue;
		const int32_t cpu = __atomic_load_n(&v->svm->inGuestCpu, __ATOMIC_SEQ_CST);
		if (cpu >= 0 && static_cast<uint32_t>(cpu) < kMaxCpus)
			cpus |= 1ull << cpu;
	}
	if (cpus != 0)
		mp_cpus_kick(cpus);
}

uint32_t svmRun(HvVcpu *v, bool until, uint64_t deadline) {
	HvSvmState *s = v->svm;
	if (s == nullptr)
		return kHvError;
	IOLockLock(v->vm->lock);
	HvSpaceMem *space = v->vm->spaces[v->space];   // stays: space_destroy refuses a space a vCPU uses
	IOLockUnlock(v->vm->lock);
	if (space == nullptr)
		return kHvError;
	RunCtx c = {v, s, space, until};
	if (!prepare(c))
		return kHvError;
	const uint64_t start = mach_absolute_time();
	s->stop = hvRunStopPlan(until, deadline, static_cast<uint32_t>(v->vmcs[kPin]), v->vmcs[kTimerValue], start,
	                        gTscHz);
	__atomic_store_n(&s->deadlineHit, static_cast<uint8_t>(0), __ATOMIC_SEQ_CST);
	const uint64_t armAt = hvRunStopArmAt(s->stop);
	if (armAt != kHvDeadlineForever) {
		if (armAt <= start)
			__atomic_store_n(&s->deadlineHit, static_cast<uint8_t>(1), __ATOMIC_SEQ_CST);
		else
			(void)thread_call_enter_delayed(s->timer, armAt);
	}

	uint32_t result = kHvSuccess;
	HvVmxExit x = {};
	uint32_t idtInfo = 0, idtError = 0;
	for (;;) {
		x = {};
		idtInfo = idtError = 0;
		if (s->msrLoadFail != 0) {
			// A client MSR value WRMSR/VMLOAD would refuse (HvMsrCache.h): VMX's MSR-load entry failure.
			x.reason = kVmxEntryFailure | kHvVmxEntryMsrLoad;
			x.qualification = s->msrLoadFail;
			break;
		}
		if (!hvGuestStateEnterable(v->vmcs)) {
			x.reason = kVmxInvalidState;
			break;
		}
		if ((static_cast<uint32_t>(v->vmcs[kProc]) & kVmxProcNmiWindowBit) != 0 &&
		    (v->vmcs[kInterruptibility] & (kInterruptibilityNmi | kInterruptibilityMovSs)) == 0) {
			x.reason = kVmxNmiWindowReason;
			break;
		}
		// The TPR threshold right after entry (HvTpr.h); with an event to inject the guest enters first (an
		// approximation: VMX would deliver it and then exit).
		if ((static_cast<uint32_t>(v->vmcs[kProc]) & kVmxProcTprShadow) != 0 &&
		    (v->vmcs[kEntryIntrInfo] & kVmxIntrValid) == 0 && hvTprBelowThreshold(s->tpr, v->vmcs[kTprThreshold])) {
			x.reason = kVmxTprBelowThreshold;
			break;
		}
		tscTakeSync(v->vm, s);
		buildVmcb(c);
		const HvEventInj inj = hvEventInjFromSlots(v->vmcs);
		Window w = {};
		result = enterGuest(c, w);
		if (result != kHvSuccess)
			break;
		if (!w.entered) {
			x = w.forced;
			break;
		}
		const vmcb::Control &ctl = s->vmcb->control;
		hvSlotsFromVmcb(v->vmcs, s->vmcb->save, ctl.intState);
		s->rax = s->vmcb->save.rax;
		s->cr2 = s->vmcb->save.cr2;
		v->drs[4] = s->vmcb->save.dr6;
		s->msr.value[1] = s->vmcb->save.star;
		s->msr.value[2] = s->vmcb->save.lstar;
		s->msr.value[3] = s->vmcb->save.cstar;
		s->msr.value[4] = s->vmcb->save.sfmask;
		s->msr.value[5] = s->vmcb->save.kernelGsBase;
		if (gMsrHw.vSpecCtrl)
			s->msr.value[7] = s->vmcb->save.specCtrl;
		if (ctl.exitCode != kSvmExitInvalid) {
			hvEventInjConsumed(v->vmcs);
			if (inj.eventInj != 0 && ((inj.eventInj >> 8) & 7) == 2)
				v->vmcs[kInterruptibility] |= kInterruptibilityNmi;   // the NMI is delivered: blocking until its IRET
		}
		x = hvTranslateExit({ctl.exitCode, ctl.exitInfo1, ctl.exitInfo2, s->vmcb->save.rip, ctl.nextRip});
		idtInfo = ctl.exitIntInfo;
		idtError = ctl.exitIntInfoErr;
		const Step step = handleExit(c, ctl, x, mach_absolute_time());
		if (step == Step::Resume)
			continue;
		if (step == Step::Error)
			result = kHvError;
		break;
	}
	(void)thread_call_cancel(s->timer);
	hvExitInfoToSlots(v->vmcs, x, idtInfo, idtError);
	if ((v->vmcs[kExit] & kVmxExitSaveTimer) != 0)
		v->vmcs[kTimerValue] = hvRunStopTimerLeft(s->stop, mach_absolute_time(), gTscHz);
	(void)__atomic_fetch_and(&v->vm->kickMask, ~(1ull << v->id), __ATOMIC_SEQ_CST);
	publish(c, x);
	return result;
}

} // namespace RcpuHv
