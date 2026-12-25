// SPDX-License-Identifier: MIT
/*
 * H.264 encoder: baseline, main and high profile (ITU-T H.264). The core knows
 * I and P macroblocks with one reference picture and the 4x4 transform.
 *
 * With temporal layers every second picture is left to the highest layer, every
 * second of the others to the next one, and so on. The pictures that are still
 * needed are long-term references, as in SVC, so losing a layer does no harm.
 */
#include "enc.h"

#define O_CABAC		(e.copt & 1 && (profile() == MAIN || profile() == HIGH))
#define O_DEBLOCK	((e.copt >> 1 & 3) % 3)		/* 0 on, 1 off, 2 not between slices */
#define O_ASPECT	(e.copt >> 5 & 1)
#define O_LAYER_QP	(e.copt >> 8 & 1)
#define O_CONSTRAINED	(e.copt >> 14 & 1)
#define O_PACKING	(e.copt >> 25 & 1)
#define O_REPEAT	(e.copt >> 29 & 1)

static struct {
	u32 frame_num, idr_id, qp;		/* qp: the usual one, in the picture parameter set */
	s32 alpha, beta;			/* offsets / 2 */
	u8 index[STORES];			/* long-term index of a store */
	u32 marked;				/* the number of indices is set */
	u32 joined;				/* the parameter sets come with the first picture */
} h;

enum { BASELINE, MAIN, HIGH, CONSTRAINED };
static u32 profile(void) { return (e.profile & 0x3f) > 3 ? HIGH : e.profile & 0x3f; }
static u32 refs(void) { return (e.layers + 1) / 2; }

/* table A-1: level, macroblocks per second, in a picture, in all references, kbit/s */
static const struct { u8 idc; u32 speed; u16 size; u32 refs, rate; } levels[] = {
	{ 10, 1485, 99, 396, 64 }, { 9, 1485, 99, 396, 128 }, { 11, 3000, 396, 900, 192 }, { 12, 6000, 396, 2376, 384 },
	{ 13, 11880, 396, 2376, 768 }, { 20, 11880, 396, 2376, 2000 }, { 21, 19800, 792, 4752, 4000 }, { 22, 20250, 1620, 8100, 4000 },
	{ 30, 40500, 1620, 8100, 10000 }, { 31, 108000, 3600, 18000, 14000 }, { 32, 216000, 5120, 20480, 20000 },
	{ 40, 245760, 8192, 32768, 20000 }, { 41, 245760, 8192, 32768, 50000 }, { 42, 522240, 8704, 34816, 50000 },
	{ 50, 589824, 22080, 110400, 135000 }, { 51, 983040, 36864, 184320, 240000 }, { 52, 2073600, 36864, 184320, 240000 },
};
#define N_LEVELS	(sizeof(levels) / sizeof(*levels))

/* the driver's level, or the lowest one that allows such a video */
static u32 level(void)
{
	u32 asked = e.profile >> 8 & 0xff, n = e.mbw * e.mbh, i, k;

	for (k = N_LEVELS - 1; k && levels[k].idc != asked; k--)
		;
	for (i = 0; i < N_LEVELS - 1; i++)
		if (n <= levels[i].size && n * refs() <= levels[i].refs && e.mbw * e.mbw <= 8 * levels[i].size &&
		    e.mbh * e.mbh <= 8 * levels[i].size && (!e.fps16 || divide(n * e.fps16, 16) <= levels[i].speed) &&
		    divide(e.rate, 1000) <= levels[i].rate * (profile() == HIGH ? 5 : 4) / 4)
			break;
	return i > k ? i : k;
}

static u32 sizes(u32 *scratch)
{
	e.copt = RD(0xfb54);
	enc_layers(O_LAYER_QP);
	*scratch = 64 * e.mbw + 32 * (e.mbw + 1) + 16 * (e.mbw + 3) + 512 * e.mbw + 2048;	/* see registers() */
	enc_motion((e.mbw * e.mbh + 63) / 64 * 32);
	return refs() + 1;
}

static void sps(void)
{
	static const u8 idc[] = { 66, 77, 100, 66 };
	u32 p = profile(), l = level(),  right = 16 * e.mbw - e.w, below = 16 * e.mbh - e.h, sar = RD(0xfb4c) & 0xff;

	e.level_rate = levels[l].rate;
	l = levels[l].idc;
	nal_begin();
	put(8, 0x67);
	put(8, idc[p]);
	put(1, p == BASELINE || p == CONSTRAINED);
	put(1, p != HIGH);			/* a main profile decoder can do it */
	put(1, 0);
	put(1, l == 9 && p != HIGH);
	put(4, 0);
	put(8, l == 9 && p != HIGH ? 11 : l);
	put_ue(0);
	if (p == HIGH) {
		put_ue(1);			/* 4:2:0 */
		put_ue(0);
		put_ue(0);
		put(2, 0);			/* no lossless blocks, no scaling lists */
	}
	put_ue(0);				/* 4 bits for frame_num */
	put_ue(2);				/* pictures are shown in the order of the stream */
	put_ue(refs());
	put(1, 0);
	put_ue(e.mbw - 1);
	put_ue(e.mbh - 1);
	put(1, 1);				/* no fields */
	put(1, 1);
	put(1, right || below);
	if (right || below) {
		put_ue(0);
		put_ue(right / 2);
		put_ue(0);
		put_ue(below / 2);
	}
	put(1, 1);				/* VUI */
	put(1, O_ASPECT);
	if (O_ASPECT) {
		put(8, sar);
		if (sar == 255)
			put(32, RD(0xfb50));
	}
	put(7, 0);				/* overscan, colours, chroma place, timing, HRD, pic_struct: none */
	put(1, 1);				/* limits: a decoder can show each picture at once */
	put(1, 1);
	put_ue(0);
	put_ue(0);
	put_ue(9);
	put_ue(9);
	put_ue(0);				/* pictures out of order */
	put_ue(refs());
	nal_end();
}
static u32 deblock_control(void) { return O_DEBLOCK || h.alpha || h.beta; }
static void pps(void)
{
	nal_begin();
	put(8, 0x68);
	put_ue(0);
	put_ue(0);
	put(1, O_CABAC);
	put(1, 0);
	put_ue(0);
	put_ue(0);				/* one reference */
	put_ue(0);
	put(3, 0);				/* no weights */
	put_se((s32)h.qp - 26);
	put_se(0);
	put_se(0);
	put(1, deblock_control());
	put(1, O_CONSTRAINED);
	put(1, 0);
	nal_end();
}

/* the driver writes -6 as 0x10 | 6, others as 5 bit number */
static s32 offset(u32 v)
{
	s32 n = v & 15;

	n = v & 0x10 && n < 8 ? -n : n >= 8 ? n - 16 : n;
	return n < -6 ? -6 : n > 6 ? 6 : n;
}

static void headers(void)
{
	h.alpha = offset(RD(0xfb5c));
	h.beta = offset(RD(0xfb60));
	h.qp = e.rate_on ? 26 : e.layer_qp[0] != NOT_CODED ? e.layer_qp[0] : e.qp[PIC_I];
	h.qp = h.qp > 51 ? 51 : h.qp;
	sps();
	pps();
}

/* two pictures for the two eyes in one: annex D, 45 */
static void frame_packing(void)
{
	u32 info = RD(0xfc4c), kind = info & 3, in_turns = kind == 2;

	nal_begin();
	put(8, 6);
	put(8, 45);
	put(8, in_turns ? 5 : 7);
	put_ue(0);
	put(1, 0);
	put(7, 3 + kind);			/* side by side, one above the other, in turns */
	put(1, 0);
	put(6, 1);				/* the first is the left one */
	put(3, 0);
	put(1, in_turns ? !(e.count & 1) : info >> 2 & 1);
	put(2, 0);
	if (!in_turns)
		put(16, 0);
	put(8, 0);
	put_ue(!in_turns);			/* holds for this picture only, or for all */
	put(1, 0);
	put(1, 1);				/* fill the last byte */
	put(in_turns ? 7 : 5, 0);
	nal_end();
}

static const u32 fixed[] = {
	0x1058u << 16 | 16, 0x21040001, 0x211c0001, 0x21340001, 0x21380001, 0x60980001, 0x90840001, 0x90900005,
	0x90940005, 0xb0180001, 0xc0600001, 0xc0680080, 0xc0700400, 0xc0780100, 0xc07c0000 | TUNED(16, 35), 0xc0800040, 0xc0880100, 0xc0900001, 0,
};
static const u16 zeros[] = {
	0x2100, 0x210c, 0x2120, 0x2128, 0x212c, 0x2130, 0x213c, 0x2140, 0x2144, 0x2148, 0x2180, 0x2194, 0x5268, 0x526c, 0x5a8c, 0x5aa0,
	0x6090, 0x6094, 0x8028, 0x9080, 0x908c, 0xb020, 0xb02c, 0xb030, 0xb034, 0xb038, 0xb040, 0xb044, 0xc034, 0xc03c,
	0xc294,
};
static const u16 profiles[] = { 0x1008, 0x2008, 0x5a08, 0x6008, 0x8008, 0x9008 };

/*
 * What a bit is worth in distortion: sqrt(2^((QP - 12) / 3)), as usual, for the choice of
 * the mode; 0.85 of it in the motion search, which saves 1 % (tested).
 */
void enc_lambda(void)
{
	static const u8 l[52] = {
		1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4,
		5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 23, 25, 29, 32, 36, 40, 45, 51, 57, 64, 72, 81, 91,
	};
	u32 i;

	for (i = 0; i < 52; i++) {
		WR(0x5300 + 4 * i, (l[i] * TUNED(218, 256) + 128) >> 8);
		WR(0xb500 + 4 * i, l[i]);
	}
}

/* H.264 annex G: tells routers the layer of the next unit; decoders skip it */
static void prefix(u32 ref_idc)
{
	nal_begin();
	put(1, 0);
	put(2, ref_idc);
	put(5, 14);
	put(1, 1);
	put(1, (e.type == PIC_I));
	put(6, 0);
	put(1, 1);
	put(7, 0);
	put(3, e.layer);
	put(2, 0);
	put(3, 7);
	if (ref_idc) {
		put(2, 0);
		nal_end();
	} else {
		nal_data();
	}
}

static void slice(u32 first)
{
	u32 ref_idc = e.type == PIC_I ? 3 : e.keep;
	u32 i;

	WR(0x2114, e.type == PIC_P);
	if (O_CABAC)
		WR(0x2110, 1);
	if (e.layers > 1)
		prefix(ref_idc);
	nal_begin();
	put(1, 0);
	put(2, ref_idc);
	put(5, (e.type == PIC_I) ? 5 : 1);
	put_ue(first);
	put_ue(e.type == PIC_I ? 2 : 0);
	put_ue(0);
	put(4, h.frame_num & 15);
	if (e.type == PIC_I)
		put_ue(h.idr_id & 0xffff);
	if (e.type == PIC_P) {
		put(1, 0);			/* one reference */
		put(1, e.layers > 1);
		if (e.layers > 1) {
			put_ue(2);
			put_ue(h.index[e.ref - e.s]);
			put_ue(3);
		}
	}
	if (e.type == PIC_I) {
		put(1, 0);
		put(1, e.layers > 1);		/* a long-term reference, number 0 */
	} else if (ref_idc) {
		put(1, e.layers > 1);
		if (e.layers > 1) {
			if (!h.marked) {
				put_ue(4);	/* how many long-term references there may be */
				put_ue(refs());
			}
			put_ue(6);		/* this one becomes one */
			put_ue(h.index[e.cur - e.s]);
			put_ue(0);
		}
	}
	if (O_CABAC && e.type == PIC_P)
		put_ue(0);
	put_se(e.q - h.qp);
	if (deblock_control()) {
		i = O_DEBLOCK;
		put_ue(i);
		if (i != 1) {
			put_se(h.alpha);
			put_se(h.beta);
		}
	}
}

static void registers(void)
{
	u32 s = e.scratch, i, p = profile() == CONSTRAINED ? BASELINE : profile();

	enc_common(e.mbw, e.mbh);
	enc_table(fixed);
	for (i = 0; i < sizeof(zeros) / 2; i++)
		WR(zeros[i], 0);
	for (i = 0; i < sizeof(profiles) / 2; i++)
		WR(profiles[i], p);
	enc_lambda();

	/* work memory: lines for intra prediction and deblocking, entropy coder, motion vectors, output */
	WR(0xb01c, s);
	WR(0xc020, s);
	s += 64 * e.mbw;
	WR(0x2020, s);
	s += 32 * (e.mbw + 1);
	WR(0x5254, s);
	WR(0x5a54, s);
	s += 16 * (e.mbw + 3);
	WR(0x6050, s);
	/* 4 bits for each macroblock, of the reference and of this picture */
	WR(0x5a88, (e.ref ? e.ref : e.cur)->motion);
	WR(0x5a9c, e.cur->motion);

	WR(0x5a64, e.layers > 1 && e.type == PIC_P);	/* the reference is a long-term one */
	WR(0x2108, O_CABAC);
	WR(0xb028, O_CABAC);
	WR(0xb03c, p == BASELINE);
	WR(0x2124, O_CONSTRAINED);
	WR(0xb024, O_CONSTRAINED);
	WR(0xc028, O_CONSTRAINED);
	WR(0x2150, O_DEBLOCK);
	WR(0x2154, 2 * h.alpha);
	WR(0x2158, 2 * h.beta);
}

static void begin(void)
{
	registers();
	enc_rate_unit();
	enc_out(e.stream, e.stream_size, 1);
	if (e.type == PIC_I && (e.count ? O_REPEAT : e.options >> 2 & 1)) {
		sps();
		pps();
	}
	if (O_PACKING && (e.type == PIC_I || (RD(0xfc4c) & 3) == 2))
		frame_packing();
}
static int picture(void)
{
	u32 total = e.mbw * e.mbh, n, i;

	if (e.type == PIC_I)
		h.frame_num = 0;
	if (e.keep) {				/* the lowest index that is free from now on */
		for (n = !!e.position, i = 0; e.position && i < e.stores; i++)
			if (&e.s[i] != e.cur && enc_needed(&e.s[i], e.position + 1) && h.index[i] == n)
				n++, i = ~0u;
		h.index[e.cur - e.s] = n;
	}
	return enc_slices(e.mbw, total, enc_units(total), begin, slice);
}

static void done(void)
{
	h.frame_num += e.keep;
	if (e.type == PIC_I)
		h.marked = 0;
	else if (e.keep)
		h.marked = 1;
	if (e.type == PIC_I)
		h.idr_id++;
}

static u32 step(u32 qp)
{
	static const u8 s[] = { 10, 11, 13, 14, 16, 18 };
	u32 q = qp % 6;

	return s[q] << (qp - q) / 6;
}

const struct format enc_h264 = { CORE_H264, sizes, headers, picture, done, 0, step, 51 };
