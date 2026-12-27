// SPDX-License-Identifier: MIT
/*
 * The decoder core as a whole: reset and start. The pipeline consists of
 * blocks of 4 KiB of registers each:
 *   0x1000 control        0x2000 entropy decoder and motion vectors
 *   0x3000 stream unit    0x5000 (other codecs)
 *   0x6000 picture output 0x8000 residual
 *   0x9000 inter prediction  0xa000 reference pictures  0xb000 deblocking
 */
#include "hw.h"

#define IRQ_CLEAR	0x0030
#define CORE_START	0x1030
#define CORE_STATUS	0x1038	/* 1: slice done */
#define CORE_NEXT_TILE	0x1140
#define BLOCK_RESET	0x1070
#define BUS_IDLE	0x7018

static const u16 core_zero[] = {
	0x1000, 0x1004, 0x1008, 0x100c, 0x1010, 0x1014, 0x1018, 0x101c, 0x1020, 0x1024, 0x1028,
	0x102c, 0x1030, 0x1040, 0x1044, 0x1048, 0x1050, 0x105c, 0x10c0, 0x10c4, 0x10dc, 0x10e0,
	0x10e4, 0x10f4, 0x1130, 0x7020, 0x7110, 0x7200, 0x7204,
};
static const u16 block_format[] = {
	0x1004, 0x2004, 0x5004, 0x5204, 0x5404, 0x5604, 0x5804, 0x5a04, 0xe028, 0x6004, 0x8004, 0x9004, 0xb004, 0xc004,
};
static const u16 block_mode[] = {
	0x1000, 0x2000, 0x303c, 0x5000, 0x5400, 0x5600, 0x5800, 0x5a00, 0x6000, 0x8000, 0x9000, 0xb000, 0xc000, 0xe04c, 0xa000,
};

void core_reset(void)
{
	u32 i, idle;

	WR(BLOCK_RESET, 0xfee);
	for (i = idle = 0; i < 100000 && idle < 5; i++)
		idle = RD(BUS_IDLE) ? 0 : idle + 1;
	WR(BLOCK_RESET, 0);
	WR(0x303c, 0);
	WR(0x2f18, 3);
	WR(0x3034, 3);
	WR(0x9020, 3);
	WR(0x1144, 0);
	WR(CORE_STATUS, 0);
	WR(0x1034, 0);
	WR(0x10f0, 1);
	for (i = 0; i < sizeof(core_zero) / 2; i++)
		WR(core_zero[i], 0);
	WR(0x1058, 0x10);
	/* order of the bytes in memory */
	WR(0x7100, 0x76543210);
	WR(0x7104, 0xfedcba98);
	WR(0x7108, 0x76543210);
	WR(0x710c, 0xfedcba98);
}

/* gives all blocks the format, and resets them for decoding (0) or encoding (1) */
void core_clear(u32 format, u32 encode)
{
	u32 i;

	for (i = 0; i < sizeof(block_format) / 2; i++)
		WR(block_format[i], format);
	for (i = 0; i < sizeof(block_mode) / 2; i++)
		WR(block_mode[i], encode);
}

/* waits for the end of the slice, or of a tile within it: then register 0x1144 becomes 3 */
/*
 * Damaged data can stop the core for good: it waits for bits that never come. Each wait
 * has its own limit; after CORE_STALL the core needs a reset.
 */
int core_finish(u32 tiles)
{
	u32 st = 0, n = CORE_WAIT, tile = 0, at, was = ~0u, same = 0;

	/* working, the core comes to another block all the time */
	while (!(RD(IRQ_STATUS) & IRQ_CORE) && --n && ++same < CORE_IDLE) {
		at = RD(NEXT_BLOCK);
		if (at != was)
			same = 0;
		was = at;
	}
	n = same < CORE_IDLE ? n : 0;
	/* the status follows a moment after the interrupt */
	for (n = n ? CORE_WAIT : 1; !(st = RD(CORE_STATUS)) && !tile && --n;)
		tile = tiles && RD(0x1144) == 3;
	WR(IRQ_CLEAR, IRQ_CORE);
	WR(IRQ_CLEAR, 0);
	if (!st)
		st = RD(CORE_STATUS);
	WR(0x1144, 0);
	/* the line memories may only be switched while the bus is idle: otherwise the whole chip hangs */
	for (n = CORE_WAIT; RD(BUS_IDLE) && --n;)
		;
	WR(CORE_STATUS, 0);
	return !n ? CORE_STALL : st == 1 ? 0 : st ? (int)st : tile ? CORE_TILE : CORE_STALL;
}
void core_start(void)
{
#ifdef LAB	/* what does this register do? See mfctool */
	u32 i;

	for (i = 0; i < RD(0xf7f8) && i < 31; i++)
		WR(RD(0xf700 + 8 * i), RD(0xf704 + 8 * i));
#endif
	WR(IRQ_CLEAR, IRQ_CORE);
	WR(IRQ_CLEAR, 0);
	WR(0x1144, 0);
	WR(CORE_STATUS, 0);
	WR(CORE_START, 1);
}
int core_run(u32 tiles)
{
	core_start();
	return core_finish(tiles);
}
int core_next_tile(u32 tiles)
{
	u32 n = WAIT;

	WR(0x1144, 0);
	WR(CORE_STATUS, 0);
	while (!RD(0x311c) && --n)
		;
	WR(CORE_NEXT_TILE, 1);
	return core_finish(tiles);
}

u32 divide(u32 a, u32 b)
{
	u32 q = 0, i;

	for (i = 32; i--;)
		if (b << i >> i == b && a >= b << i) {
			a -= b << i;
			q |= 1u << i;
		}
	return q;
}

#ifndef SIM
/* what the compiler expects of a library */
u32 __aeabi_uidiv(u32 a, u32 b) { return divide(a, b); }
int __aeabi_idiv(int a, int b)
{
	u32 q = divide(a < 0 ? -(u32)a : (u32)a, b < 0 ? -(u32)b : (u32)b);

	return (a < 0) == (b < 0) ? (int)q : -(int)q;
}
void __aeabi_memcpy(volatile u8 *to, const u8 *from, u32 n)
{
	while (n--)
		*to++ = *from++;
}
#endif
