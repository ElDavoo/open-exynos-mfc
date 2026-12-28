// SPDX-License-Identifier: MIT
/*
 * MPEG-4 Part 2 (ISO/IEC 14496-2, Simple and Advanced Simple profile) and H.263
 * (with the annexes D, F, I, J, K and T), and DivX 3.11 (MS-MPEG4 version 3). The decoder core takes one video packet,
 * group of blocks or slice at a time, and leaves the bit reader at the next one.
 */
#include "hw.h"

#define MAX_BUFS	32
#define PEEK(n)		RD(0x3300 + 4 * (n))	/* the next bits, without taking them */
#define BITS_READ	0x3110

enum { VOP_I, VOP_P, VOP_B, VOP_S };

static struct {
	/* sequence */
	u32 divx, h263, verid, low_delay, w, h, res, inc_bits, interlaced, obmc_off, sprite, points, accuracy, bright;
	u32 quant_type, qpel, complexity, est[3], resync_off, parted, rvlc, newpred, reduced;
	/* picture */
	u32 type, coded, rounding, dc_thr, top_first, alt_scan, quant, fcode_f, fcode_b, time_inc;
	s32 traj[4][2];
	/* H.263 */
	u32 tr, format, umv, umv_free, sac, ap, pb, aic, deblock, slices, rps, isd, aiv, mq, plus, custom_clock, cpm, rtype;
	/* DivX 3.11: the tables */
	u32 luma_table, chroma_table, dc_table, mv_table, skips, flip;
	/* packet */
	u32 x, y;
} f;

static u8 intra[64], inter[64];			/* row by row */
static u32 configured, conf_w, conf_h, w_mb, h_mb, valid, started;
static u32 n_bufs, stride[2], scratch, luma[MAX_BUFS], chroma[MAX_BUFS];
static int ref[2], older, held;			/* past and future reference; a picture that waits for its turn */
static u8 held_type, future_type;
static u32 time_base, last_base, time_ref[2];	/* seconds; times of the references in units of 1 / res */
static s32 trb, trd;

#ifdef SIM
u32 sim_marker;
void sim_note(const char *name, u32 bits);	/* where a field lies, to change it in a test video */
#define NOTE(name, n)	sim_note(name, n)
#else
#define NOTE(name, n)
#endif

/* ---- MPEG-4 ---- */
static void marker(void) { u(1); }

static const u8 zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};
/* 7.4.4: the matrices that hold without others, in rows */
static u32 standard(u32 inter_, u32 i)
{
	static const u8 a[64] = {
		8, 17, 18, 19, 21, 23, 25, 27, 17, 18, 19, 21, 23, 25, 27, 28, 20, 21, 22, 23, 24, 26, 28, 30, 21, 22, 23, 24, 26, 28, 30, 32,
		22, 23, 24, 26, 28, 30, 32, 35, 23, 24, 26, 28, 30, 32, 35, 38, 25, 26, 28, 30, 32, 35, 38, 41, 27, 28, 30, 32, 35, 38, 41, 45,
	};
	static const u8 b[64] = {
		16, 17, 18, 19, 20, 21, 22, 23, 17, 18, 19, 20, 21, 22, 23, 24, 18, 19, 20, 21, 22, 23, 24, 25, 19, 20, 21, 22, 23, 24, 26, 27,
		20, 21, 22, 23, 25, 26, 27, 28, 21, 22, 23, 24, 26, 27, 28, 30, 22, 23, 24, 26, 27, 28, 30, 31, 23, 24, 25, 27, 28, 30, 31, 33,
	};

	return inter_ ? b[i] : a[i];
}
static void matrix(u8 *to, u32 inter_)
{
	u32 i, v = 0;

	if (!u(1)) {
		for (i = 0; i < 64; i++)
			to[i] = standard(inter_, i);
		return;
	}
	for (i = 0; i < 64; i++) {
		u32 n = u(8);

		if (!n)
			break;
		v = n;
		to[zigzag[i]] = v;
	}
	for (; i < 64; i++)
		to[zigzag[i]] = v;
}

/* 6.2.3: VideoObjectLayer(), without the start code */
static int layer(u32 verid)
{
	u32 shape, i, type;

	u(1);
	type = u(8);
	f.verid = verid;
	if (u(1)) {
		f.verid = u(4);
		u(3);
	}
	if (u(4) == 15)
		u(16);
	f.low_delay = type == 1;			/* Simple: there are no B pictures */
	if (u(1)) {
		u(2);
		f.low_delay = u(1);
		if (u(1)) {
			for (i = 0; i < 3; i++) {
				u(15);
				marker();
			}
			u(3);
			u(11);
			marker();
			u(15);
			marker();
		}
	}
	shape = u(2);
	marker();
	f.res = u(16);
	marker();
	if (shape || !f.res)
		return -1;
	for (f.inc_bits = 1; f.inc_bits < 16 && (f.res - 1) >> f.inc_bits; f.inc_bits++)
		;
	if (u(1))
		u(f.inc_bits);
	marker();
	f.w = u(13);
	marker();
	f.h = u(13);
	marker();
	f.interlaced = u(1);
	NOTE("obmc_off", 1);
	f.obmc_off = u(1);
	f.sprite = u(f.verid == 1 ? 1 : 2);
	f.points = f.accuracy = f.bright = 0;
	if (f.sprite == 1 || f.sprite == 3)
		return -1;				/* a static sprite: Main profile */
	if (f.sprite) {
		f.points = u(6);
		NOTE("accuracy", 2);
		f.accuracy = u(2);
		f.bright = u(1);
		if (f.points > 3)
			return -1;
	}
	if (u(1))
		return -1;				/* not 8 bits */
	f.quant_type = u(1);
	if (f.quant_type) {
		matrix(intra, 0);
		matrix(inter, 1);
	}
	f.qpel = f.verid == 1 ? 0 : u(1);
	f.complexity = !u(1);
	f.est[0] = f.est[1] = f.est[2] = 0;
	if (f.complexity) {				/* 6.2.3.1: numbers in the picture header, to be skipped */
		u32 m = u(2), v;

		if (m > 1)
			return -1;
		if (!u(1))
			for (i = 0; i < 6; i++) {
				v = u(1) * 8;
				f.est[0] += v;
				f.est[1] += v;
				f.est[2] += v;
			}
		if (!u(1)) {
			v = u(1) * 8;			/* intra blocks */
			f.est[0] += v;
			f.est[1] += v;
			f.est[2] += v;
			for (i = 0; i < 3; i++) {
				v = u(1) * 8;
				f.est[1] += v;
				f.est[2] += v;
			}
		}
		marker();
		if (!u(1))
			for (i = 0; i < 4; i++) {
				v = u(1) * (i == 3 ? 4 : 8);
				f.est[0] += v;
				f.est[1] += v;
				f.est[2] += v;
			}
		if (!u(1))
			for (i = 0; i < 6; i++) {
				v = u(1) * 8;
				f.est[2] += v;
				if (i != 3)
					f.est[1] += v;
			}
		marker();
		if (m == 1 && !u(1))
			for (i = 0; i < 2; i++) {
				v = u(1) * 8;
				f.est[1] += v;
				f.est[2] += v;
				if (!i)
					f.est[0] += v;
			}
	}
	f.resync_off = u(1);
	f.parted = u(1);
	NOTE("rvlc", 1);
	f.rvlc = f.parted ? u(1) : 0;
	f.newpred = f.reduced = 0;
	if (f.verid != 1) {
		f.newpred = u(1);
		if (f.newpred)
			u(3);
		f.reduced = u(1);
	}
	if (f.newpred || f.reduced)
		return -1;
	if (u(1))
		return -1;				/* scalable */
	return f.w && f.h ? 0 : -1;
}

static u32 seconds(void)
{
	u32 n = 0;

	while (n < 64 && u(1))
		n++;
	return n;
}

/* 6.2.5.4: up to three points of the sprite */
static void trajectory(void)
{
	u32 i, k;

	for (i = 0; i < 4; i++)
		f.traj[i][0] = f.traj[i][1] = 0;
	for (i = 0; i < f.points; i++)
		for (k = 0; k < 2; k++) {
			u32 n = u(2), v;		/* table B-33 */

			if (n == 0) {
				n = 0;
			} else if (n < 3) {
				n = 2 * n - 1 + u(1);
			} else {
				for (n = 5; n < 14 && u(1); n++)
					;
			}
			v = n ? u(n) : 0;
			f.traj[i][k] = n && !(v >> (n - 1)) ? (s32)v - (s32)((1u << n) - 1) : (s32)v;
			marker();
		}
}

/*
 * 7.8: global motion. The core can only move the picture as a whole. With more than one
 * point it is turned or enlarged as well, and every place has a motion of its own; point 0
 * is the corner, 1 and 2 are relative to it, at the right and at the bottom. The core
 * looks at the register for every macroblock, so we give it the motion of the middle of
 * the next one while it works. (Samsung's firmware takes the corner for all.)
 */
#define MOTION	0x265c
static s32 motion[2][3];		/* x, y: at the corner, more with each column, with each row; << 12 */
static s32 part(s32 v, u32 n) { return v < 0 ? -(s32)divide(-(u32)v << 13, n) : (s32)divide((u32)v << 13, n); }
static void motion_setup(void)
{
	u32 k;

	for (k = 0; k < 2; k++) {
		s32 right = f.points > 1 ? f.traj[1][k] : 0, down = f.points > 2 ? f.traj[2][k] : 0;

		motion[k][0] = f.traj[0][k] * 4096;
		motion[k][1] = part(right, f.w) * 8;	/* a macroblock has 16 */
		if (f.points == 2)			/* turned and enlarged by the same in both directions */
			down = k ? f.traj[1][0] : -f.traj[1][1];
		motion[k][2] = part(down, f.points == 2 ? f.w : f.h) * 8;
	}
}
static u32 motion_at(u32 x, u32 y)
{
	s32 b, d;

	if (f.points < 2)
		x = y = 0;
	b = motion[0][0] + motion[0][1] * (s32)x + motion[0][2] * (s32)y + (motion[0][1] + motion[0][2]) / 2;
	d = motion[1][0] + motion[1][1] * (s32)x + motion[1][2] * (s32)y + (motion[1][1] + motion[1][2]) / 2;
	return ((u32)((b + 2048) >> 12) & 0x7fff) << 16 | ((u32)((d + 2048) >> 12) & 0x7fff);
}
/* 6.2.5: VideoObjectPlane(). 0, 1: not coded, -1: cannot be decoded */
static int plane(void)
{
	u32 n, est;

	f.type = u(2);
	n = seconds();
	marker();
	f.time_inc = u(f.inc_bits);
	marker();
	if (f.type == VOP_B) {
		trb = (last_base + n) * f.res + f.time_inc - time_ref[0];
		trd = time_ref[1] - time_ref[0];
	} else {
		last_base = time_base;
		time_base += n;
		time_ref[0] = time_ref[1];
		time_ref[1] = time_base * f.res + f.time_inc;
		trb = 0;
		trd = time_ref[1] - time_ref[0];
	}
	f.coded = u(1);
	if (!f.coded)
		return 1;
	f.rounding = f.type == VOP_P || (f.type == VOP_S && f.sprite == 2) ? u(1) : 0;
	for (est = f.est[f.type == VOP_I ? 0 : f.type == VOP_B ? 2 : 1]; est; est -= n) {
		n = est > 16 ? 16 : est;
		u(n);
	}
	NOTE("dc_thr", 3);
	f.dc_thr = u(3);
	f.top_first = f.alt_scan = 0;
	if (f.interlaced) {
		NOTE("top_first", 1);
		f.top_first = u(1);
		NOTE("alt_scan", 1);
		f.alt_scan = u(1);
	}
	if (f.type == VOP_S) {
		if (f.sprite != 2)
			return -1;
		trajectory();
		if (f.bright)
			return -1;
	}
	f.quant = u(5);
	f.fcode_f = f.type != VOP_I ? u(3) : 0;
	f.fcode_b = f.type == VOP_B ? u(3) : 0;
	return 0;
}

static u32 bits_for(u32 n)				/* to write 0 .. n - 1 */
{
	u32 b = 1;

	while (b < 31 && (n - 1) >> b)
		b++;
	return b;
}
static u32 marker_bits(void)
{
	return f.type == VOP_I ? 17 : f.type == VOP_B ? 16 + (f.fcode_f > f.fcode_b ? f.fcode_f : f.fcode_b) + (f.fcode_f < 2 && f.fcode_b < 2) :
	       16 + f.fcode_f;
}

/* 6.2.5.2: video_packet_header(); the reader is at a byte boundary. 0 if there is one */
static int packet(void)
{
	u32 n = marker_bits(), mb;

	if (f.resync_off)
		return -1;
	/* in a B picture the decoder core has taken the marker already */
	if (f.type != VOP_B || (RD(BITS_READ) & 7) != (n & 7)) {
		if (PEEK(n) != 1)
			return -1;
		u(n);
	}
	mb = u(bits_for(w_mb * h_mb));
	n = u(5);
	if (n)
		f.quant = n;
	if (u(1)) {
		seconds();
		marker();
		u(f.inc_bits);
		marker();
		u(2);
		u(3);
		if (f.type == VOP_S)
			trajectory();
		if (f.type != VOP_I)
			u(3);
		if (f.type == VOP_B)
			u(3);
	}
	if (mb >= w_mb * h_mb)
		return -1;
	for (f.y = 0; mb >= w_mb; f.y++)
		mb -= w_mb;
	f.x = mb;
	return 0;
}

/* ---- H.263 ---- */
static void slice_address(void)
{
	u32 n = ((f.w + 15) >> 4) * ((f.h + 15) >> 4), w = (f.w + 15) >> 4, mb;

	mb = u(n <= 48 ? 6 : n <= 99 ? 7 : n <= 396 ? 9 : n <= 1584 ? 11 : n <= 6336 ? 13 : 14);
	if (n > 1584)
		u(1);
	for (f.y = 0; mb >= w; f.y++)
		mb -= w;
	f.x = mb;
}

/* 5.1, after the start code of 22 bits. 0 if we can decode it */
static int picture(void)
{
	static const u16 sizes[6][2] = { { 0, 0 }, { 128, 96 }, { 176, 144 }, { 352, 288 }, { 704, 576 }, { 1408, 1152 } };
	u32 fmt, ufep, i;

	f.tr = u(8);
	u(2);
	u(3);
	fmt = u(3);
	f.rounding = f.pb = f.cpm = 0;
	if (fmt != 7) {
		f.plus = 0;
		f.type = u(1) ? VOP_P : VOP_I;
		f.umv = u(1);
		f.sac = u(1);
		f.ap = u(1);
		f.pb = u(1);
		f.umv_free = f.aic = f.deblock = f.slices = f.rps = f.isd = f.aiv = f.mq = f.custom_clock = 0;
		f.format = fmt;
		if (!fmt || fmt > 5)
			return -1;
		f.w = sizes[fmt][0];
		f.h = sizes[fmt][1];
	} else {
		f.plus = 1;
		ufep = u(3);
		if (ufep == 1) {
			f.format = u(3);
			f.custom_clock = u(1);
			f.umv = u(1);
			f.sac = u(1);
			f.ap = u(1);
			f.aic = u(1);
			f.deblock = u(1);
			f.slices = u(1);
			f.rps = u(1);
			f.isd = u(1);
			f.aiv = u(1);
			f.mq = u(1);
			u(4);
		}
		i = u(3);
		if (i > 1)
			return -1;
		f.type = i ? VOP_P : VOP_I;
		if (u(2))
			return -1;			/* another size of the reference, or half resolution */
		f.rounding = u(1);
		u(3);
		f.cpm = u(1);
		if (f.cpm)
			u(2);
		if (ufep == 1) {
			if (f.format == 6) {
				u32 par = u(4);

				f.w = (u(9) + 1) * 4;
				u(1);
				f.h = u(9) * 4;
				if (par == 15)
					u(16);
			} else if (f.format && f.format < 6) {
				f.w = sizes[f.format][0];
				f.h = sizes[f.format][1];
			} else {
				return -1;
			}
			if (f.custom_clock)
				u(8);
		}
		if (f.custom_clock)
			u(2);
		if (f.umv && ufep == 1) {
			f.umv_free = !u(1);
			if (f.umv_free)
				u(1);
		}
		if (f.slices && ufep == 1 && u(2))
			return -1;			/* rectangular, or in any order */
	}
	if (f.sac || f.pb || f.rps || f.isd || f.aiv)		/* F (ap): the core does not do the overlapping, see measure() */
		return -1;
	f.quant = u(5);
	if (!f.plus) {
		f.cpm = u(1);
		if (f.cpm)
			u(2);
	}
	for (i = 0; i < 1000 && u(1); i++)
		u(8);
	if (f.slices) {					/* K.2.1: the first slice has a shorter header */
		u(1);
		if (f.cpm)
			u(4);
		slice_address();
		u(1);
	}
	return f.w && f.h ? 0 : -1;
}

/* 5.2 and K.2: the start of a group of blocks or a slice */
static int group(void)
{
	u32 i, mb;

	/* up to 7 bits of stuffing */
	for (i = 0; i < 8 && PEEK(17) != 1; i++)
		u(1);
	if (PEEK(17) != 1 || PEEK(22) == 0x20)
		return -1;
	if (f.slices) {
		u(17);
		u(1);
		if (f.cpm)
			u(4);
		slice_address();
		/* FFmpeg writes a marker already for 1584 macroblocks, where the address has 11 bits; K.2 wants it for more than 11. With it, there are a 1 here and one behind the quantiser */
		if (w_mb * h_mb == 1584 && (PEEK(7) & 0x41) == 0x41)
			u(1);
		f.quant = u(5);
		u(1);
		u(2);
	} else {
		u(17);
		mb = u(5);
		if (mb == 31)
			return -1;			/* the end */
		if (f.cpm)
			u(2);
		u(2);
		f.quant = u(5);
		f.x = 0;
		f.y = mb * (f.h <= 400 ? 1 : f.h <= 800 ? 2 : 4);
	}
	return f.y < h_mb ? 0 : -1;
}

/* ---- the core ---- */
struct layout { u32 parts, above, coef, line, overlap, end; };
/*
 * H.263, annex F: the prediction of each block is mixed with what the vectors of its neighbours point to. The core
 * does not do that, and tells the vectors to nobody. So it decodes such a picture three times more, with
 * references of our own (in the work memory): grey all over, which leaves what was sent for the picture, and
 * two whose brightness is the place, across and down, which shows where it has read. With that the firmware
 * mixes the predictions itself (Table F.1 to F.3).
 */
static u32 overlap;					/* there is memory for it */
static u32 pass;					/* 1: grey, 2: across, 3: down */
static u32 references;					/* are there */
static u32 overlap_stride(void) { return (16 * w_mb + 63) & ~63u; }
static u32 overlap_size(void) { return overlap_stride() * 16 * h_mb * 13 / 2; }
static struct layout work_layout(void);
static void *overlap_at(u32 address) { return (void *)(address - RISC_BASE); }	/* for the processor */
static u32 overlap_reference(u32 n) { return scratch + work_layout().overlap + (n - 1) * overlap_stride() * 16 * h_mb; }
static u32 overlap_picture(u32 n) { return overlap_reference(n + 3); }	/* 4: colours, which nobody needs */
static struct layout work_layout(void)
{
	struct layout m;

	m.parts = f.h263 ? 0 : (h_mb + 2) * 4096;	/* motion vectors first */
	m.above = f.h263 ? 0 : m.parts + 0x101e00;	/* the parts of a packet */
	m.coef = m.above + 16 * w_mb + 16;
	m.line = m.coef + 64 * w_mb;
	m.overlap = (m.line + 512 * w_mb + 2048 + 255) & ~255u;
	m.end = m.overlap + (overlap ? overlap_size() : 0);
	return m;
}

/*
 * a / b as a fraction with 8 bits; the decoder core multiplies the vectors of the
 * direct mode with it and drops the rest. It has to be rounded up: with 85/256 for
 * 1/3 a vector of 3 would become 0. (Samsung's firmware rounds down.)
 */
static u32 fraction(s32 a, s32 b)
{
	u32 n = 0;

	if (b < 0) {
		a = -a;
		b = -b;
	}
	if (!b)
		return 0;
	n = divide(256 * (u32)(a < 0 ? -a : a) + b - 1, b);
	return a < 0 ? 0u - n : n;
}

static void picture_registers(int buf)
{
	static const u16 same[] = { 0x1000, 0x2000, 0x8000, 0x9000, 0x6000 };
	struct layout m = work_layout();
	u32 i, type = f.type == VOP_S ? VOP_P : f.type, small = w_mb * h_mb <= 1620, y = luma[buf], c = chroma[buf];
	s32 b = trb, d = trd;

	for (i = 0; i < sizeof(same) / 2; i++) {
		WR(same[i], 0);
		WR(same[i] + 4, CORE_MPEG4);
		WR(same[i] + 8, f.divx ? 2 : f.h263);
		WR(same[i] + 0xc, w_mb);
		WR(same[i] + 0x10, h_mb);
		WR(same[i] + 0x14, type);
		WR(same[i] + 0x18, 0);
		if (i != 2 && i != 0)
			WR(same[i] + 0x1c, 0);
	}
	WR(0x20fc, small);
	WR(0x52cc, small);
	WR(0x5acc, small);
	WR(0x80fc, small);
	WR(0xb088, small);
	WR(0x6074, small);
	WR(0xb084, !small);

	WR(0x2020, scratch + m.above);
	WR(0x2024, 0);
	WR(0x2050, type == VOP_I);
	/* the others in this range must keep what they contain: the direct mode needs it */
	for (i = 0x2600; i < 0x26c0; i += 4)
		if (i != 0x266c && i != 0x2678 && i != 0x267c && i != 0x2698 && i != 0x269c && i != 0x26bc)
			WR(i, 0);
	WR(0x2600, f.type);
	WR(0x2624, 1);
	if (f.h263) {
		WR(0x26a0, f.plus);
		WR(0x26a4, f.umv);			/* the annexes D, I, T, F, J, K */
		WR(0x26a8, f.aic);
		WR(0x26ac, f.mq);
		WR(0x26b0, f.ap);
		WR(0x26b4, f.deblock);
		WR(0x26b8, f.slices);
	} else {
		WR(0x2028, scratch);			/* vectors of the last reference, for the direct mode */
		WR(0x202c, scratch);
		WR(0x2030, 0);
		WR(0x2604, f.dc_thr);
		WR(0x2608, f.parted);
		WR(0x260c, f.rvlc);
		WR(0x2610, scratch + m.parts);
		WR(0x2618, f.resync_off);
		WR(0x261c, marker_bits() - 17);
		WR(0x2620, f.qpel);
		WR(0x2624, f.fcode_f);
		WR(0x2628, f.fcode_b);
		if (f.interlaced) {
			b *= 2;
			d *= 2;
		}
		WR(0x262c, fraction(b, d));		/* forward: frame, then the fields one apart */
		WR(0x2630, fraction(b + 1, d + 1));
		WR(0x2634, fraction(b - 1, d - 1));
		WR(0x2638, fraction(b - d, d));		/* the same backward */
		WR(0x263c, fraction(b - d, d + 1));
		WR(0x2640, fraction(b - d, d - 1));
		WR(0x2644, future_type);
		WR(0x2648, f.interlaced);
		WR(0x264c, f.interlaced ? f.top_first : 1);
		WR(0x2650, f.sprite == 2);
		WR(0x2654, f.accuracy);
		WR(0x2658, f.sprite == 2);
		motion_setup();
		WR(MOTION, motion_at(w_mb / 2, h_mb / 2));
		WR(0x2668, bits_for(w_mb * h_mb));
		if (f.divx) {
			WR(0x2680, f.dc_table);
			WR(0x2684, f.luma_table);
			WR(0x2688, f.chroma_table);
			WR(0x268c, f.mv_table);
			WR(0x2690, f.skips);
		}
	}

	WR(0x801c, scratch + m.coef);
	WR(0x8020, 0);
	WR(0x8030, f.alt_scan);
	WR(0x8034, f.quant_type);
	WR(0x8038, 0);
	WR(0x803c, f.dc_thr);
	WR(0x8044, f.aic);
	WR(0x8048, f.mq);
	for (i = 0; i < 64 && !f.h263; i++) {
		WR(0x8100 + 4 * i, f.quant_type ? intra[i] : standard(0, i));
		WR(0x8200 + 4 * i, f.quant_type ? inter[i] : standard(1, i));
	}

	WR(0x9030, 16 * w_mb);
	WR(0x9034, 16 * h_mb);
	WR(0x9038, f.qpel);
	WR(0x903c, f.rounding);
	WR(0x9040, 0);
	WR(0x9044, !f.h263);
	WR(0x90b0, 0);
	WR(0x9050, 0xffffffff);
	WR(0x9054, 0);
	WR(0x9058, !f.h263);

	WR(0xa00c, 0);
	WR(0xa084, stride[0]);
	WR(0xa088, stride[1]);
	WR(0xa08c, 0);
	for (i = 0; i < 2; i++) {
		/* B: past, future. P: the last one, the one before */
		int r = type == VOP_B || !i ? ref[i] : older;

		if (type == VOP_I || r < 0)
			r = buf;

		WR(0xa100 + 4 * i, luma[r]);
		WR(0xa180 + 4 * i, chroma[r]);
		WR(0xa200 + 4 * i, 0);
	}

	WR(0x6020, 0);
	WR(0x6098, !f.h263);
	WR(0x602c, stride[0]);
	WR(0x6030, stride[1]);
	WR(0x6034, 0);
	WR(0x6028, 0);
	WR(0x6038, y);
	WR(0x603c, c);
	WR(0x6040, 0);
	WR(0x6044, 1);
	WR(0x6048, RD(0xf020) & 1);
	WR(0x60d0, 0);
	WR(0x6058, f.deblock);
	WR(0x605c, 0);
	WR(0x6050, scratch + m.line);
	WR(0x6054, 0);
	WR(0x6114, 0);
	if (pass) {
		for (i = 0; i < 2; i++) {
			WR(0xa084 + 4 * i, overlap_stride());
			WR(0x602c + 4 * i, overlap_stride());
			WR(0xa100 + 4 * i, overlap_reference(pass));
			WR(0xa180 + 4 * i, overlap_reference(1));
		}
		WR(0x6038, overlap_picture(pass));
		WR(0x603c, overlap_picture(4));
	}
	WR(0x102c, 1);
}
/* the decoder core for a packet, or for the rest of the picture */
static int run(void)
{
	u32 n = CORE_IDLE, at, was = ~0u;

	if (f.sprite != 2 || f.points < 2 || f.type != VOP_S)
		return core_run(0);
	core_start();
	while (!(RD(IRQ_STATUS) & IRQ_CORE) && --n) {
		at = RD(NEXT_BLOCK);
		if (at == was)
			continue;
		was = at;
		n = CORE_IDLE;
		WR(MOTION, motion_at(at & 0xffff, at >> 16));
	}
	return core_finish(0);
}
static void packet_registers(void)
{
	WR(0x10e0, 0);
	WR(0x1028, f.y);
	WR(0x1024, f.x);
	WR(0x2034, f.quant);
	WR(0x2040, 0);
	WR(0x204c, 0);
}

/*
 * Everything up to this macroblock is still missing: at the end of a packet a
 * B picture leaves out those that the picture after it skipped, without a bit in
 * the stream. The decoder core takes them from the reference. Lost data as well.
 */
#define RUN_SKIPPED	0x204c
static void fill(u32 to)
{
	u32 at = RD(NEXT_BLOCK), x = at & 0xffff, y = at >> 16;

	if (y * w_mb + x >= to)
		return;
	WR(0x1024, x);
	WR(0x1028, y);
	WR(RUN_SKIPPED, to - y * w_mb - x);
	core_run(0);
	WR(RUN_SKIPPED, 0);
}

#ifdef SIM
#include <stdio.h>
static void dump(void)
{
	printf("H");
#define D(n) printf(" " #n "=%d", (int)f.n)
	D(h263); D(verid); D(low_delay); D(w); D(h); D(res); D(inc_bits); D(interlaced); D(obmc_off); D(sprite); D(points); D(accuracy); D(quant_type); D(qpel);
	D(complexity); D(resync_off); D(parted); D(rvlc); D(type); D(rounding); D(dc_thr); D(top_first); D(alt_scan); D(quant); D(fcode_f); D(fcode_b);
	D(traj[0][0]); D(traj[0][1]); D(traj[1][0]); D(traj[1][1]); D(traj[2][0]); D(traj[2][1]); D(umv); D(umv_free); D(aic); D(deblock); D(slices); D(mq); D(plus); D(x); D(y);
	printf(" trb=%d trd=%d w_mb=%u h_mb=%u ref0=%d ref1=%d\n", trb, trd, w_mb, h_mb, ref[0], ref[1]);
}
#endif

static int free_buf(void)
{
	u32 avail = RD(0xf5bc);
	int b;

	for (b = 0; b < (int)n_bufs; b++)
		if (avail >> b & 1 && b != ref[0] && b != ref[1] && b != held)
			return b;
	return -1;
}

static void show(int buf, u32 type, u32 decoded)
{
	/* the driver looks at the cropping with H.264 only: the size as it is shown */
	WR(0xf600, conf_w);
	WR(0xf604, conf_h);
	WR(0xf61c, 0);
	WR(0xf620, 0);
	if (buf >= 0) {
		WR(0xf60c, luma[buf]);
		WR(0xf610, chroma[buf]);
		WR(0xf618, type == VOP_I ? 1 : type == VOP_B ? 3 : 2);
	}
	WR(0xf608, buf >= 0 ? (decoded ? 1 : 2) : decoded ? 0 : 3);
}

void mpeg4_flush(void)
{
	ref[0] = ref[1] = older = held = -1;
	started = 0;
	time_base = last_base = 0;
}
int mpeg4_open(void *memory)
{
	(void)memory;
	zero(&f, sizeof(f));
	configured = valid = 0;
	mpeg4_flush();
	return 0;
}
int divx_open(void *memory)
{
	mpeg4_open(memory);
	f.divx = f.low_delay = 1;
	return 0;
}
int h263_open(void *memory)
{
	mpeg4_open(memory);
	f.h263 = 1;
	return 0;
}
void mpeg4_close(void) { configured = 0; }

static void set_size(void)
{
	conf_w = f.w;
	conf_h = f.h;
	w_mb = (f.w + 15) >> 4;
	h_mb = (f.h + 15) >> 4;
}

/* reads up to the data of the next picture. 0, 1: not coded, 2: no picture here, -1: cannot be decoded */
/*
 * DivX 3.11: a picture has neither a start code nor its size. The latter comes from the
 * driver (0xf0bc, 0xf0c0), as the file format has it.
 */
static u32 table(void) { return !u(1) ? 0 : u(1) ? 3 : 1; }
static int divx_picture(void)
{
	u32 slices;

	f.type = u(2);
	if (f.type > VOP_P)
		return -1;
	f.quant = u(5);
	if (!f.quant)
		return 2;
	f.skips = f.mv_table = 0;
	if (f.type == VOP_I) {
		slices = u(5);
		if (slices != 0x17)			/* 0x16 + the number of slices: only one is known to exist */
			return -1;
		f.chroma_table = table();
		f.luma_table = table();
		f.dc_table = u(1);
		f.rounding = 1;
	} else {
		f.skips = u(1);
		f.luma_table = f.chroma_table = table();
		f.dc_table = u(1);
		f.mv_table = u(1);
		f.rounding = f.flip ? !f.rounding : 0;
	}
	f.coded = 1;
	return 0;
}
/* behind an I picture: rates, and whether P pictures round up and down in turns */
static void divx_trailer(u32 size)
{
	u32 at = stream_bits();

	f.flip = 0;
	if (at + 17 <= 8 * size && 8 * size < at + 17 + 8) {
		u(16);
		f.flip = u(1);
	}
}
static int next_picture(void)
{
	int code;
	u32 verid = 1;

	if (f.divx)
		return divx_picture();
	if (f.h263) {
		if (stream_next_picture() < 0)
			return 2;
		return picture();
	}
	while ((code = stream_next_nal()) >= 0) {
		if (code == 0xb5) {			/* VisualObject() */
			if (u(1)) {
				verid = u(4);
				u(3);
			}
		} else if (code >= 0x20 && code < 0x30) {
			valid = !layer(verid);
		} else if (code == 0xb3) {		/* group: a time code */
			u32 h = u(5), m = u(6);

			marker();
			time_base = last_base = (h * 60 + m) * 60 + u(6);
		} else if (code == 0xb6 && valid) {
			return plane();
		}
	}
	return 2;
}

static void open_input(void)
{
	u32 a = RD(0xf5b0), from = a + RD(0xf5c0), end = a + RD(0xf5b4), size = RD(0xf5d0) - RD(0xf5c0);

	if (f.divx) {
		stream_open_raw(from, end, size);
		stream_goto(0);
	} else if (f.h263) {
		stream_open_h263(from, end, size);
	} else {
		stream_open_mpeg4(from, end, size);
	}
}
int mpeg4_header(void)
{
	int r;

	core_reset();
	core_clear(CORE_MPEG4, 0);
	open_input();
	if (f.divx) {
		f.w = RD(0xf0bc);
		f.h = RD(0xf0c0);
		valid = f.w && f.h && f.w <= 4096 && f.h <= 4096;
	}
	r = next_picture();
	if (r < 0)
		return ERR_UNSUPPORTED;
	if (f.h263 ? r : !valid)
		return ERR_NO_SEQ_HEADER;
	set_size();
	overlap = f.h263 && f.ap && w_mb <= 88;
	mpeg4_flush();
	show(-1, 0, 1);
	WR(0xf664, 0);
	WR(0xf0f0, f.h263 ? 3 : 5);
	WR(0xf100, 0);
	WR(0xf0f4, 256 * w_mb * h_mb + 64);
	WR(0xf0f8, 128 * w_mb * h_mb + 64);
	WR(0xf104, 1);
	WR(0xf108, work_layout().end);
	return 0;
}

int mpeg4_buffers(void)
{
	u32 i;

	n_bufs = RD(0xf130);
	if (n_bufs > MAX_BUFS || n_bufs < 2)
		return ERR_UNSUPPORTED;
	stride[0] = RD(0xf138);
	stride[1] = RD(0xf13c);
	scratch = RD(0xf560);
	for (i = 0; i < n_bufs; i++) {
		luma[i] = RD(0xf160 + 4 * i);
		chroma[i] = RD(0xf260 + 4 * i);
	}
	references = 0;
	configured = 1;
	return 0;
}

static int nothing(int buf, u32 type, u32 status)
{
	show(buf, type, 0);
	if (status)
		WR(0xf608, status);
	WR(0xf644, 3);
	WR(0xf654, 0);
	WR(0xf664, 0);
	return 0;
}

/* a picture whose header has been read */
static int decode(int buf)
{
	int r, err = 0;

	f.x = f.y = 0;
	picture_registers(buf);
	do {
		packet_registers();
#ifdef SIM
		dump();
		sim_marker = f.h263 ? 0 : f.resync_off ? 99 : marker_bits();
#endif
		r = run();
		if (r)
			err = 1;
		if (r == CORE_STALL)
			break;
		r = !f.divx && RD(NEXT_BLOCK) >> 16 < h_mb && !(f.h263 ? group() : packet());
		fill(r ? f.y * w_mb + f.x : w_mb * h_mb);
	} while (r);
	return err;
}
/* the three additional passes for annex F */
static int measure(int buf)
{
	u32 s = overlap_stride(), x, y, n;
	int bad = 0;

	if (!references) {
		volatile u32 *grey = overlap_at(overlap_reference(1)), *across = overlap_at(overlap_reference(2)), *down = overlap_at(overlap_reference(3));

		for (y = 0; y < 16 * h_mb; y++)
			for (x = 0; x < s; x += 4) {
				*grey++ = 0x80808080;
				*across++ = ((2 * x) & 0xff) * 0x01010101 + 0x06040200;
				*down++ = ((2 * y) & 0xff) * 0x01010101;
			}
		references = 1;
	}
	for (n = 1; n <= 3 && !bad; n++) {
		pass = n;
		bad = decode(buf);
		pass = 0;
		core_reset();
		core_clear(CORE_MPEG4, 0);
		open_input();
		next_picture();
	}
	return bad;
}
struct vector { s8 x, y; u8 own; };			/* own: the block has no vector, or it is not known */
/* the vector of a block of 8 x 8, from the three passes */
static struct vector vector_of(u32 bx, u32 by)
{
	u32 s = overlap_stride(), at = 8 * by * s + 8 * bx, x, y, differs = 0, found_x = 0, found_y = 0;
	const u8 *g = overlap_at(overlap_picture(1) + at), *h = overlap_at(overlap_picture(2) + at), *v = overlap_at(overlap_picture(3) + at);
	struct vector r = { 0, 0, 0 };
	int before[8], left, a, c;

	/* Neighbours have to agree: some places are beyond the edge of the picture, or where the brightness starts again from 0 */
	{
		/* two beside each other and two below each other in the middle: that nearly always is enough */
		u32 i = 3 * s + 3, j = i + s;

		if (g[i] - 1u < 254 && g[i + 1] - 1u < 254 && g[j] - 1u < 254 && h[i] - 1u < 254 && h[i + 1] - 1u < 254 && v[i] - 1u < 254 && v[j] - 1u < 254) {
			a = h[i] - g[i];
			c = v[i] - g[i];
			if ((u8)(h[i + 1] - g[i + 1] - a) == 2 && (u8)(v[j] - g[j] - c) == 2) {
				r.x = a + 122 - 16 * bx;
				r.y = c + 122 - 16 * by;
				return r;
			}
		}
	}
	for (y = 0; y < 8 && !(found_x > 1 && found_y > 1); y++, g += s, h += s, v += s)
		for (left = 1000, x = 0; x < 8; x++) {
			if (g[x] - 1u > 253) {
				left = before[x] = 1000;
				continue;
			}
			differs |= (g[x] ^ h[x]) | (g[x] ^ v[x]);
			a = h[x] - 1u > 253 ? 1000 : (s8)(h[x] - g[x] + 128 - 2 * (8 * bx + x));
			c = v[x] - 1u > 253 ? 1000 : (s8)(v[x] - g[x] + 128 - 2 * (8 * by + y));
			if (found_x < 2 && a != 1000) {
				/* all beyond the edge: the smallest that is possible */
				if (a == left || !found_x || (a < 0 ? -a : a) < (r.x < 0 ? -r.x : r.x))
					r.x = a;
				found_x = a == left ? 2 : 1;
			}
			if (found_y < 2 && c != 1000) {
				if ((y && c == before[x]) || !found_y || (c < 0 ? -c : c) < (r.y < 0 ? -r.y : r.y))
					r.y = c;
				found_y = y && c == before[x] ? 2 : 1;
			}
			left = a;
			before[x] = c;
		}
	r.own = !differs || !found_x || !found_y;
	return r;
}
/* the prediction with vector v for the 4 x 4 points at x, y */
static void predict(u8 *to, const u8 *from, struct vector v, int x, int y)
{
	int px = x + (v.x >> 1), py = y + (v.y >> 1), right = 16 * w_mb - 1, bottom = 16 * h_mb - 1, i, j;
	u32 one = 1 - f.rounding, s = stride[0];
	u8 edge[25];
	const u8 *p, *q;

	if (px < 0 || py < 0 || px + 4 > right || py + 4 > bottom) {
		for (j = 0; j < 5; j++) {
			int l = py + j < 0 ? 0 : py + j > bottom ? bottom : py + j;

			for (i = 0; i < 5; i++)
				edge[5 * j + i] = from[l * s + (px + i < 0 ? 0 : px + i > right ? right : px + i)];
		}
		p = edge;
		s = 5;
	} else {
		p = from + py * s + px;
	}
	q = v.y & 1 ? p + s : p + 1;
	for (j = 0; j < 4; j++, p += s, q += s, to += 4) {
		if (!((v.x | v.y) & 1))
			for (i = 0; i < 4; i++)
				to[i] = p[i];
		else if (!(v.x & v.y & 1))
			for (i = 0; i < 4; i++)
				to[i] = (p[i] + q[i] + one) >> 1;
		else
			for (i = 0; i < 4; i++)
				to[i] = (p[i] + p[i + 1] + q[i] + q[i + 1] + one + 1) >> 2;
	}
}
static int same_vector(struct vector a, struct vector b) { return a.x == b.x && a.y == b.y; }
/* a quarter of a block, at x, y: beside, above: the vectors of the neighbours there */
static void mix_quarter(u8 *to, const u8 *sent, const u8 *from, struct vector own, struct vector above, struct vector beside, int x, int y)
{
	/* for the upper left quarter; the others are mirrored. The rest of 8 is for the own vector */
	static const u8 of_above[16] = { 2, 2, 2, 2, 1, 1, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1 }, of_beside[16] = { 2, 1, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1 };
	u32 i, n, mirror = (x & 4 ? 3 : 0) | (y & 4 ? 12 : 0), others = !same_vector(own, above) | !same_vector(own, beside) << 1, known = 0;
	u8 mine[16], line[16], side[16];

	if (!others)
		return;
	if (others & 1)
		predict(line, from, above, x, y);
	if (others & 2)
		predict(side, from, beside, x, y);
	for (n = 0; n < 16; n++) {
		int is = to[n & 3], rest = sent[n & 3] - 128, m = is - rest, all = 4;

		if (is - 1u > 253 || rest + 127u > 253) {		/* cut off: calculate it */
			if (!known)
				predict(mine, from, own, x, y);
			known = 1;
			m = mine[n];
			if (rest + 127u > 253)
				rest = is - m;
		}
		i = n ^ mirror;
		if (others & 1)
			all += (line[n] - m) * of_above[i];
		if (others & 2)
			all += (side[n] - m) * of_beside[i];
		all = m + (all >> 3) + rest;
		to[n & 3] = all < 0 ? 0 : all > 255 ? 255 : all;
		if ((n & 3) == 3) {
			to += stride[0];
			sent += overlap_stride();
		}
	}
}
static void mix(int buf)
{
	static struct vector rows[3][2 * 88];		/* the row above, two of this row of macroblocks */
	const u8 *from = overlap_at(luma[ref[0]]);
	u32 bx, by, i, w = 2 * w_mb, s = overlap_stride();

	cache_also(from, overlap_at(luma[buf]), overlap_at(overlap_picture(1)));
	for (by = 0; by < 2 * h_mb; by++) {
		const struct vector *r = rows[1 + (by & 1)];

		if (!(by & 1))
			for (bx = 0; bx < w; bx++) {
				rows[0][bx] = rows[2][bx];
				rows[1][bx] = vector_of(bx, by);
				rows[2][bx] = vector_of(bx, by + 1);
			}
		for (bx = 0; bx < w; bx++) {
			/* above, below (only within the macroblock), left, right */
			struct vector own = r[bx], next[4] = { by ? rows[by & 1][bx] : own, by & 1 ? own : rows[2][bx], bx ? r[bx - 1] : own, bx + 1 < w ? r[bx + 1] : own };

			if (own.own)
				continue;
			for (i = 0; i < 4; i++)
				if (next[i].own)
					next[i] = own;
			for (i = 0; i < 4; i++) {
				u32 x = 8 * bx + 4 * (i & 1), y = 8 * by + 4 * (i >> 1);

				mix_quarter((u8 *)overlap_at(luma[buf]) + y * stride[0] + x, (const u8 *)overlap_at(overlap_picture(1)) + y * s + x, from,
					    own, next[i >> 1], next[2 + (i & 1)], x, y);
			}
		}
	}
	cache_usual();
}

int mpeg4_frame(int last)
{
	u32 size = RD(0xf5d0) - RD(0xf5c0), pos;
	int buf, err = 0, r, out;

	if (!configured)
		return ERR_NO_SEQ_HEADER;
	if (last || !RD(0xf5d0)) {
		out = held;
		held = -1;
		return nothing(out, held_type, 0);
	}
	core_reset();
	core_clear(CORE_MPEG4, 0);
	open_input();
	r = next_picture();
	if (!r && (f.w != conf_w || f.h != conf_h))
		return nothing(-1, 0, f.w * f.h < conf_w * conf_h ? 0x20 : 0x10);
	if (r || (f.type != VOP_I && !started) || (f.type == VOP_B && ref[0] < 0)) {
		/* nothing to show: a picture that is not coded, or that lacks its references */
		show(-1, 0, 1);
		WR(0xf644, 3);
		WR(0xf654, 0);
		WR(0xf664, size);
		return r < 0 ? ERR_UNSUPPORTED : r == 2 ? ERR_INCOMPLETE_FRAME : 0;
	}
	started = 1;
	buf = free_buf();
	if (buf < 0) {
		nothing(-1, 0, 0);
		return ERR_UNSUPPORTED;
	}
	if (f.type != VOP_B) {
		older = ref[0];
		ref[0] = ref[1];
		ref[1] = buf;
		future_type = f.type;
	}
	r = overlap && f.ap && f.type == VOP_P && !f.deblock && !measure(buf);
	if (decode(buf))
		err = ERR_WARNING;
	else if (r)
		mix(buf);
	if (f.divx && f.type == VOP_I && !err)
		divx_trailer(size);
	/* a second picture in the same data: the driver sends it again from there */
	pos = size;
	if (!f.h263 && !f.divx && stream_next_nal() == 0xb6)
		pos = stream_pos() - 4;
	out = buf;
	if (f.type != VOP_B && !f.low_delay && !f.h263) {
		out = held;
		held = buf;
		r = held_type;
		held_type = f.type;
	} else {
		r = f.type;
	}
	show(out, r, 1);
	WR(0xf644, 1);
	WR(0xf648, luma[buf]);
	WR(0xf64c, chroma[buf]);
	WR(0xf654, f.type == VOP_I ? 1 : f.type == VOP_B ? 3 : 2);
	WR(0xf664, pos);
	return err;
}
