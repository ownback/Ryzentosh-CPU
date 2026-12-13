// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// Enter a guest and come back (amdhv svm/SvmRun.S @ 627b9f1, PROVENANCE.md).
//
//   void rcpu_hv_svm_vmrun(HvGuestGprs *regs, uint64_t guestVmcbPa, uint64_t hostVmcbPa);
//                          rdi                rsi                   rdx
//
// With GIF clear for the whole window: VMSAVE host -> VMLOAD guest -> load guest GPRs -> VMRUN -> store guest GPRs ->
// VMSAVE guest -> VMLOAD host -> STGI. VMRUN swaps only part of the state; FS/GS/TR/LDTR, KernelGSBase, the SYSCALL
// and SYSENTER MSRs travel through VMSAVE/VMLOAD, hence the host VMCB page (xnu keeps its per-CPU pointer in GS).
// Guest RAX and RSP live in the VMCB. The caller runs this with host interrupts disabled (IF 0) and SVM on this CPU
// (HvSvmCpu.h ensure). Inside the window the host IF is set (after CLGI, never next to VMRUN: an STI right before VMRUN
// leaves an interrupt shadow in the guest on an early #VMEXIT), so with V_INTR_MASKING a physical interrupt or NMI
// takes the CPU out of the guest (the INTR and NMI intercepts, PR-stage RE item 4). After #VMEXIT: CLI, then STGI with
// IF 0, so a pending NMI is delivered at the STGI and an interrupt waits for the caller to restore IF, which it does
// before any exit handling. The HvGuestGprs offsets are static_asserts in HvSvmVcpu.cpp.
// Changes from amdhv: the symbol name, these comments.

#define G_RBX 0
#define G_RCX 8
#define G_RDX 16
#define G_RSI 24
#define G_RDI 32
#define G_RBP 40
#define G_R8  48
#define G_R9  56
#define G_R10 64
#define G_R11 72
#define G_R12 80
#define G_R13 88
#define G_R14 96
#define G_R15 104

	.text
	.globl _rcpu_hv_svm_vmrun
	.p2align 4
_rcpu_hv_svm_vmrun:
	pushq	%rbp
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15

	pushq	%rdi			// 16(%rsp) = regs
	pushq	%rsi			//  8(%rsp) = guest VMCB pa
	pushq	%rdx			//  0(%rsp) = host VMCB pa

	clgi
	sti

	movq	0(%rsp), %rax
	vmsave	%rax			// host FS/GS/TR/LDTR/KernelGSBase/SYSCALL MSRs -> host VMCB
	movq	8(%rsp), %rax
	vmload	%rax			// guest ones <- guest VMCB

	movq	16(%rsp), %rdi
	movq	G_RBX(%rdi), %rbx
	movq	G_RCX(%rdi), %rcx
	movq	G_RDX(%rdi), %rdx
	movq	G_RSI(%rdi), %rsi
	movq	G_RBP(%rdi), %rbp
	movq	G_R8(%rdi), %r8
	movq	G_R9(%rdi), %r9
	movq	G_R10(%rdi), %r10
	movq	G_R11(%rdi), %r11
	movq	G_R12(%rdi), %r12
	movq	G_R13(%rdi), %r13
	movq	G_R14(%rdi), %r14
	movq	G_R15(%rdi), %r15
	movq	G_RDI(%rdi), %rdi	// last: rdi was the pointer

	movq	8(%rsp), %rax
	vmrun	%rax
	cli

	pushq	%rdi			// guest RDI
	movq	24(%rsp), %rdi		// regs (one slot further after the push)
	movq	%rbx, G_RBX(%rdi)
	movq	%rcx, G_RCX(%rdi)
	movq	%rdx, G_RDX(%rdi)
	movq	%rsi, G_RSI(%rdi)
	movq	%rbp, G_RBP(%rdi)
	movq	%r8, G_R8(%rdi)
	movq	%r9, G_R9(%rdi)
	movq	%r10, G_R10(%rdi)
	movq	%r11, G_R11(%rdi)
	movq	%r12, G_R12(%rdi)
	movq	%r13, G_R13(%rdi)
	movq	%r14, G_R14(%rdi)
	movq	%r15, G_R15(%rdi)
	popq	%rax
	movq	%rax, G_RDI(%rdi)

	movq	8(%rsp), %rax
	vmsave	%rax			// guest FS/GS/... -> guest VMCB
	movq	0(%rsp), %rax
	vmload	%rax			// host FS/GS/... back

	stgi

	addq	$24, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbx
	popq	%rbp
	ret
