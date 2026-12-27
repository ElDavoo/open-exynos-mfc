// SPDX-License-Identifier: MIT
/*
 * HEVC encoder: main profile (ITU-T H.265). The core works with coding tree blocks
 * of 32, coding blocks of 32 and 16 and transforms of 8, one reference picture, no SAO.
 */
#include "enc.h"

#define O_REFRESH	(e.copt >> 3 & 3)	/* key pictures: 1 CRA, 2 IDR */
#define O_CONSTRAINED	(e.copt >> 5 & 1)
#define O_LOSSLESS	(e.copt >> 6 & 1)
#define O_WAVEFRONT	(e.copt >> 7 & 1)
#define O_NO_DEBLOCK	(e.copt >> 8 & 1)
#define O_ACROSS	(e.copt >> 9 & 1)	/* deblocking across slices */
#define O_LAYER_QP	(e.copt >> 11 & 1)
#define O_STRONG	(e.copt >> 15 & 1)
#define O_NO_TMVP	(e.copt >> 17 & 1)
#define O_MERGE		(e.copt >> 18 & 7)
#define O_REPEAT	(e.copt >> 26 & 1)

enum { TRAIL_N = 0, TRAIL_R = 1, IDR_W_RADL = 19, IDR = 20, CRA = 21, VPS = 32, SPS = 33, PPS = 34 };
#define HEADER_ROOM	512			/* wavefront: the header is written last, and has to fit in front */
#define ROWS		68			/* of coding tree blocks: 2176 lines */

static struct {
	u32 qp;					/* in the picture parameter set */
	s32 beta, tc;				/* offsets */
	u32 chroma;				/* QP offsets, 5 bits each: Cb, Cr */
	u32 poc;
	u32 nal;
	u32 row[ROWS];				/* bytes of the rows of a wavefront picture */
} h;

static u32 cw(void) { return (e.mbw + 1) >> 1; }
static u32 ch(void) { return (e.mbh + 1) >> 1; }
static u32 still(void) { return (e.profile & 3) == 1; }		/* main still picture profile: only I pictures */
static u32 refs(void) { return (e.layers + 1) / 2; }
static u32 poc_bits(void) { return e.layers < 5 ? 5 : e.layers + 1; }
/* merge candidates. The driver's default is 0 for one only, which costs 5 % more bits: take it as "not set" */
static u32 merge(void) { return O_MERGE < 4 && TUNED(O_MERGE, 1) ? O_MERGE + 1 : 5; }

static s32 offset(u32 v)			/* -6 to 6 */
{
	s32 n = (s32)(v << 24) >> 24;

	return n < -6 ? -6 : n > 6 ? 6 : n;
}

static s32 five(u32 v)				/* a signed number of 5 bits, within the limits for QP offsets */
{
	s32 n = (s32)(v << 27) >> 27;

	return n < -12 ? -12 : n > 12 ? 12 : n;
}

static u32 sizes(u32 *scratch)
{
	u32 n;

	e.copt = RD(0xfdd4);
	enc_layers(O_LAYER_QP);
	if (still())
		e.gop = e.layers = 1;
	n = refs() + 1;
	e.own_motion = 0;
	if (e.mbw < 3) {
		/*
		 * The core hangs if a row has one block only. So code a wider picture and cut it.
		 * Then the driver's motion memory is too small, and we take work memory instead.
		 */
		e.mbw = 3;
		e.own_motion = 1;
	}
	e.flags = 0;
	e.small = (cw() + 3) * (ch() + 3) * 32;
	e.column = 128 * ch();
	*scratch = 64 * e.mbw + 32 * (cw() + 3) + 1024 * cw() + 2048;
	if (e.own_motion) {
		e.own_motion = *scratch;
		e.motion_size = e.small + e.column + 1280;	/* a multiple of 32 */
		*scratch += n * e.motion_size;
	}
	return n;
}

static void unit(u32 type, u32 layer)
{
	nal_begin();
	put(1, 0);
	put(6, type);
	put(6, 0);
	put(3, layer + 1);
}

/* table A.8: level * 10, luma samples per second / 1024, in a picture / 64, kbit/s (main tier) */
static const struct { u8 level; u32 speed; u16 size; u32 rate; } levels[] = {
	{ 10, 540, 576, 128 }, { 20, 3600, 1920, 1500 }, { 21, 7200, 3840, 3000 }, { 30, 16200, 8640, 6000 }, { 31, 32400, 15360, 10000 },
	{ 40, 65280, 34816, 12000 }, { 41, 130560, 34816, 20000 }, { 50, 261120, 65535, 25000 }, { 51, 522240, 65535, 40000 },
	{ 52, 1044480, 65535, 60000 }, { 60, 1044480, 65535, 60000 }, { 61, 2088960, 65535, 120000 }, { 62, 4177920, 65535, 240000 },
};
#define N_LEVELS	(sizeof(levels) / sizeof(*levels))
static u32 level(void)
{
	u32 asked = e.profile >> 8 & 0xff, n = 4 * e.mbw * e.mbh, i, k;

	for (k = 0; k < N_LEVELS - 1 && levels[k].level < asked; k++)
		;
	for (i = 0; i < N_LEVELS - 1; i++)
		if (n <= levels[i].size && (!e.fps16 || divide(n * e.fps16, 256) <= levels[i].speed) && divide(e.rate, 1000) <= levels[i].rate)
			break;
	e.level_rate = levels[i > k ? i : k].rate;
	return 3 * levels[i > k ? i : k].level;
}

static void profile_tier_level(void)
{
	u32 profile = still() ? 3 : 1, i;

	put(2, 0);
	put(1, e.profile >> 16 & 1);
	put(5, profile);
	put(32, profile == 3 ? 0x70000000 : 0x60000000);	/* compatible with */
	put(4, 0);				/* progressive, interlaced: not said */
	put(32, 0);
	put(12, 0);
	put(8, level());
	for (i = 1; i < e.layers; i++)
		put(2, 0);
	for (i = e.layers; e.layers > 1 && i < 9; i++)
		put(2, 0);
}
static void buffering(void)
{
	put(1, 0);				/* the same for all layers */
	put_ue(still() ? 0 : refs());
	put_ue(0);				/* shown in the order of the stream */
	put_ue(0);
}

static void vps(void)
{
	unit(VPS, 0);
	put(4, 0);
	put(2, 3);
	put(6, 0);
	put(3, e.layers - 1);
	put(1, 1);
	put(16, 0xffff);
	profile_tier_level();
	buffering();
	put(6, 0);
	put_ue(0);
	put(2, 0);
	nal_end();
}

static void sps(void)
{
	u32 w = 16 * e.mbw, h_ = 16 * e.mbh, crop = w != e.w || h_ != e.h;

	unit(SPS, 0);
	put(4, 0);
	put(3, e.layers - 1);
	put(1, 1);
	profile_tier_level();
	put_ue(0);
	put_ue(1);				/* 4:2:0 */
	put_ue(w);
	put_ue(h_);
	put(1, crop);
	if (crop) {
		put_ue(0);
		put_ue((w - e.w) / 2);
		put_ue(0);
		put_ue((h_ - e.h) / 2);
	}
	put_ue(0);
	put_ue(0);
	put_ue(poc_bits() - 4);
	buffering();
	put_ue(1);				/* coding blocks of 16 */
	put_ue(1);				/* to 32 */
	put_ue(1);				/* transforms of 8 */
	put_ue(0);
	put_ue(0);
	put_ue(0);
	put(4, 0);				/* no scaling lists, AMP, SAO, PCM */
	put_ue(1);				/* one set of references: the picture before */
	put_ue(1);
	put_ue(0);
	put_ue(0);
	put(1, 1);
	put(1, 0);
	put(1, !O_NO_TMVP);
	put(1, O_STRONG);
	put(2, 0);
	nal_end();
}

static void pps(void)
{
	unit(PPS, 0);
	put_ue(0);
	put_ue(0);
	put(7, 0);
	put_ue(0);				/* one reference */
	put_ue(0);
	put_se((s32)h.qp - 26);
	put(1, O_CONSTRAINED);
	put(1, 0);
	put(1, e.rate_mbs);			/* QP may change */
	if (e.rate_mbs)
		put_ue(1);			/* for each block of 16 */
	put_se(five(h.chroma));			/* Cb, Cr */
	put_se(five(h.chroma >> 5));
	put(3, 0);
	put(1, O_LOSSLESS);
	put(1, 0);
	put(1, O_WAVEFRONT);
	put(1, O_ACROSS);
	put(1, 1);
	put(1, !O_NO_DEBLOCK);			/* slices have their own offsets */
	put(1, O_NO_DEBLOCK);
	if (!O_NO_DEBLOCK) {
		put_se(0);
		put_se(0);
	}
	put(2, 0);
	put_ue(2);				/* merge candidates are the same within 16 pixels */
	put(2, 0);
	nal_end();
}

static void headers(void)
{
	h.beta = offset(RD(0xfde0));
	h.tc = offset(RD(0xfde4));
	h.chroma = (five(RD(0xfddc)) & 31) | (five(RD(0xfddc) >> 5) & 31) << 5;
	h.qp = e.rate_on ? 26 : e.layer_qp[0] != NOT_CODED ? e.layer_qp[0] : e.qp[PIC_I];
	h.qp = h.qp > 51 ? 51 : h.qp;
	vps();
	sps();
	pps();
}

static u32 length(u32 v)			/* bits that are needed to write numbers below v */
{
	u32 n = 0;

	for (v--; v; v >>= 1)
		n++;
	return n;
}

/* the pictures that are still needed, by this one or later */
static void reference_set(void)
{
	u32 i, k, n = 0, d[STORES], at = 0;

	for (i = 0; i < e.stores; i++) {
		u32 v = e.coded - e.s[i].number;

		if (e.type == PIC_I || &e.s[i] == e.cur || e.s[i].position == NOWHERE || !enc_needed(&e.s[i], e.position))
			continue;
		for (k = n++; k && d[k - 1] > v; k--)
			d[k] = d[k - 1];
		d[k] = v;
	}
	put(1, 0);
	put_ue(n);
	put_ue(0);
	for (i = 0; i < n; i++) {
		put_ue(d[i] - at - 1);
		put(1, e.coded - d[i] == e.ref->number);
		at = d[i];
	}
}

static void slice(u32 at)
{
	u32 total = cw() * ch(), i, n = 0, longest = 0;

	unit(h.nal, e.layer);
	put(1, !at);
	if (h.nal >= 16)
		put(1, 0);
	put_ue(0);
	if (at)
		put(length(total), at);
	put_ue(e.type == PIC_I ? 2 : 1);
	if (h.nal != IDR && h.nal != IDR_W_RADL) {
		i = e.layers > 1 || h.nal == CRA;
		put(poc_bits(), h.poc & ((1u << poc_bits()) - 1));
		put(1, !i);
		if (i)
			reference_set();
		if (!O_NO_TMVP)
			put(1, 1);
	}
	if (e.type == PIC_P) {
		put(1, 0);			/* one reference */
		put_ue(5 - merge());
	}
	put_se((s32)(e.q - h.qp));
	if (!O_NO_DEBLOCK) {
		put(1, 1);
		put(1, 0);
		put_se(h.beta);
		put_se(h.tc);
	}
	if (O_ACROSS)
		put(1, 1);
	if (O_WAVEFRONT) {			/* where the rows begin */
		for (i = 0; i + 1 < ch(); i++)
			longest = h.row[i] > longest ? h.row[i] : longest;
		put_ue(ch() - 1);
		if (ch() > 1) {
			n = length(longest);
			n = n ? n : 1;
			put_ue(n - 1);
			for (i = 0; i + 1 < ch(); i++)
				put(n, h.row[i] - 1);
		}
	}
	put(1, 1);
	i = -RD(0x3110) & 7;
	if (i)
		put(i, 0);
}

static const u32 fixed[] = {
	0x1058u << 16 | 5, 0x20bc0008, 0x20c00008, 0x2a000005, 0x2a040004, 0x2a080003, 0x2a0c0003, 0x2a180005, 0x2a1c0004, 0x2a200001,
	0x2a380002, 0x2a4c0001, 0x2a800001, 0x522c0001, 0x56280001, 0x582c0001, 0x5a240001, 0x5a080002, 0x5a7c0001, 0x5ac40008, 0x5ac80006,
	0x61080008, 0x610c0008, 0x61100005, 0x61140001, 0x80f40008, 0x80f80008, 0x9b400005, 0x9cd40008, 0x9cd80008, 0xb0ac0005, 0xb0b00004,
	0xb0d80008, 0xb0dc0008, 0xc0780100, 0xc07c0005, 0xc20c0001, 0xc2140001, 0xc21800ff, 0xc2200640, 0xc234000c, 0,
};
static const u16 zeros[] = {
	0x202c, 0x2030, 0x20a0, 0x2a10, 0x2a14, 0x2a28, 0x2a30, 0x2a3c, 0x2a64, 0x2a6c, 0x2a70, 0x2a74, 0x5a84, 0x9b44, 0x9b48, 0x9b4c,
	0x9b54, 0xa00c, 0xb020, 0xb0b8, 0xb0bc, 0xb0c4, 0xc060, 0xc21c, 0xc230, 0xc298, 0xc2a0,
};

static void registers(void)
{
	u32 s = e.scratch, i, k, d;

	enc_common(cw(), ch());
	enc_table(fixed);
	for (i = 0; i < sizeof(zeros) / 2; i++)
		WR(zeros[i], 0);
	enc_lambda();
	WR(0xb500 + 4 * 23, 3);
	WR(0xb500 + 4 * 27, 5);
	WR(0xb500 + 4 * 28, 5);
	WR(0x2090, 16 * e.mbw);
	WR(0x2094, 16 * e.mbh);
	WR(0x6100, 16 * e.mbw);
	WR(0x6104, 16 * e.mbh);
	WR(0xb0c0, cw());
	WR(0xb0c8, ch());

	WR(0xb01c, s);
	WR(0xc020, s);
	s += 64 * e.mbw;
	WR(0x5254, s);
	WR(0x5a54, s);
	s += 32 * (cw() + 3);
	WR(0x6050, s);

	/* one reference, not in the way of the others */
	WR(0x9040, 0);
	WR(0x9044, 0);
	WR(0xa180, (e.ref ? e.ref : e.cur)->chroma);
	WR(0xa184, (e.ref ? e.ref : e.cur)->chroma);
	/* distances in time: to the reference, and from there to its own */
	d = e.type == PIC_P ? e.coded - e.ref->number : 0;
	k = d && e.ref->distance ? divide(256 * d, e.ref->distance) : 0;
	WR(0x5a64, 1 << 16 | 1);		/* no long-term references */
	WR(0x5a68, 1 << 16 | 1);
	WR(0x5a6c, d << 16 | d);
	WR(0x5a70, d ? 0x100 << 13 | 0x100 : 0);
	WR(0x5a74, k << 13 | k);
	WR(0x5a78, k << 13 | k);
	WR(0x5a80, (e.ref ? e.ref : e.cur)->motion);
	if (O_NO_TMVP) {
		WR(0x525c, 0);
		WR(0x5a5c, 0);
	}

	WR(0x2a24, O_WAVEFRONT);
	WR(0x2a2c, O_LOSSLESS);
	WR(0xb0d4, O_LOSSLESS);
	WR(0x2a50, O_CONSTRAINED);
	WR(0xb024, O_CONSTRAINED);
	WR(0x2a54, O_NO_DEBLOCK);
	WR(0x6118, O_NO_DEBLOCK ? 3 : 2);
	WR(0x2a58, O_ACROSS);
	WR(0xb0b4, O_STRONG);
	WR(0xc210, O_STRONG);
	WR(0x2a48, e.rate_mbs);
	WR(0x2a78, merge());
	WR(0x5a90, merge());
	WR(0x6120, h.chroma);
	WR(0xb02c, h.chroma);
	WR(0x6124, h.beta);
	WR(0x6128, h.tc);
	WR(0x1134, 0);
	WR(0x2a40, e.type);
	WR(0x2a44, e.type);
	WR(0x5260, e.type);
	WR(0x5a60, e.type);
	WR(0xb0cc, e.type == PIC_I);
}

/*
 * Each row of blocks is a stream of its own, which a decoder can begin when it is two
 * blocks ahead in the row above. The header tells where the rows begin, so it is written
 * last, and the data moved to its end.
 */
static int wavefront(void)
{
	/* the unit writes from a multiple of 16 on, and clears what is before in these 16 bytes */
	u32 room = ((e.start + 15) & ~15u) + HEADER_ROOM, i, bits, before = 0, extra = 0, x, total, head;
	int r;

	enc_out(e.stream + room + HEADER_ROOM, e.stream_size - room - HEADER_ROOM, 1);
	WR(0x3044, 1);
	WR(0x3044, 4);
	WR(0x3044, 0);
	until(0x311c, 1, 1);
	WR(0x1134, 0);
	enc_start();
	for (i = 0; i + 1 < ch(); i++) {
		r = enc_wait(0x1134, 1, 1);
		if (r == ERR_TIMEOUT)
			return r;
		nal_data();
		bits = RD(0x3110);
		x = RD(0x3024);			/* emulation prevention bytes */
		h.row[i] = ((bits - before) >> 3) + x - extra;
		before = bits;
		extra = x;
		WR(0x1134, 0);
		WR(0x1130, 1);			/* go on */
	}
	r = enc_finish();
	if (r)
		return r;
	r = enc_flush();
	total = RD(0x301c);
	if (r)
		return r;
	enc_out(e.stream + room, HEADER_ROOM, 1);
	slice(0);
	nal_data();
	r = enc_flush();
	head = RD(0x301c);
	copy_memory(e.stream + e.start, e.stream + room, head);
	head += e.start;
	copy_memory(e.stream + head, e.stream + room + HEADER_ROOM, total);
	e.bits = 8 * (head + total);
	return r;
}

static void begin(void)
{
	registers();
	enc_rate_unit();
	enc_out(e.stream, e.stream_size, 1);
	if (e.type == PIC_I && (e.coded ? O_REPEAT : e.options >> 2 & 1)) {
		vps();
		sps();
		pps();
	}
}
static int picture(void)
{
	u32 total = cw() * ch();
	int r;

	if (e.type == PIC_I && !(O_REFRESH == 1 && !e.forced))
		h.poc = 0;
	h.nal = e.type == PIC_I ? O_REFRESH == 1 && e.coded && !e.forced ? CRA : IDR : e.keep ? TRAIL_R : TRAIL_N;
	if (!O_WAVEFRONT)
		return enc_slices(cw(), total, enc_units(total), begin, slice);
	begin();
	WR(0x1040, 0);
	WR(0x102c, 1);
	WR(0x2034, e.q);
	WR(0x1028, 0);
	WR(0x1024, 0);
	WR(0x1044, total - 1);
	r = enc_flush();
	e.start = RD(0x301c);
	return r ? r : wavefront();
}

static void done(void) { h.poc++; }

static u32 step(u32 qp) { return enc_h264.step(qp); }

const struct format enc_hevc = { CORE_HEVC, sizes, headers, picture, done, 0, step, 51 };
