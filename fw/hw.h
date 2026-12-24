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

#ifdef SIM
u32 sim_read(u32 reg);
void sim_write(u32 reg, u32 val);
#define RD(reg)		sim_read(reg)
#define WR(reg, val)	sim_write(reg, val)
#else
#define RD(reg)		REG(reg)
#define WR(reg, val)	(REG(reg) = (val))
#endif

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

/* pic.c */
void core_reset(void);
void core_clear(void);
int core_run(void);			/* starts the decoder and waits, 0 if all went well */

/* main.c */
extern u32 base;			/* address of the firmware for the hardware */

/* h264.c */
int h264_open(void);
int h264_header(void);
int h264_buffers(void);
int h264_frame(int last);
void h264_flush(void);
void h264_close(void);

/* error codes of the driver interface, regs-mfc-v6.h and later */
#define ERR_UNSUPPORTED		1
#define ERR_NO_SEQ_HEADER	95
#define ERR_INCOMPLETE_FRAME	124
#define ERR_TIMEOUT		140
#define ERR_WARNING		160

static inline void *zero(void *p, u32 n)
{
	volatile u8 *b = p;	/* not turned into a call of memset() */

	while (n--)
		*b++ = 0;
	return p;
}
#endif
