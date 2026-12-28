/* SPDX-License-Identifier: MIT */
/*
 * The hardware as the firmware sees it. With SIM defined the same code runs on
 * the PC: registers are then functions that log the accesses.
 */
#ifndef HW_H
#define HW_H
#include "mfc.h"

typedef signed char s8;
typedef short s16;
typedef int s32;

/* so often we look whether the hardware has finished before we give up */
#ifndef WAIT
#define WAIT 4000000
#endif

#ifdef SIM
u32 sim_read(u32 reg);
void sim_write(u32 reg, u32 val);
#define RD(reg)		sim_read(reg)
#define WR(reg, val)	sim_write(reg, val)
#else
#define RD(reg)		REG(reg)
#define WR(reg, val)	(REG(reg) = (val))
#endif

static inline u32 at_most(u32 most, u32 v) { return v < most ? v : most; }	/* a value from the stream, which can be anything */

/* ---- the bit reader: reading these registers takes bits from the stream ---- */
static inline u32 u(u32 n) { return RD(0x3200 + 4 * n); }	/* 1 to 32 bits */
static inline u32 ue(void) { return RD(0x3500); }		/* Exp-Golomb */
static inline s32 se(void) { return (s32)RD(0x3504); }
static inline u32 more_data(void) { return RD(0x302c); }	/* more_rbsp_data() */

/* stream.c */
void stream_open(u32 addr, u32 end, u32 size);
int stream_next_nal(void);		/* header byte of the next unit, or -1 at the end */
u32 stream_pos(void);			/* bytes consumed */
void stream_seek(u32 pos);
u32 stream_bits(void);
void stream_goto(u32 pos);		/* in bits */
void stream_open_raw(u32 addr, u32 end, u32 size);	/* a stream without start codes */
void stream_open_mpeg4(u32 addr, u32 end, u32 size);
void stream_open_mpeg2(u32 addr, u32 end, u32 size);
void stream_open_h263(u32 addr, u32 end, u32 size);
int stream_next_picture(void);		/* the same for H.263 */
void stream_raw(u32 pos, u32 k, u32 n);
#define STREAM_STATE	18
void stream_save(u32 *to);
void stream_load_state(const u32 *from);

/* conceal.c */
struct planes { u32 to[2], from[2], stride[2], height, field; };	/* field: 1 only the top one, 2 the bottom one */
void conceal_none(void);
void conceal_add(u32 from, u32 to);
void conceal(const struct planes *p, u32 size, u32 w, u32 h, u32 (*at)(u32));
void copy_memory(u32 to, u32 from, u32 n);	/* bytes; it copies a multiple of 16 */

/* pic.c */
void core_reset(void);
/* the format, for all blocks */
enum { CORE_H264 = 0, CORE_MPEG4 = 1, CORE_MPEG2 = 2, CORE_VP8 = 4, CORE_HEVC = 6 };
void core_clear(u32 format, u32 encode);
/* starts the decoder and waits: 0 if all went well. tiles: more than one is left in this slice */
#define NEXT_BLOCK	0x10b4			/* row << 16 | column of the block that comes next */
#ifndef CORE_IDLE
#define CORE_IDLE	150000			/* 20 ms at the same block: it will not go on */
#endif
#define IRQ_STATUS	0x002c
#define IRQ_CORE		0x200
#ifndef CORE_WAIT
#define CORE_WAIT	5000000			/* a third of a second (measured); the largest pictures need less than 0.1 */
#endif
int core_run(u32 tiles);
void core_start(void);			/* the same in two steps */
int core_finish(u32 tiles);
#define CORE_TILE	0x10000		/* a tile is done, and the slice goes on in the next one */
#define CORE_STALL	(-1)			/* core_run(): it has stopped, reset it */
int core_next_tile(u32 tiles);

/* start.S */
void cache_drop(void);
void cache_also(const void *a, const void *b, const void *c);
void cache_usual(void);
void rest(void);			/* until the next reset */

/* h264.c */
int h264_open(void *memory);
int h264_header(void);
int h264_buffers(void);
int h264_frame(int last);
void h264_flush(void);
void h264_close(void);

/* hevc.c */
int hevc_open(void *memory);
int hevc_header(void);
int hevc_buffers(void);
int hevc_frame(int last);
void hevc_flush(void);
void hevc_close(void);

/* vp8.c */
int vp8_open(void *memory);
int vp8_header(void);
int vp8_buffers(void);
int vp8_frame(int last);
void vp8_flush(void);
void vp8_close(void);

/* mpeg4.c */
int mpeg2_open(void *memory);
int mpeg2_header(void);
int mpeg2_buffers(void);
int mpeg2_frame(int last);
void mpeg2_flush(void);
void mpeg2_close(void);
int mpeg4_open(void *memory);
int h263_open(void *memory);
int divx_open(void *memory);
int mpeg4_header(void);
int mpeg4_buffers(void);
int mpeg4_frame(int last);
void mpeg4_flush(void);
void mpeg4_close(void);

/* enc.c */
int enc_open(void *memory);
int enc_header(void);
int enc_buffers(void);
int enc_frame(int last);
void enc_flush_all(void);
void enc_close(void);
#define ANSWER(n)	(0x10000 | (n))		/* returned by a picture: another answer than "done" */

/* error codes of the driver interface, regs-mfc-v6.h and later */
#define ERR_UNSUPPORTED		1
#define ERR_INSTANCE		2
#define ERR_NO_SEQ_HEADER	95
#define ERR_INCOMPLETE_FRAME	124
#define ERR_TIMEOUT		140
#define ERR_WARNING		160

u32 divide(u32 a, u32 b);		/* pic.c; there is no instruction for it */

static inline void *zero(void *p, u32 n)
{
	volatile u8 *b = p;	/* not turned into a call of memset() */

	while (n--)
		*b++ = 0;
	return p;
}
#endif
