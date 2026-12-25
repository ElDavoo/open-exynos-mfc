/* SPDX-License-Identifier: MIT */
#ifndef H264_H
#define H264_H
#include "hw.h"

#define MAX_BUFS	32	/* picture buffers of the driver */
#define MAX_PICS	34	/* pictures we may know at the same time */
#define TOP		1
#define BOTTOM		2
#define FRAME		3

struct sps {
	u8 valid, profile, level, constraints;
	u8 chroma_format, log2_frame_num, poc_type, log2_poc_lsb;
	u8 delta_poc_zero, poc_cycle, num_refs, gaps;
	u8 frame_only, mbaff, direct8, scaling;
	u16 mb_w, mb_h;				/* of a frame */
	u16 crop[4];				/* left right top bottom, luma samples */
	s32 poc_non_ref, poc_bottom;
	s32 poc_ref[256];
	u8 has_reorder, reorder, buffering;
	u8 list4[6][16], list8[2][64];
};

struct pps {
	u8 valid, sps, cabac, bottom_poc;
	u8 refs[2], weighted, bipred;
	s8 qp, cb_qp, cr_qp;
	u8 deblock, constrained, redundant;
	u8 t8x8, scaling;
	u8 list4[6][16], list8[2][64];
};

struct pic {
	s32 poc[2];
	s32 frame_num, wrap;
	u32 order;				/* counts IDR pictures and MMCO 5 */
	u8 used, fields;			/* fields: decoded so far, TOP | BOTTOM */
	u8 shrt, lng;				/* fields used for short and long-term reference */
	u8 lt_idx, show, missing, buf, mv, slot, type, ref, idr, paired;
	u32 crop[2];
	u32 id;					/* counts all pictures */
	u32 store[32];				/* id of the picture that had each number */
};

struct weight { s16 w, o; };

struct slice {
	u8 nal, ref_idc, idr, type;		/* type: 0 P, 1 B, 2 I */
	u8 pps, structure, direct_spatial, cabac_init;
	u8 nref[2], deblock, sp;
	s8 alpha, beta;
	s8 qp;
	u32 first_mb, frame_num, idr_id, poc_lsb;
	s32 delta_bottom, delta_poc[2];
	u8 wlog2[2];
	struct weight w[2][32][3];
	u8 mod_n[2];
	struct { u8 op; u32 v; } mod[2][66];
	u8 mark_n, no_output, long_idr, adaptive;
	struct { u8 op; u32 a, b; } mark[66];
};

/* a reference: a picture and which of its fields */
struct ref { struct pic *p; u8 fields; };

extern struct sps *sps;		/* 32, in the memory of the instance */
extern struct pps *pps;		/* 256 */

int parse_sps(void);
int parse_pps(void);
int parse_slice(struct slice *s, int nal);
#endif
