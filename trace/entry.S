/* SPDX-License-Identifier: MIT */
/* data abort: hand all registers of the interrupted code to trace_abort() and take them back */
	.arm
	.section .vectors, "ax"
	.globl _start
_start:	b	abort
	/* fast interrupt: its handler reads registers as well, so it has to wait until the recorder is done */
	mrs	r8, spsr
	and	r9, r8, #0x1f
	cmp	r9, #0x17
	movne	pc, #0x140		@ the firmware's handler
	orr	r8, r8, #0x40
	msr	spsr_c, r8
	subs	pc, lr, #4
abort:	msr	cpsr_c, #0xd7
	ldr	sp, =__stack
	sub	sp, sp, #68
	stmia	sp, {r0-r12}
	sub	r0, lr, #8
	str	r0, [sp, #60]		@ pc
	mrs	r0, spsr
	str	r0, [sp, #64]
	mrs	r1, cpsr
	bic	r2, r1, #0x1f
	and	r3, r0, #0x1f
	orr	r2, r2, r3
	msr	cpsr_c, r2		@ the interrupted mode, for its sp and lr
	mov	r4, sp
	mov	r5, lr
	msr	cpsr_c, r1
	str	r4, [sp, #52]
	str	r5, [sp, #56]
	mov	r0, sp
	bl	trace_abort
	ldr	r0, [sp, #64]
	msr	spsr_fsxc, r0
	mrs	r1, cpsr
	bic	r2, r1, #0x1f
	and	r3, r0, #0x1f
	orr	r2, r2, r3
	ldr	r4, [sp, #52]
	ldr	r5, [sp, #56]
	msr	cpsr_c, r2
	mov	sp, r4
	mov	lr, r5
	msr	cpsr_c, r1
	ldr	lr, [sp, #60]
	ldmia	sp, {r0-r12}
	add	lr, lr, #4
	movs	pc, lr
	.ltorg
