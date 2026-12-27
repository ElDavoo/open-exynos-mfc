// SPDX-License-Identifier: MIT
// Commands of the Linux driver
#include "hw.h"

static void answer(u32 cmd, int err)
{
	ERROR_CODE = err;
	HOST2RISC_CMD = 0;
	RISC2HOST_CMD = cmd;
	RISC2HOST_INT = 1;
	while (RISC2HOST_CMD)
		;
}

/* what each format has to offer, and where its state lies */
struct codec {
	int (*open)(void *memory), (*header)(void), (*buffers)(void), (*frame)(int last);
	void (*flush)(void), (*close)(void);
	u32 *start, *end;
};
#define STATE(name)	extern u32 __##name##_start[], __##name##_end[];
STATE(h264) STATE(hevc) STATE(vp8) STATE(mpeg4) STATE(mpeg2) STATE(enc)

static const struct codec h264 = { h264_open, h264_header, h264_buffers, h264_frame, h264_flush, h264_close, __h264_start, __h264_end };
static const struct codec hevc = { hevc_open, hevc_header, hevc_buffers, hevc_frame, hevc_flush, hevc_close, __hevc_start, __hevc_end };
static const struct codec vp8 = { vp8_open, vp8_header, vp8_buffers, vp8_frame, vp8_flush, vp8_close, __vp8_start, __vp8_end };
static const struct codec mpeg4 = { mpeg4_open, mpeg4_header, mpeg4_buffers, mpeg4_frame, mpeg4_flush, mpeg4_close, __mpeg4_start, __mpeg4_end };
static const struct codec mpeg2 = { mpeg2_open, mpeg2_header, mpeg2_buffers, mpeg2_frame, mpeg2_flush, mpeg2_close, __mpeg2_start, __mpeg2_end };
static const struct codec h263 = { h263_open, mpeg4_header, mpeg4_buffers, mpeg4_frame, mpeg4_flush, mpeg4_close, __mpeg4_start, __mpeg4_end };
static const struct codec divx = { divx_open, mpeg4_header, mpeg4_buffers, mpeg4_frame, mpeg4_flush, mpeg4_close, __mpeg4_start, __mpeg4_end };
static const struct codec encoder = { enc_open, enc_header, enc_buffers, enc_frame, enc_flush_all, enc_close, __enc_start, __enc_end };

static const struct codec *codec(u32 type)
{
	switch (type) {
	case 0: return &h264;
	case 3: return &mpeg4;
	case 4: return &divx;
	case 8: return &h263;
	case 13: return &mpeg2;
	case 14: return &vp8;
	case 17: return &hevc;
	case 20: case 23: case 24: case 25: case 26: return &encoder;
	}
	return 0;
}

/*
 * The instances. Each one has memory from the driver: first a copy of the state,
 * made when another instance of the same format has its turn, then (H.264, HEVC)
 * the parameter sets, which are used where they are.
 *
 * On sleep the processor is switched off. It starts again from the beginning, and
 * the table has to be there still.
 */
#define INSTANCES	16
#define PARAMETER_SETS	0x10000
#define ASLEEP		0x5a4c4545
static struct { const struct codec *codec; u32 *memory; } inst[INSTANCES] __attribute__((section(".keep")));
static u32 asleep __attribute__((section(".keep")));
#define PLACES		6
static int loaded[PLACES];			/* whose state lies in the places, + 1 */

static int *place(const struct codec *c)
{
	return &loaded[c->start == __h264_start ? 0 : c->start == __hevc_start ? 1 : c->start == __vp8_start ? 2 : c->start == __mpeg4_start ? 3 : c->start == __mpeg2_start ? 4 : 5];
}
static void copy(volatile u32 *to, const u32 *from, const u32 *end)
{
	while (from < end)
		*to++ = *from++;
}
static void save(int *p)
{
	if (*p)
		copy(inst[*p - 1].memory, inst[*p - 1].codec->start, inst[*p - 1].codec->end);
	*p = 0;
}
static const struct codec *current(void)
{
	u32 id = INSTANCE_ID;
	const struct codec *c;
	int *p;

	if (id >= INSTANCES || !inst[id].codec)
		return 0;
	c = inst[id].codec;
	p = place(c);
	if (*p != (int)id + 1) {
		save(p);
		copy(c->start, inst[id].memory, inst[id].memory + (c->end - c->start));
		*p = id + 1;
	}
	return c;
}

static int open(void)
{
	const struct codec *c = codec(CODEC_TYPE);
	u32 id;

	for (id = 0; id < INSTANCES && inst[id].codec; id++)
		;
	if (!c || id == INSTANCES)
		return ERR_UNSUPPORTED;
	cache_drop();
	save(place(c));
	inst[id].codec = c;
	inst[id].memory = (u32 *)(CONTEXT_ADDR - RISC_BASE);
	*place(c) = id + 1;
	zero(c->start, (c->end - c->start) * 4);
	RET_INSTANCE_ID = id;
	return c->open((u8 *)inst[id].memory + PARAMETER_SETS);
}

static void clear(void)
{
	u32 i;

	for (i = 0; i < INSTANCES; i++)
		inst[i].codec = 0;
	for (i = 0; i < PLACES; i++)
		loaded[i] = 0;
	asleep = 0;
}

int main(void)
{
	WR(0x0038, 0xaff);		/* interrupts, only their status is used */
	WR(0x10f0, 1);
	WR(0x0040, 1);
	if (asleep != ASLEEP)
		clear();
	answer(R2H_FW_STATUS, 0);
	for (;;) {
		const struct codec *c;
		u32 cmd, i;
		int err;

		while (!HOST2RISC_INT)
			;
		HOST2RISC_INT = 0;
		cmd = HOST2RISC_CMD;
		switch (cmd) {
		case H2R_SYS_INIT:
			clear();
			FW_VERSION = 0x00261225;	/* yy mm dd */
			answer(R2H_SYS_INIT, 0);
			break;
		case H2R_OPEN:
			err = open();
			answer(err ? R2H_ERR : R2H_OPEN, err);
			break;
		case H2R_SEQ_HEADER:
		case H2R_INIT_BUFS:
		case H2R_FRAME_START:
		case H2R_LAST_FRAME:
		case H2R_FLUSH:
		case H2R_CLOSE:
			c = current();
			if (!c) {
				answer(cmd == H2R_CLOSE ? R2H_CLOSE : R2H_ERR, ERR_INSTANCE);
				break;
			}
			switch (cmd) {
			case H2R_SEQ_HEADER:
				err = c->header();
				answer(err ? R2H_ERR : R2H_SEQ_DONE, err);
				break;
			case H2R_INIT_BUFS:
				err = c->buffers();
				answer(err ? R2H_ERR : R2H_INIT_BUFS, err);
				break;
			case H2R_FLUSH:
				c->flush();
				answer(R2H_FLUSH, 0);
				break;
			case H2R_CLOSE:
				c->close();
				*place(c) = 0;
				inst[INSTANCE_ID].codec = 0;
				answer(R2H_CLOSE, 0);
				break;
			default:
				err = c->frame(cmd == H2R_LAST_FRAME);
				if (err & ANSWER(0))
					answer(err & 0xff, 0);
				else
					answer(err ? R2H_ERR : R2H_FRAME_DONE, err);
			}
			break;
		case H2R_SLEEP:
			for (i = 0; i < PLACES; i++)
				save(&loaded[i]);
			asleep = ASLEEP;
			answer(R2H_SLEEP, 0);
			rest();
			break;
		case H2R_WAKEUP:
			asleep = 0;
			answer(R2H_WAKEUP, 0);
			break;
		case H2R_ABORT:	answer(R2H_ABORT, 0); break;
		case 0:		break;
		default:	answer(R2H_ERR, ERR_UNSUPPORTED);
		}
	}
}
