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
	u32 v, n = WAIT;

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

static u32 data_size;
static void open_as(u32 addr, u32 end, u32 size, u32 escaped, u32 kind, u32 raw)
{
	data_size = size;
	WR(0x3124, 0);
	WR(STREAM_RESET, 1);
	WR(0x3060, 0);
	WR(0x306c, 0x10);
	WR(0x3068, 0);
	WR(0x3064, 0);
	WR(STREAM_CODEC, 3);
	WR(0x303c, 0);
	WR(0x3038, escaped);			/* 00 00 03 as in H.264 */
	WR(0x3058, kind);
	WR(0x305c, raw);
	WR(STREAM_START, addr);
	WR(STREAM_END, end);
	WR(0x3008, 0xffffffff);
	WR(0x300c, 0xffffffff);
	WR(STREAM_SIZE, size);
	stream_load();
}
void stream_open(u32 addr, u32 end, u32 size) { open_as(addr, end, size, 1, 0, 0); }
void stream_open_raw(u32 addr, u32 end, u32 size) { open_as(addr, end, size, 0, 0, 1); }
void stream_open_mpeg4(u32 addr, u32 end, u32 size) { open_as(addr, end, size, 0, 2, 0); }
void stream_open_mpeg2(u32 addr, u32 end, u32 size) { open_as(addr, end, size, 0, 0, 0); }
void stream_open_h263(u32 addr, u32 end, u32 size) { open_as(addr, end, size, 0, 1, 1); }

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

/*
 * Several streams in turn, one for each partition of VP8: the buffer with its
 * 16 entries is divided, and the state of the unit saved and loaded in between.
 */
static const u16 state[STREAM_STATE] = {
	0x301c, 0x3060, 0x3068, 0x3018, 0x3064, 0x3080, 0x3070, 0x3074, 0x3078, 0x307c, 0x3084, 0x3020, 0x3088, 0x308c,
	0x3110, 0x30d0, 0x30d4, 0x30d8,
};
static void idle(void)
{
	u32 n = WAIT;

	while (RD(0x304c) && --n)
		;
}
void stream_save(u32 *to)
{
	u32 i;

	idle();
	for (i = 0; i < STREAM_STATE; i++)
		to[i] = RD(state[i]);
}
void stream_load_state(const u32 *from)
{
	u32 i;

	idle();
	for (i = 0; i < STREAM_STATE; i++)
		WR(state[i], from[i]);
}

/* the entropy decoder begins at this byte, stream k of n */
void stream_raw(u32 pos, u32 k, u32 n)
{
	u32 first = n == 1 ? 0 : k * (n == 8 ? 2 : n == 4 ? 4 : 8), i;

	idle();
	WR(0x306c, n == 8 ? 2 : n == 4 ? 4 : n == 2 ? 8 : 16);
	WR(0x3060, first);
	WR(0x3068, first);
	WR(0x3064, first);
	idle();
	WR(STREAM_RESET, 1);
	WR(STREAM_RESET, 0);
	WR(STREAM_FETCH_POS, pos & ~15u);
	WR(STREAM_POS, pos & ~15u);
	stream_load();
	for (i = pos & 15; i; i--)
		(void)RD(STREAM_BYTE);
	WR(STREAM_BITS, 1);
	WR(STREAM_BITS, 2);
	poll(STREAM_BITS_READY);
}

/* the position in bits since the start of the data, and going there, after a reset for example */
static u32 bits_from;
u32 stream_bits(void) { return 8 * bits_from + RD(0x3110); }
void stream_goto(u32 pos)
{
	stream_seek(pos >> 3);
	bits_from = pos >> 3;
	WR(STREAM_BITS, 1);
	WR(STREAM_BITS, 2);
	poll(STREAM_BITS_READY);
	if (pos & 7)
		(void)u(pos & 7);
}

/*
 * To the next start code. The search looks at the 16 bytes that it fetched and
 * so also finds a start code behind the end of the data, where a buffer that is
 * used again still has an old picture. Taking a byte there stops this processor
 * for good, so all n bytes of the start code have to be in the data.
 */
static int search(u32 n)
{
	u32 found;

	WR(STREAM_FOUND, 0);
	WR(STREAM_CMD, 8);
	found = poll(STREAM_FOUND);
	WR(STREAM_FOUND, 0);
	WR(STREAM_CMD, 0);
	return found & 1 && RD(STREAM_POS) + n <= data_size;
}
int stream_next_nal(void)
{
	u32 head, n = 8;

	if (!search(4))
		return -1;
	while (RD(STREAM_BYTE) != 1 && --n)	/* 00 00 01 */
		;
	head = RD(STREAM_BYTE);
	bits_from = RD(STREAM_POS);
	WR(STREAM_BITS, 1);
	WR(STREAM_BITS, 2);
	poll(STREAM_BITS_READY);
	return head & 0xff;
}

/* H.263: 22 bits 0000 0000 0000 0000 1000 00, the search stops after the first two bytes */
int stream_next_picture(void)
{
	u32 i;

	if (!search(3))
		return -1;
	for (i = 0; i < 2; i++)
		(void)RD(STREAM_BYTE);
	WR(STREAM_BITS, 1);
	WR(STREAM_BITS, 2);
	poll(STREAM_BITS_READY);
	return u(6) == 0x20 ? 0 : -1;
}
