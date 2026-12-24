// SPDX-License-Identifier: MIT
/*
 * The stream unit: finds NAL units, removes the emulation prevention bytes and
 * feeds the bit reader and the entropy decoder.
 */
#include "hw.h"

#define STREAM_START		0x3000	/* first byte, address */
#define STREAM_END		0x3004	/* end of the buffer, address */
#define STREAM_SIZE		0x3010	/* bytes of data */
#define STREAM_FETCH_POS	0x3018	/* 16 byte aligned */
#define STREAM_POS		0x301c
#define STREAM_CODEC		0x3034	/* 3: start codes and emulation bytes of H.264 */
#define STREAM_CMD		0x3040	/* 1: load, 2: run, 8: search a start code */
#define STREAM_BITS		0x3044	/* 1: reset, 2: start the bit reader */
#define STREAM_RESET		0x3048	/* 1: reset, 2: start fetching */
#define STREAM_BYTE		0x3050	/* reading takes the next raw byte */
#define STREAM_READY		0x3118
#define STREAM_BITS_READY	0x311c
#define STREAM_FOUND		0x3140	/* bit 0: start code, bit 1: end of the data */

static u32 poll(u32 reg)
{
	u32 v, n = 4000000;

	do
		v = RD(reg);
	while (!v && --n);
	return v;
}

static void stream_load(void)
{
	WR(STREAM_CMD, 1);
	WR(STREAM_RESET, 2);
	while (RD(STREAM_RESET))
		;
	WR(STREAM_CMD, 2);
	poll(STREAM_READY);
}

void stream_open(u32 addr, u32 end, u32 size)
{
	WR(0x3124, 0);
	WR(STREAM_RESET, 1);
	WR(0x3060, 0);
	WR(0x306c, 0x10);
	WR(0x3068, 0);
	WR(0x3064, 0);
	WR(STREAM_CODEC, 3);
	WR(0x303c, 0);
	WR(0x3038, 1);
	WR(0x3058, 0);
	WR(0x305c, 0);
	WR(STREAM_START, addr);
	WR(STREAM_END, end);
	WR(0x3008, 0xffffffff);
	WR(0x300c, 0xffffffff);
	WR(STREAM_SIZE, size);
	stream_load();
}

u32 stream_pos(void)
{
	return RD(STREAM_POS);
}

/* the entropy decoder reads ahead: go back to where it said it stopped */
void stream_seek(u32 pos)
{
	u32 n;

	WR(0x3068, 0);
	WR(0x3064, 0);
	WR(STREAM_RESET, 1);
	WR(STREAM_RESET, 0);
	WR(STREAM_FETCH_POS, pos & ~15u);
	WR(STREAM_POS, pos & ~15u);
	stream_load();
	for (n = pos & 15; n; n--)
		(void)RD(STREAM_BYTE);
}

int stream_next_nal(void)
{
	u32 found, head, n = 8;

	WR(STREAM_FOUND, 0);
	WR(STREAM_CMD, 8);
	found = poll(STREAM_FOUND);
	WR(STREAM_FOUND, 0);
	WR(STREAM_CMD, 0);
	if (!(found & 1))
		return -1;
	while (RD(STREAM_BYTE) != 1 && --n)	/* 00 00 01 */
		;
	head = RD(STREAM_BYTE);
	WR(STREAM_BITS, 1);
	WR(STREAM_BITS, 2);
	poll(STREAM_BITS_READY);
	return head & 0xff;
}
