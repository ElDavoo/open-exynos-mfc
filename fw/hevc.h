/* SPDX-License-Identifier: MIT */
#ifndef HEVC_H
#define HEVC_H
#include "hw.h"

#define HEVC_REFS	16
#define HEVC_BUFS	32

/* 7.3.7: pictures before and after in the order of output */
struct rps {
	u8 neg, pos;
	s16 delta[HEVC_REFS];			/* first the negative ones, the nearest first */
	u8 used[HEVC_REFS];
};
/* scaling lists in the order of transmission (diagonal scan) */
struct lists {
	u8 l4[6][16], l8[6][64], l16[6][64], l32[2][64];
	u8 dc16[6], dc32[2];
};
struct hsps {
	u8 valid, chroma, depth_y, depth_c, log2_poc_lsb;
	u8 dpb, reorder, latency;		/* of the highest temporal layer */
	u8 min_cb, ctb, min_tb, max_tb, depth_inter, depth_intra;
	u8 scaling, scaling_data, amp, sao, pcm, pcm_y, pcm_c, pcm_min, pcm_max, pcm_no_filter;
	u8 n_rps, long_term, n_lt, lt_used[33], tmvp, strong;
	u16 w, h, crop[4];			/* left, right, top, bottom, in luma samples */
	u16 lt_poc[33];
	struct rps rps[65];
	struct lists lists;
};
struct hpps {
	u8 valid, sps, dependent, output_flag, extra_bits, sign_hiding, cabac_init;
	u8 nref[2], constrained, tskip, cu_qp_delta, qp_delta_depth, slice_chroma, weighted, bipred;
	u8 bypass, tiles, wpp, cols, rows, uniform, across_tiles, across_slices;
	u8 db_control, db_override, db_off, scaling_data, mod_present, par_merge, extension;
	s8 qp, cb, cr, beta, tc;
	u16 col[20], row[22];
	struct lists lists;
};
struct hweight { s16 w, o; };
struct hslice {
	u8 nal, tid, first, no_output, pps, dependent, type;	/* type: 0 B, 1 P, 2 I */
	u8 whole;				/* read to its end, and in use: a dependent slice can follow */
	u8 output, idx, tmvp, sao_y, sao_c, nref[2], mod[2], mvd_zero, cabac_init, col_l0, col_ref;
	u8 merge, db_override, db_off, across, n_lt, total, rps_bits;
	s8 qp, cb, cr, beta, tc;
	u8 mod_e[2][16], wlog2[2];
	struct hweight w[2][16][3];
	u16 poc_lsb, lt_poc[33];
	u8 lt_used[33], lt_msb[33];
	u32 addr, lt_delta[33], entries;
	struct rps st;
};
extern struct hsps *hsps;	/* 16, in the memory of the instance */
extern struct hpps *hpps;	/* 64 */
int hevc_sps(void);
int hevc_pps(void);
int hevc_slice(struct hslice *s, u32 nal, u32 tid);
#define IRAP(n)	((n) >= 16 && (n) <= 23)
#define IDR(n)	((n) == 19 || (n) == 20)
#endif
