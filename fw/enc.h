/* SPDX-License-Identifier: MIT */
/* The encoders. ENCODER.md describes the hardware and what the driver can ask for. */
#ifndef ENC_H
#define ENC_H
#include "hw.h"

enum { PIC_I, PIC_P };				/* as the core counts them */
enum { ENC_H264 = 20, ENC_MPEG4 = 23, ENC_H263 = 24, ENC_VP8 = 25, ENC_HEVC = 26 };	/* the driver's numbers */
#define STORES	8				/* reconstructed pictures */
#define LAYERS	7

struct store {					/* a reconstructed picture, and what the motion search keeps of it */
	u32 luma, chroma, motion;		/* addresses from the driver */
	u32 number;				/* of the picture in it, counting coded ones */
	u32 distance;				/* from there to its own reference; 0: it has no motion vectors */
	u32 position;				/* in the pattern of temporal layers */
};
#define NOWHERE	0xff				/* position: not a reference */

struct enc {
	/* the sequence */
	u32 codec, profile;			/* profile: the driver's register, with the level */
	u32 w, h, mbw, mbh;			/* in pixels and macroblocks */
	u32 cr_first, pad, stride[2], crop;
	u32 options, copt;			/* of all formats, of this format */
	u32 gop, layers;
	u32 slice_mode, slice_mbs, slice_bits;
	u32 over;				/* bits by which the last slices of limited size passed the mark */
	u32 range_x, range_y;			/* of the motion search */
	u32 qp[2], qp_min, qp_max;
	u32 layer_qp[LAYERS];			/* the first is NOT_CODED: as for other pictures */
	u32 rate_on, rate_mbs;			/* rate control, also within the picture */
	u32 level_rate;				/* kbit/s that the level of the stream allows */
	u32 rate, fps_num, fps_den, fps16;	/* bits per second; pictures, also in 1/16. fps16 = 0: not known */
	/* memory */
	u32 stores, scratch;
	u32 own_motion, motion_size;		/* not 0: the motion memories are here in the work memory */
	u32 flags, small, column;		/* motion memory: where the vectors and the small picture begin; bytes of its columns */
	struct store s[STORES];
	/* the picture */
	u32 stream, stream_size, start;		/* start: where the picture data begin, behind parameter sets */
	u32 source[2];
	u32 type;				/* all I pictures are key pictures: decoding can start there */
	u32 forced, wanted;			/* a key picture for the driver; one that is still owed */
	u32 count, coded, since_key;		/* pictures from the driver; coded ones; from the driver since the last key picture */
	u32 position, layer, keep;		/* temporal layers; keep: other pictures refer to this one */
	struct store *cur, *ref;		/* ref: 0 for the first picture */
	u32 q;					/* its QP */
	u32 bits;				/* what it took */
};
extern struct enc e;

/* what a format has to do */
struct format {
	u32 core;				/* number for the core */
	u32 (*sizes)(u32 *scratch);		/* number of stores and work memory */
	void (*headers)(void);			/* of the sequence */
	int (*picture)(void);
	void (*done)(void);			/* the picture is good, get ready for the next one */
	void (*tick)(void);			/* a picture of the source is over, coded or not; may be 0 */
	u32 (*step)(u32 qp);			/* quantiser step, for the rate control: 16 is 1 */
	u32 coarsest;				/* QP */
};
extern const struct format *f;			/* the one of e.codec */
extern const struct format enc_h264, enc_mpeg4, enc_hevc, enc_vp8;
void enc_lambda(void);

/* enc.c: the bit writer for headers. n bits, or codes of variable length as in H.264 */
static inline void put(u32 n, u32 v) { WR(0x3400 + 4 * n, v); }
static inline void put_ue(u32 v) { WR(0x3508, v); }
static inline void put_se(s32 v) { WR(0x350c, (u32)v); }
void unit_begin(void);				/* the bits are counted from here */
void nal_begin(void);				/* start code */
void nal_end(void);				/* stop bit, zeros up to the next byte */
void nal_data(void);				/* the core goes on from here */
void enc_out(u32 start, u32 size, u32 escaped);	/* where the stream goes */
void enc_out_modes(u32 start, u32 size);
void enc_start(void);				/* the core */
int enc_finish(void);				/* waits: 0, or an error */
int enc_run(void);				/* both */
/* all slices of a picture, with n units each; 0: with a limited number of bytes */
int enc_slices(u32 across, u32 total, u32 n, void (*begin)(void), void (*header)(u32 at));
void enc_motion(u32 flags);			/* layout of the motion memory, for formats with macroblocks */
int enc_flush(void);				/* all bytes to the memory */
void enc_copy(u32 to, u32 from, u32 n);		/* bytes, by the copy engine */
int until(u32 reg, u32 mask, u32 val);
int enc_wait(u32 reg, u32 mask, u32 val);	/* the same while the core writes; ENC_FULL: it did not fit */
static inline u32 enc_units(u32 all)		/* n for enc_slices(), as the driver wants it */
{
	return e.slice_mode == 1 && e.slice_mbs ? e.slice_mbs : e.slice_mode == 2 && e.slice_bits >= 8 ? 0 : all;
}
void enc_common(u32 unit_w, u32 unit_h);	/* the registers that all formats share */
void enc_table(const u32 *t);			/* register << 16 | value, up to 0 */
void enc_layers(u32 qp);
int enc_needed(const struct store *s, u32 from);	/* by a picture at this position of the pattern or behind it */
/* a byte in a buffer of the driver */
#ifdef SIM
#define POKE(addr, val)	(void)(val)
#else
#define POKE(addr, val)	(*(volatile u8 *)((addr) - RISC_BASE) = (val))
#endif
#define ENC_FULL	0x1000			/* error: the stream does not fit into the buffer */

/*
 * Some constants of ours are better than those of the original. Built with -DSAME the
 * firmware takes the original's, and must give the same slices: a good test.
 */
#ifdef SAME
#define TUNED(ours, original)	(original)
#else
#define TUNED(ours, original)	(ours)
#endif

/* enc_rate.c */
void enc_rate_unit(void);			/* the core's own rate control */
void rate_open(void);
void rate_change(void);				/* the driver has changed the bit or frame rate */
u32 rate_before(void);				/* QP for the picture; NOT_CODED: leave it out */
int rate_after(int error);			/* 0, or: */
enum { AGAIN = 1, LEAVE_OUT = 2 };		/* once more, with the new e.q; forget it */
#define NOT_CODED	0xff
#endif
