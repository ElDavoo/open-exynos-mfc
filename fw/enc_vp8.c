// SPDX-License-Identifier: MIT
/*
 * VP8 encoder (RFC 6386). The core writes two streams at the same time: the picture
 * header and the macroblock modes go to the buffer of the driver, the coefficients to
 * the work memory, from where they are moved behind the first part.
 *
 * The probabilities follow the statistics of the picture before, which the core
 * collects. It also finds out itself which coefficient probabilities are worth a change.
 */
#include "enc.h"

#define O_PARTS		(e.copt >> 3 & 15)	/* 0, 2, 4, 8 partitions of coefficients */
#define O_NO_4X4	(e.copt >> 10 & 1)	/* no intra prediction of 4x4 blocks */
#define O_IVF		(!(e.copt >> 12 & 1))	/* with the headers of an IVF file */
#define TABLES		2048			/* probabilities, kept by the core */
#define COUNTS		3072			/* how often each coefficient token occurred */
#define UNIT_STATE	14
/*
 * counters: 0 macroblocks with coefficients, 1 intra, 2 last, 3 golden or alternate
 * reference, 4 luma modes (DC, V, H, TM, 4x4), 9 chroma modes, then for each component of
 * the motion vectors: 0 the values 0 to 7, 8 bits 0 to 9 of longer ones that are 1 (bit 3
 * also where it is not written), 18 longer ones, 19 those below 16, 20 negative ones
 */
#define STATS		55

enum { LAST = 1, GOLDEN, ALTREF };		/* the references */
/* tables of probabilities in the core */
enum { T_SKIP = 2, T_YMODE = 7, T_UVMODE = 8, T_MV = 10, T_INTRA = 11, T_LAST = 12, T_GOLDEN = 13 };

static struct {
	u32 counted[2];				/* there are counts for I and P pictures */
	u8 skip[2], intra;			/* probabilities for the next picture of this type */
	struct probs { u8 mv[2][19], ymode[4], uvmode[3]; } known, now;	/* what a decoder has; and with this picture */
	u16 seen[2][19][2];			/* zeros and ones that these probabilities were used for, fading */
	u16 stat[STATS];			/* counters of the core for the last picture */
	u8 slot[STORES];			/* reference that a store is */
	u32 parts, part;			/* log2 of the number of partitions of coefficients; memory for each */
	u32 size[8];				/* of the partitions */
	u32 state[8][UNIT_STATE];		/* of the stream unit */
} v;

/* work memory: coefficients, lines (see registers()), tables, counts */
static u32 lines(void) { return e.scratch + (v.part << v.parts); }
static u32 tables(void) { return lines() + 64 * e.mbw + 16 * (e.mbw + 3) + 512 * e.mbw + 2048; }

static u32 sizes(u32 *scratch)
{
	e.copt = RD(0xfdb0);
	enc_layers(0);
	if (e.layers > 6)
		e.layers = 6;			/* there are three references */
	enc_motion(0);
	v.parts = O_PARTS >= 8 ? 3 : O_PARTS >= 4 ? 2 : O_PARTS >= 2;
	while (1u << v.parts > e.mbh)		/* none may be empty */
		v.parts--;
	/* room for 5 / 4 of the picture as it is; more is not possible even with the finest quantiser */
	v.part = (((e.mbh + (1u << v.parts) - 1) >> v.parts) * e.mbw * 480 + 1024 + 255) & ~255u;
	*scratch = tables() - e.scratch + TABLES + 2 * COUNTS;
	return 4;
}

static void headers(void)
{
	static const char kind[] = "DKIFVP80";
	u32 i;

	v.counted[0] = v.counted[1] = 0;
	v.skip[0] = v.skip[1] = v.intra = 0;
	if (!O_IVF)
		return;
	for (i = 0; i < 4; i++)
		put(8, kind[i]);
	put(32, 0x00002000);			/* version 0, 32 bytes */
	for (i = 4; i < 8; i++)
		put(8, kind[i]);
	put(16, (e.w & 0xff) << 8 | e.w >> 8);
	put(16, (e.h & 0xff) << 8 | e.h >> 8);
	put(16, (e.fps_num & 0xff) << 8 | e.fps_num >> 8);
	put(16, 0);
	put(16, (e.fps_den & 0xff) << 8 | e.fps_den >> 8);
	put(16, 0);
	put(32, 0);
	put(32, 0);
	nal_data();
}

/* the arithmetic coder for the header: n bits, each with this probability to be 0 */
static void bits(u32 p, u32 n, u32 val) { WR(0x29f4, p << 12 | n << 8 | val); }
static void flag(u32 val) { bits(128, 1, val); }
static void literal(u32 n, u32 val) { bits(128, n, val); }
static void prob(u32 table, u32 i, u32 p)
{
	WR(0x29a0, table);
	WR(0x29a4, i);
	WR(0x29a8, p);
}

/* tables and counts between the core and the memory */
static void move_tables(u32 store)
{
	WR(0x2964, 0);
	WR(0x2960, tables());
	WR(0x296c, store);
	WR(0x2970, 1);
	until(0x2974, 1, 1);
}
static void move_counts(u32 store)
{
	WR(0x29ec, 0);
	WR(0x29e8, tables() + TABLES + e.type * COUNTS);
	WR(0x29dc, store);
	WR(0x29e0, 1);
	until(0x29e4, 1, 1);
}

/* RFC 6386, 17.2 */
static const u8 mv_default[2][19] = {
	{ 162, 128, 225, 146, 172, 147, 214, 39, 156, 128, 129, 132, 75, 145, 178, 206, 239, 254, 254 },
	{ 164, 128, 204, 170, 119, 235, 140, 230, 228, 128, 130, 130, 74, 148, 180, 203, 236, 254, 254 },
};
static const u8 mv_update[2][19] = {
	{ 237, 246, 253, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 250, 250, 252, 254, 254 },
	{ 231, 243, 245, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 251, 251, 254, 254, 254 },
};

/* bits * 16 for a symbol of this probability */
static u32 cost(u32 p)
{
	static const u8 l[16] = { 16, 15, 13, 12, 11, 9, 8, 7, 7, 6, 5, 4, 3, 2, 2, 1 };	/* 16 log2(2 / (1 + i / 16)) */
	u32 n = 0;

	for (; p < 128; p <<= 1)
		n += 16;
	return n + l[(p - 128) >> 3];
}
static u32 share(u32 part, u32 total)		/* as a probability */
{
	u32 p = total ? divide(256 * part + total / 2, total) : 128;

	return p < 1 ? 1 : p > 255 ? 255 : p;
}
/* changes a probability if that saves bits, judging by the pictures before */
static void vector_prob(u32 k, u32 i)
{
	u32 n0 = v.seen[k][i][0], n1 = v.seen[k][i][1], old = v.known.mv[k][i], p = share(n0, n0 + n1) & ~1u, u = mv_update[k][i];

	p = p ? p : 1;
	if (n0 * cost(old) + n1 * cost(256 - old) + cost(u) <= n0 * cost(p) + n1 * cost(256 - p) + cost(256 - u) + 7 * 16)
		p = old;
	bits(u, 1, p != old);
	if (p != old)
		literal(7, p >> 1);
	prob(T_MV, k << 5 | i, p);
	v.now.mv[k][i] = p;
}
/* the same for the modes of intra macroblocks; all of a kind are sent or none */
static void mode_probs(u32 table, const u8 *known, u8 *now, u32 n)
{
	const u16 *c = v.stat + (table == T_YMODE ? 4 : 9);
	u32 c0[4], c1[4], best[4], i, old = 0, new = 8 * 16 * n;

	/* the trees: DC, V, H, TM, 4x4 as 0, 100, 101, 110, 111; for chroma DC, V, H, TM as 0, 10, 110, 111 */
	c0[0] = c[0];
	c1[0] = c[1] + c[2] + c[3] + (n == 4 ? c[4] : 0);
	c0[1] = c[1] + (n == 4 ? c[2] : 0);
	c1[1] = c1[0] - c0[1];
	c0[2] = n == 4 ? c[1] : c[2];
	c1[2] = n == 4 ? c[2] : c[3];
	c0[3] = c[3];
	c1[3] = c[4];
	for (i = 0; i < n; i++) {
		best[i] = share(c0[i], c0[i] + c1[i]);
		old += c0[i] * cost(known[i]) + c1[i] * cost(256 - known[i]);
		new += c0[i] * cost(best[i]) + c1[i] * cost(256 - best[i]);
	}
	flag(v.counted[PIC_P] && new < old);
	for (i = 0; i < n; i++) {
		u32 p = v.counted[PIC_P] && new < old ? best[i] : known[i];

		if (v.counted[PIC_P] && new < old)
			literal(8, p);
		prob(table, i, p);
		now[i] = p;
	}
}
/* what the counters say about motion vectors */
static void count_vectors(void)
{
	/* RFC 6386, 17.2: the tree for the values 0 to 7; those under the 0 and the 1 of each node */
	static const u8 node[7][2] = { { 0x0f, 0xf0 }, { 0x03, 0x0c }, { 0x01, 0x02 }, { 0x04, 0x08 }, { 0x30, 0xc0 }, { 0x10, 0x20 }, { 0x40, 0x80 } };
	u32 k, i, j;

	for (k = 0; k < 2; k++) {
		const u16 *c = v.stat + 13 + 21 * k;
		u32 n[19][2], below = 0;

		zero(n, sizeof(n));
		for (i = 0; i < 8; i++) {
			below += c[i];
			for (j = 0; j < 7; j++) {
				n[2 + j][0] += node[j][0] >> i & 1 ? c[i] : 0;
				n[2 + j][1] += node[j][1] >> i & 1 ? c[i] : 0;
			}
		}
		n[0][0] = below;
		n[0][1] = c[18];
		n[1][1] = c[20];
		n[1][0] = below - c[0] + c[18] - c[20];
		for (i = 0; i < 10; i++) {
			n[9 + i][1] = c[8 + i];
			n[9 + i][0] = c[18] - c[8 + i];
		}
		n[12][1] -= c[19] < n[12][1] ? c[19] : n[12][1];
		for (i = 0; i < 19; i++)
			for (j = 0; j < 2; j++)
				v.seen[k][i][j] = v.seen[k][i][j] / 2 + n[i][j];
	}
}

/* bytes in front of the first part: IVF, frame tag, start code and size */
static u32 head(void) { return (O_IVF ? 12 : 0) + (e.type == PIC_I ? 10 : 3); }
static const u8 mode_default[7] = { 112, 86, 140, 37, 162, 101, 204 };
static u32 filter_level(void) { return e.type == PIC_I ? e.q / 3 : 3 * e.q / 10; }

static void header(u32 refresh)
{
	u32 i, k, counted = v.counted[e.type];

	/* first the bytes that are known at the end */
	WR(0x3044, 1);
	WR(0x3044, 4);
	until(0x311c, 1, 1);
	WR(0x3044, 0);
	for (i = 0; i < head(); i++)
		WR(0x3920, 0);

	WR(0x2980, 1);
	if (e.type == PIC_I)
		WR(0x2968, 1);			/* the standard probabilities */
	else
		move_tables(0);
	WR(0x29d8, !counted);
	if (counted)
		move_counts(0);

	if (e.type == PIC_I)
		literal(2, 0);			/* colours, clamping */
	flag(0);				/* segments */
	flag(e.profile & 1);			/* simple filter */
	literal(6, filter_level());
	literal(3, 0);
	flag(1);				/* filter level: +1 for intra, +1 for 4x4 prediction, -1 for no motion */
	flag(e.type == PIC_I);
	if (e.type == PIC_I) {
		flag(1);
		literal(6, 1);
		literal(4, 0);
		flag(1);
		literal(6, 1);
		literal(2, 1);
		literal(6, 1);
		literal(3, 4);
	}
	literal(2, v.parts);
	literal(7, e.q);
	literal(5, 0);
	if (e.type == PIC_P) {
		flag(refresh == GOLDEN);
		flag(refresh == ALTREF);
		if (refresh != GOLDEN)
			literal(2, 0);		/* no copies */
		if (refresh != ALTREF)
			literal(2, 0);
		literal(2, 0);			/* signs */
	}
	flag(!!refresh);			/* the probabilities stay for the next pictures */
	if (e.type == PIC_P)
		flag(refresh == LAST);
	WR(0x29c4, 1);				/* the core writes the updates for coefficients */
	until(0x29c8, 1, 1);
	flag(1);
	i = v.skip[e.type] ? v.skip[e.type] : e.type == PIC_P && v.skip[PIC_I] ? v.skip[PIC_I] : 255;
	prob(T_SKIP, 0, i);
	literal(8, i);
	if (e.type == PIC_I)
		return;
	i = v.intra ? v.intra : 1;
	prob(T_INTRA, 0, i);
	literal(8, i);
	k = e.ref ? v.slot[e.ref - e.s] : LAST;
	prob(T_LAST, 0, k == LAST ? 255 : 1);
	literal(8, k == LAST ? 255 : 1);
	prob(T_GOLDEN, 0, k == GOLDEN ? 255 : 1);
	literal(8, k == GOLDEN ? 255 : 1);
	mode_probs(T_YMODE, v.known.ymode, v.now.ymode, 4);
	mode_probs(T_UVMODE, v.known.uvmode, v.now.uvmode, 3);
	for (k = 0; k < 2; k++)
		for (i = 0; i < 19; i++)
			vector_prob(k, i);
}

static const u32 fixed[] = {
	0x1058u << 16 | 16, 0x290c0001, 0x29180001, 0x60b40001, 0x60bc0001, 0x60c0ff01, 0xb0180001, 0xc0600001, 0xc0680080, 0xc0700400,
	0xc0780100, 0xc07c0000 | TUNED(0, 60), 0xc0800040, 0xc0880100, 0,
};
static const u16 zeros[] = {
	0x1024, 0x1028, 0x1040, 0x1044, 0x1048, 0x1050, 0x2910, 0x2914, 0x291c, 0x2920, 0x2924, 0x2928, 0x2944, 0x2948, 0x294c, 0x2950,
	0x60a0, 0x60a4, 0x60b0, 0x60b8, 0x903c, 0xb020, 0xc090, 0xe050, 0xe054, 0xe058, 0xe05c,
};
static const u16 profiles[] = { 0x1008, 0x2008, 0x2904, 0x5a08, 0x6008, 0x8008, 0x9008 };

static void registers(void)
{
	static const u8 lambda[52] = {
		4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 12, 13, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15, 15,
		16, 16, 18, 18, 19, 19, 19, 19, 19, 20, 22, 22, 21, 22, 22, 22, 22,
	};
	u32 s = lines(), i, k;

	enc_common(e.mbw, e.mbh);
	enc_table(fixed);
	for (i = 0; i < sizeof(zeros) / 2; i++)
		WR(zeros[i], 0);
	for (i = 0; i < sizeof(profiles) / 2; i++)
		WR(profiles[i], e.profile & 3);
	for (i = 0; i < 52; i++)
		WR(0x5300 + 4 * i, lambda[i]);
	WR(0xb01c, s);
	WR(0xc020, s);
	s += 64 * e.mbw;
	WR(0x5254, s);
	WR(0x5a54, s);
	s += 16 * (e.mbw + 3);
	WR(0x6050, s);

	k = e.type == PIC_P ? v.slot[e.ref - e.s] : LAST;
	WR(0x29f0, k == LAST ? 0 : k);
	WR(0x2900, e.type == PIC_I);
	WR(0x295c, e.type == PIC_P);
	WR(0x2908, v.parts);
	WR(0x292c, e.q);
	WR(0x6024, e.q);
	WR(0x60a8, e.profile & 1);
	WR(0x60ac, filter_level());
	WR(0xc030, O_NO_4X4);
	WR(0xe020, 0x7f);
}

/* ---- the partitions of coefficients: rows of macroblocks take turns ---- */
static const u16 unit_regs[UNIT_STATE] = {
	0x3014, 0x301c, 0x3060, 0x3068, 0x3064, 0x30a0, 0x30a4, 0x30a8, 0x30ac, 0x30b0, 0x3084, 0x3110, 0x30f0, 0x30f8,
};
static void part_save(u32 k)
{
	u32 i;

	until(0x304c, ~0u, 0);
	for (i = 0; i < UNIT_STATE; i++)
		v.state[k][i] = RD(unit_regs[i]);
}
static void part_load(u32 k)
{
	u32 i;

	until(0x304c, ~0u, 0);
	for (i = 0; i < UNIT_STATE; i++)
		WR(unit_regs[i], v.state[k][i]);
}
/* a new partition: the unit's buffer of 16 entries is divided among them */
static void part_begin(u32 k)
{
	u32 slot = k * (16u >> v.parts);

	until(0x304c, ~0u, 0);
	WR(0x3060, slot);
	WR(0x3068, slot);
	WR(0x3064, slot);
	WR(0x3014, k * v.part);
	WR(0x301c, k * v.part);
	WR(0x3040, 1);
	WR(0x3040, 4);
	WR(0x3044, 1);
	WR(0x3044, 4);
	WR(0x3044, 0);
}

static int part_end(u32 k)
{
	int r;

	nal_data();
	WR(0x3040, 0x10);
	r = enc_wait(0x3140, 4, 4);
	WR(0x3140, 0);
	v.size[k] = RD(0x301c) - k * v.part;
	return r;
}

/* starts the core, and changes the partition after each row */
static int run(void)
{
	u32 n = 1u << v.parts, row, k = 0;
	int r;

	WR(0x1134, 0);
	enc_start();
	for (row = 0; n > 1 && row + 1 < e.mbh; row++) {
		r = enc_wait(0x1134, 1, 1);
		if (r == ERR_TIMEOUT)
			return r;
		if (row + n >= e.mbh) {		/* that was its last row */
			r = part_end(k);
			if (r)
				return r;
		}
		part_save(k);
		k = (row + 1) & (n - 1);
		if (row + 1 < n)
			part_begin(k);
		else
			part_load(k);
		WR(0x1134, 0);
		WR(0x1130, 1);
	}
	r = enc_finish();
	return r ? r : part_end(k);
}

/* The frame tag, the sizes and the places of the parts are known only now. */
static void poke(u32 *at, u32 val, u32 bytes)
{
	for (; bytes--; val >>= 8)
		POKE((*at)++, val & 0xff);
}
static int assemble(u32 first)
{
	u32 n = 1u << v.parts, i, at = e.stream, total = first, coded = first - head();

	for (i = 0; i < n; i++)
		total += v.size[i] + (i + 1 < n ? 3 : 0);
	if (total > e.stream_size)
		return ENC_FULL;
	if (O_IVF) {
		poke(&at, total - 12, 4);
		poke(&at, e.count, 4);
		poke(&at, 0, 4);
	}
	poke(&at, coded << 5 | 1 << 4 | (e.profile & 3) << 1 | (e.type == PIC_P), 3);
	if (e.type == PIC_I) {
		poke(&at, 0x2a019d, 3);
		poke(&at, e.w, 2);
		poke(&at, e.h, 2);
	}
	at = e.stream + first;
	for (i = 0; i + 1 < n; i++)
		poke(&at, v.size[i], 3);
	for (i = 0; i < n; at += v.size[i++])
		if (v.size[i])
			copy_memory(at, e.scratch + i * v.part, v.size[i]);
	e.bits = 8 * total;
	return 0;
}

static int picture(void)
{
	u32 refresh = !e.keep ? 0 : e.type == PIC_I || !e.position ? LAST : 0, i, first;
	int r;

	if (e.type == PIC_I) {
		for (i = 0; i < 19; i++) {
			v.known.mv[0][i] = mv_default[0][i];
			v.known.mv[1][i] = mv_default[1][i];
		}
		for (i = 0; i < 7; i++)
			*(i < 4 ? &v.known.ymode[i] : &v.known.uvmode[i - 4]) = mode_default[i];
		v.now = v.known;
	}
	/* a picture of the lowest layer becomes the last one; others take a place that is not needed */
	if (e.keep && !refresh) {
		refresh = GOLDEN;
		for (i = 0; i < e.stores; i++)
			if (&e.s[i] != e.cur && enc_needed(&e.s[i], e.position + 1) && v.slot[i] == GOLDEN)
				refresh = ALTREF;
	}
	v.slot[e.cur - e.s] = refresh ? refresh : LAST;

	registers();
	enc_rate_unit();
	/* the stream unit for the modes writes to the driver's buffer, the other one to the work memory */
	enc_out(e.scratch, v.part << v.parts, 0);
	enc_out_modes(e.stream, e.stream_size);
	WR(0x306c, 16u >> v.parts);
	WR(0x102c, 1);
	header(refresh);
	r = run();
	if (r)
		return r;
	first = RD(0x3638) >> 3;
	WR(0x3608, 8);
	WR(0x3600, 8);
	r = enc_wait(0x3664, 4, 4);
	WR(0x3664, 0);
	if (r)
		return r;
	until(0x7018, ~0u, 0);

	for (i = 0; i < (e.type == PIC_I ? 1 : STATS); i++) {
		if (!i || i == 13 || i == 34)
			WR(0x29d0, i);
		v.stat[i] = RD(0x29d4);
	}
	return assemble(first);
}

static void done(void)
{
	if (e.keep) {				/* a decoder has the new probabilities now */
		move_tables(1);
		v.known = v.now;
	}
	move_counts(1);
	v.counted[e.type] = 1;
	v.skip[e.type] = share(v.stat[0], e.mbw * e.mbh);
	if (e.type == PIC_P) {
		v.intra = share(v.stat[1], e.mbw * e.mbh);
		count_vectors();
	}
}

/* RFC 6386, 14.1: steps of the AC coefficients */
static u32 step(u32 qp)
{
	return 6 * (qp < 57 ? qp + 4 : qp < 92 ? 60 + 2 * (qp - 56) : qp < 113 ? 131 + 3 * (qp - 91) : 194 + 6 * (qp - 112));
}

const struct format enc_vp8 = { CORE_VP8, sizes, headers, picture, done, 0, step, 127 };
