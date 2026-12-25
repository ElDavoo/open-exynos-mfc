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

	/*
	 * ARM946E-S: protection unit and caches (ARM DDI 0201). Everything is
	 * uncached, but for the memory from 0 on: firmware and instances. It is
	 * written through, so the memory is always up to date.
	 */
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0	@ drop the instruction cache
	mcr	p15, 0, r0, c7, c6, 0	@ and the data cache
	mov	r0, #0x3f		@ region 0: 4 GiB from 0
	mcr	p15, 0, r0, c6, c0, 0
	mov	r0, #0x37		@ region 1: 256 MiB from 0
	mcr	p15, 0, r0, c6, c1, 0
	mov	r0, #0
	mcr	p15, 0, r0, c6, c2, 0
	mcr	p15, 0, r0, c6, c3, 0
	mcr	p15, 0, r0, c6, c4, 0
	mcr	p15, 0, r0, c6, c5, 0
	mcr	p15, 0, r0, c6, c6, 0
	mcr	p15, 0, r0, c6, c7, 0
	mcr	p15, 0, r0, c3, c0, 0	@ no write buffer
	mov	r0, #2
	mcr	p15, 0, r0, c2, c0, 0	@ data cache for region 1
	mcr	p15, 0, r0, c2, c0, 1	@ instruction cache as well
	mov	r0, #0x33
	mcr	p15, 0, r0, c5, c0, 2	@ both regions may be read and written
	mcr	p15, 0, r0, c5, c0, 3	@ and executed
	mrc	p15, 0, r0, c1, c0, 0
	orr	r0, r0, #0x1000
	orr	r0, r0, #0x5
	mcr	p15, 0, r0, c1, c0, 0
	nop
	nop
	bl	main
	b	.
	/*
	 * Before the power goes off: no more accesses, as one that is under way would
	 * block the bus. The loop runs from the cache.
	 */
	.globl	rest
	.balign	32
rest:	mov	r0, #0
1:	mcr	p15, 0, r0, c7, c0, 4	@ wait for an interrupt
	b	1b

	/* the host has changed memory that the data cache may still hold */
	.globl	cache_drop
cache_drop:
	mov	r0, #0
	mcr	p15, 0, r0, c7, c6, 0
	bx	lr
	.ltorg
