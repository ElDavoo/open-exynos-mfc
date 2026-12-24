/* SPDX-License-Identifier: MIT */
	.arm
	.section .vectors, "ax"
	.globl _start
_start:	b	reset
	b	.		@ undefined instruction
	b	.		@ software interrupt
	b	.		@ prefetch abort
	b	.		@ data abort
	b	.
	b	.		@ interrupt: commands are polled
	b	.
reset:	msr	cpsr_c, #0xd3	@ supervisor mode, interrupts off
	ldr	sp, =__stack
	ldr	r0, =__bss_start
	ldr	r1, =__bss_end
	mov	r2, #0
1:	cmp	r0, r1
	strlo	r2, [r0], #4
	blo	1b
	bl	main
	b	.
	.ltorg
