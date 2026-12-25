// SPDX-License-Identifier: MIT
/*
 * MPEG-4 Part 2 encoder (ISO/IEC 14496-2, Simple profile, and Advanced Simple with
 * quarter pixels) and H.263 encoder (Baseline; with PLUSPTYPE for other sizes).
 */
#include "enc.h"

#define H263		(e.codec == ENC_H263)
#define ADVANCED	(!H263 && (e.profile & 0x3f) == 1)	/* Advanced Simple profile */

static struct {
	u32 num;				/* MPEG-4 counts the time in 1 / num seconds */
	u32 time, part;				/* since the last full second; H.263: the temporal reference */
	u32 seconds;				/* that have passed since the last coded picture */
	u32 packets;				/* the header says that there are resync markers */
	u32 rounding, odd;			/* half pixels are rounded down in every second picture, or the pictures get brighter */
} m;

static void start_code(u32 code) { WR(0x3480, code); }
/* next_start_code(): a zero, then ones up to the next byte */
static void stuff(void)
{
	u32 n = 8 - (RD(0x3110) & 7);

	put(n, (1u << (n - 1)) - 1);
}
static u32 length(u32 v)
{
	u32 n = 0;

	for (; v; v >>= 1)
		n++;
	return n ? n : 1;
}

static u32 sizes(u32 *scratch)
{
	u32 level = e.profile >> 8 & 0xff;

	if (H263 || (!ADVANCED && (!level || level == 9)))
		e.range_x = e.range_y = 16;	/* no longer vectors allowed */
	*scratch = 16 * (e.mbw + 3);
	enc_motion(H263 ? 0 : (e.mbw * e.mbh + 127) / 128 * 16);
	return 2;
}

/* Simple profile: macroblocks per second, in a picture, kbit/s */
static const struct { u8 code; u32 speed; u16 size, rate; } levels[] = {
	{ 8, 1485, 99, 64 }, { 9, 1485, 99, 128 }, { 1, 1485, 99, 64 }, { 2, 5940, 396, 128 }, { 3, 11880, 396, 384 },
	{ 4, 36000, 1200, 4000 }, { 5, 40500, 1620, 8000 }, { 6, 108000, 3600, 12000 },
};
static u32 profile_level(void)
{
	u32 asked = e.profile >> 8 & 0xff, n = e.mbw * e.mbh, i, k;

	if (ADVANCED)
		return 0xf0 | (asked > 7 ? 5 : asked);
	asked = !asked ? 8 : asked == 7 ? 3 : asked;
	for (k = 7; k && levels[k].code != asked; k--)
		;
	for (i = 0; i < 7; i++)
		if (n <= levels[i].size && (!e.fps16 || divide(n * e.fps16, 16) <= levels[i].speed) && divide(e.rate, 1000) <= levels[i].rate)
			break;
	e.level_rate = levels[i > k ? i : k].rate;
	return levels[i > k ? i : k].code;
}

static void sequence(void)
{
	u32 v = ADVANCED ? 5 : 1;		/* version of the tools */

	start_code(0x1b0);
	put(8, profile_level());
	start_code(0x1b5);
	put(1, 1);
	put(4, v);
	put(3, 1);
	put(4, 1);				/* video */
	put(1, 0);
	stuff();
	start_code(0x100);
	start_code(0x120);
	put(1, 0);
	put(8, ADVANCED ? 17 : 1);
	put(1, 1);
	put(4, v);
	put(3, 1);
	put(4, 1);				/* square pixels */
	put(1, ADVANCED);
	if (ADVANCED)
		put(4, 6);			/* 4:2:0, low delay: no B pictures; no buffer model */
	put(2, 0);				/* rectangular */
	put(1, 1);
	put(16, m.num);
	put(3, 5);				/* no fixed rate */
	put(13, e.w);
	put(1, 1);
	put(13, e.h);
	put(1, 1);
	put(1, 0);				/* not interlaced */
	put(1, 1);
	put(ADVANCED ? 2 : 1, 0);		/* no sprites */
	put(2, 0);				/* 8 bits, quantisation of H.263 */
	if (ADVANCED)
		put(1, 1);			/* quarter pixels */
	put(1, 1);
	put(1, !m.packets);
	put(1, 0);
	if (ADVANCED)
		put(2, 0);
	put(1, 0);
	stuff();
}

static void headers(void)
{
	m.num = e.fps_num;
	m.time = m.part = m.seconds = 0;
	m.packets = !H263 && RD(0xfa10);
	if (!H263) {
		sequence();
		nal_data();
	}
}

/* half pixels: 16 << (code - 1) pixels in each direction */
static u32 fcode(void)
{
	u32 r = e.range_x > e.range_y ? e.range_x : e.range_y, n = 1;

	for (r = ADVANCED ? 2 * r : r; r > 16u << (n - 1); )
		n++;
	return n;
}

static void vop(void)
{
	u32 n;

	start_code(0x1b6);
	put(2, e.type);
	for (n = m.seconds; n; n--)
		put(1, 1);
	put(1, 0);
	put(1, 1);
	put(length(m.num - 1), m.time);
	put(1, 1);
	put(1, 1);				/* coded */
	if (e.type == PIC_P)
		put(1, m.rounding);
	put(3, 0);
	put(5, e.q);
	if (e.type == PIC_P)
		put(3, fcode());
}

/* a video packet: can be decoded without the one before it */
static void packet(u32 at)
{
	unit_begin();
	put(e.type == PIC_P ? 16 + fcode() : 17, 1);
	put(length(e.mbw * e.mbh - 1), at);
	put(5, e.q);
	put(1, 0);
}

/* H.263, 5.1 */
static u32 standard(void)			/* the number of the size in the short header; 5: none */
{
	static const struct { u16 w, h; } known[] = { { 128, 96 }, { 176, 144 }, { 352, 288 }, { 704, 576 }, { 1408, 1152 } };
	u32 f;

	for (f = 0; f < 5 && (e.w != known[f].w || e.h != known[f].h); f++)
		;
	return f;
}
static void picture_header(void)
{
	u32 f = standard();

	put(22, 0x20);
	put(8, m.time & 0xff);
	put(5, 0x10);
	if (f < 5) {
		put(3, f + 1);
		put(1, e.type);
		put(4, 0);			/* no annexes */
		put(5, e.q);
		put(1, 0);
	} else {				/* PLUSPTYPE */
		put(3, 7);
		put(3, e.type == PIC_I);	/* with the size, or as before */
		if (e.type == PIC_I) {
			put(3, 6);
			put(15, 8);
		}
		put(3, e.type);
		put(6, m.rounding << 3 | 1);
		put(1, 0);
		if (e.type == PIC_I) {
			put(4, 2);		/* pixels 12:11 */
			put(9, (e.w + 3) / 4 - 1);
			put(1, 1);
			put(9, (e.h + 3) / 4);
		}
		put(5, e.q);
	}
	put(1, 0);
}
/* rows of macroblocks in a group */
static u32 group_rows(void) { return e.h <= 400 ? 1 : e.h <= 800 ? 2 : 4; }
static void group(u32 number)
{
	put(17, 1);
	put(5, number);
	put(2, e.type);				/* the same as long as the picture header is */
	put(5, e.q);
}

static const u16 zeros[] = {
	0x1024, 0x1028, 0x2024, 0x2608, 0x260c, 0x2610, 0x2614, 0x2618, 0x261c, 0x262c, 0x2630, 0x2634, 0x2638, 0x263c, 0x2640, 0x2644,
	0x2648, 0x264c, 0x2650, 0x2654, 0x2658, 0x265c, 0x2660, 0x2668, 0x2670, 0x2674, 0x2680, 0x2684, 0x2688, 0x268c, 0x2690, 0x2694,
	0x26a0, 0x26a4, 0x26a8, 0x26ac, 0x26b0, 0x26b4, 0x26b8, 0x528c, 0x6024, 0x6028, 0x6084, 0x6088, 0x60d0, 0x6114, 0x8020, 0x8030,
	0x8034, 0x8038, 0x8044, 0x8048, 0x90b0, 0xc000,
};
static const u16 h263_regs[] = { 0x1008, 0x2008, 0x5208, 0x5608, 0x5a08, 0x8008, 0x9008 };

static void registers(void)
{
	u32 i;

	enc_common(e.mbw, e.mbh);
	for (i = 0; i < sizeof(zeros) / 2; i++)
		WR(zeros[i], 0);
	for (i = 0; i < sizeof(h263_regs) / 2; i++)
		WR(h263_regs[i], H263);
	for (i = 0; i < 52; i++)		/* what a bit is worth in distortion: QP / 2 (tested) */
		WR(0x5300 + 4 * i, i < 32 ? TUNED((i + 1) / 2, i - (2 * i + 12) / 25) : 0);
	WR(0x1058, 16);
	m.rounding = TUNED(e.type == PIC_P && (!H263 || standard() == 5) && m.odd, 0);
	WR(0x903c, m.rounding);
	WR(0x6098, 1);
	WR(0x5254, e.scratch);
	WR(0x5a54, e.scratch);
	WR(0x5288, e.s[0].motion);
	WR(0x801c, e.s[0].motion);
	WR(0x2600, e.type);
	WR(0x2604, H263 ? 7 : 0);		/* no DC coefficients of their own */
	WR(0x803c, H263 ? 7 : 0);
	WR(0x2620, ADVANCED);
	WR(0x5650, ADVANCED);
	WR(0x5ad4, ADVANCED);
	WR(0x9038, ADVANCED);
	WR(0x2624, H263 ? 1 : fcode());
	WR(0x2628, H263 ? 3 : fcode());
}

static void begin(void)
{
	registers();
	enc_rate_unit();
	enc_out(e.stream, e.stream_size, 0);
	if (!H263 && e.type == PIC_I && !e.count && e.options >> 2 & 1)
		sequence();
}
static void part(u32 at)			/* the start of a picture, of a group, or of a packet */
{
	if (H263)
		at ? group(divide(at, group_rows() * e.mbw)) : picture_header();
	else
		at ? packet(at) : vop();
	WR(0x8040, e.q);
}
static int picture(void)
{
	u32 total = e.mbw * e.mbh;

	return enc_slices(e.mbw, total, H263 && e.slice_mode ? group_rows() * e.mbw :
			  !H263 && m.packets ? enc_units(total) : total, begin, part);
}

static void done(void)
{
	m.seconds = 0;
	m.odd = e.type == PIC_P && !m.odd;
}

/* the time of the next picture. H.263 counts in 1001 / 30000 seconds, 1 / 30 is close enough */
static void tick(void)
{
	u32 n;

	m.part += (H263 ? 30 : m.num) * e.fps_den;
	n = divide(m.part, e.fps_num);
	m.part -= n * e.fps_num;
	m.time += H263 && !n ? 1 : n;
	while (!H263 && m.time >= m.num) {
		m.time -= m.num;
		m.seconds++;
	}
}

static u32 step(u32 qp) { return 32 * qp; }

const struct format enc_mpeg4 = { CORE_MPEG4, sizes, headers, picture, done, tick, step, 31 };
