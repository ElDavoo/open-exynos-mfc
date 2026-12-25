// SPDX-License-Identifier: MIT
/*
 * The rate control of the encoders. One QP for a whole picture: the control of the core
 * within a picture costs quality, and it is not needed.
 *
 * For pictures of one kind, bits * step^SLOPE changes little from one to the next. So
 * the last pictures tell which quantiser step gives the wanted size. What was used too
 * much or too little is paid back over some time. If a picture is far too large (a cut,
 * the first picture), it is coded once more: the core is fast enough for that.
 *
 * Sizes and steps are logarithms here: 256 is a factor of 2.
 */
#include "enc.h"

#ifdef LAB			/* other values for experiments, from registers of the decoder */
#define P(i, def)	(RD(0xf1e0 + 4 * (i)) ? (s32)RD(0xf1e0 + 4 * (i)) : (def))
#else
#define P(i, def)	(def)
#endif

#define SLOPE(l)	((s32)(l) * 19 / 16)
#define QP_STEP		43				/* one QP of H.264 */
#define COARSE		(13 << 7)			/* the step of QP 44 */

enum { INTRA, INTER };					/* kinds of pictures */
static struct {
	s32 target;					/* bits of an average picture */
	s32 level;					/* what was used too much */
	s32 share[LAYERS], owe[LAYERS];			/* the same for each layer, if they have rates of their own */
	s32 cost[2][LAYERS];				/* the logarithm of bits * step^SLOPE; 0: not known */
	s32 horizon;					/* pictures over which the level is brought back to 0 */
	s32 room;					/* bits that a receiver can store, to leave out pictures; 0: do not */
	s32 want, most;					/* bits for this picture, and the limit */
	u32 tries;
	s32 last[LAYERS];				/* QP of the last P picture; -1: none */
} r;

static s32 lb(u32 x)					/* 256 log2(x) */
{
	u32 n = 31 - __builtin_clz(x | 1), m = (x << (31 - n)) >> 23 & 0xff;

	return n * 256 + m + (m * (256 - m) * 88 >> 16);
}
/* the opposite */
static u32 power(s32 l)
{
	u32 m = l & 0xff, n = l < 0 ? 0 : l >> 8;

	m = 256 + m - (m * (256 - m) * 88 >> 16);
	return n > 30 ? ~0u >> 2 : n > 8 ? m << (n - 8) : m << n >> 8;
}

/* the core's own control: off */
void enc_rate_unit(void)
{
	WR(0xe004, e.q);
	WR(0xe008, e.qp_max << 8 | e.qp_min);
	WR(0xe00c, 1000);
	WR(0xe010, 1000);
	WR(0xe014, 6 << 16 | 10);
	WR(0xe020, 2);
}

static s32 bits_for(u32 rate, u32 fps16)		/* 16 * rate / fps16 without 64 bits */
{
	u32 n;

	rate = rate > 300000000 ? 300000000 : rate;
	n = divide(rate, fps16);
	return n * 16 + divide((rate - n * fps16) * 16, fps16);
}
static u32 pattern(u32 layer) { return layer ? 1u << (layer - 1) : 1; }	/* pictures of a layer in the pattern */

static void rates(void)
{
	u32 fps = RD(0xfa20), i, sum = 0;

	if (e.codec == ENC_HEVC && fps == 0x10001)	/* Linux: the default of a control that nobody sets */
		fps = 0;
	e.fps_num = fps >> 16 && fps & 0xffff ? fps >> 16 : 30;
	e.fps_den = fps >> 16 && fps & 0xffff ? fps & 0xffff : 1;
	e.fps16 = fps >> 16 && fps & 0xffff ? divide(16 * e.fps_num, e.fps_den) : 0;
	e.rate = RD(0xfa24);
	fps = e.fps16 ? e.fps16 : 16 * 30;
	r.target = bits_for(e.rate, fps);
	r.target = r.target < 200 ? 200 : r.target;
	/* the driver's reaction coefficient: 1 tight, 2 loose */
	r.horizon = fps * (RD(0xf7a4) == 2 ? 2 : 1) / 32;
	r.horizon = r.horizon < 6 ? 6 : r.horizon;
	for (i = 0; i < LAYERS; i++)
		r.share[i] = 0;
	if (e.layers < 2)
		return;
	/* rates of the layers: only if each has one, and they are for this stream */
	for (i = 0; i < e.layers && RD(0xfd18 + 4 * i); i++)
		sum += RD(0xfd18 + 4 * i) >> 4;
	if (i == e.layers && sum <= (e.rate >> 4) + (e.rate >> 6))
		for (i = 0; i < e.layers; i++)
			r.share[i] = bits_for(RD(0xfd18 + 4 * i), divide(fps * pattern(i), 1 << (e.layers - 1)) + 1) + 1;
}

void rate_open(void)
{
	u32 i;

	zero(&r, sizeof(r));
	for (i = 0; i < LAYERS; i++)
		r.last[i] = -1;
	rates();
}
/* leave out pictures if a receiver could not store the bits: 1 what the level allows, 2 so many KB */
static void limit_room(void)
{
	u32 mode = e.options & 3;

	if (!mode)
		return;
	r.room = mode == 1 ? (s32)e.level_rate * 1000 : (s32)(RD(0xf78c) & 0xffff) * 8192;
	if (!r.room)
		r.room = r.target * 2 * r.horizon;	/* a second */
	if (r.room < 4 * r.target)
		r.room = 4 * r.target;
}
void rate_change(void)
{
	s32 old = r.target;

	rates();
	/* the level in pictures stays the same */
	r.level = r.level / 16 * (s32)divide(16 * (r.target >> 4) + 8, (old >> 4) + 1);
}

static s32 step(u32 q) { return SLOPE(lb(f->step(q))); }
/* the finest QP that gives no more than these bits, or the coarsest one */
static u32 qp_for(s32 cost, s32 bits)
{
	u32 q = e.qp_min;
	s32 want = cost - lb(bits);

	while (q < e.qp_max && step(q) < want)
		q++;
	return q;
}
/*
 * The same for an I picture, with these limits: a very coarse one stays visible for a
 * long time, so then it may have three times the bits.
 */
static u32 intra_qp(s32 cost, s32 bits)
{
	u32 q = qp_for(cost, bits), p;

	for (p = qp_for(cost, 3 * bits); p < q && f->step(p) < COARSE; p++)
		;
	return p;
}
/*
 * Temporal layers: the lower ones get finer quantisers, as more pictures depend on them.
 * All pictures of the pattern together shall have the wanted bits.
 */
static u32 layer_qp(s32 bits)
{
	static const u8 coarser[LAYERS] = { 0, 3, 5, 6, 7, 8, 9 };
	u32 q, i, n = 1u << (e.layers - 1), sum;

	for (q = e.qp_min; q < e.qp_max; q++) {
		for (i = sum = 0; i < e.layers; i++)
			sum += pattern(i) * (power(r.cost[INTER][i] - step(q) - SLOPE(coarser[i] * QP_STEP)) >> 4);
		if (sum <= n * ((u32)bits >> 4))
			break;
	}
	for (i = q; i < e.qp_max && step(i) < step(q) + SLOPE(coarser[e.layer] * QP_STEP); i++)
		;
	return i;
}

/*
 * Bits for an I picture. With the same step for all n pictures of the group and x times
 * the bits of a P picture for the I picture: n * target = i + (n - 1) * i / x.
 * The first picture gets a little more, as the others are predicted from it.
 */
static s32 intra_bits(void)
{
	s32 n = e.gop && e.gop < 300 ? e.gop : 300, x = 56;

	if (r.cost[INTER][0])
		x = power(r.cost[INTRA][0] - r.cost[INTER][0] + 4 * 256);
	x = (x < 16 ? 16 : x > 40 * 16 ? 40 * 16 : x) * 5 / 4;
	return r.target * n / (x + 16 * (n - 1)) * x;
}

u32 rate_before(void)
{
	u32 kind = e.type == PIC_I ? INTRA : INTER, q, i;
	s32 target = r.target, level = r.level, *last = &r.last[e.layer];

	r.tries = 0;
	if (!e.rate_on)
		return e.layer_qp[0] != NOT_CODED ? e.layer_qp[e.layer] : e.qp[e.type];
	if (!e.coded)
		limit_room();
	if (r.room && kind == INTER && r.level > r.room - r.target) {
		r.level -= r.target;
		return NOT_CODED;
	}
	if (kind == INTER && r.share[0]) {
		target = r.share[e.layer];
		level = r.owe[e.layer];
	}
	r.most = r.target * r.horizon * (kind == INTRA && e.coded ? P(6, 10) : P(3, 5)) / 16 - r.level;
	r.want = kind == INTRA ? intra_bits() : target - level * 16 / (r.horizon * P(0, 16));
	if (kind == INTER)
		r.want = r.want < target / 4 ? target / 4 : r.want > 2 * target ? 2 * target : r.want;
	if (r.most < 3 * target)
		r.most = 3 * target;
	if (r.most > 7 * (s32)e.stream_size)		/* the driver's buffer */
		r.most = 7 * (s32)e.stream_size;
	if (r.want > r.most)
		r.want = r.most;
	if (!r.cost[INTRA][0])				/* half a bit for a pixel at QP 26 */
		r.cost[INTRA][0] = lb(e.w * e.h / 2) + SLOPE(lb(208));
	for (i = 0; i < e.layers; i++)
		if (!r.cost[INTER][i])
			r.cost[INTER][i] = r.cost[INTRA][0] - 2 * 256;
	if (kind == INTRA)
		return intra_qp(r.cost[INTRA][0], r.want);
	q = e.layers > 1 && !r.share[0] ? layer_qp(r.want) : qp_for(r.cost[INTER][e.layer], r.want);
	/*
	 * A finer picture after a coarse one costs more than the model says, and the opposite:
	 * so go in small steps, or the sizes swing.
	 */
	if (*last >= 0) {
		s32 d = (s32)q - *last, most = d > 6 || d < -6 ? 4 : d > 3 || d < -3 ? 2 : 1;

		most += e.layers > 1;		/* the last one of this layer is longer ago */

		q = *last + (d > most ? most : d < -most ? -most : d);
	}
	return q;
}

int rate_after(int error)
{
	u32 kind = e.type == PIC_I ? INTRA : INTER, q = e.q;
	s32 cost, *old;

	if (error == ENC_FULL) {
		/* too large for the buffer of the driver, whatever the settings say */
		if (e.q >= f->coarsest)
			return LEAVE_OUT;
		e.q = e.q + f->coarsest / 8 < f->coarsest ? e.q + f->coarsest / 8 : f->coarsest;
		return AGAIN;
	}
	if (!e.rate_on || error)
		return 0;
	old = &r.cost[kind][kind == INTRA ? 0 : e.layer];
	cost = lb(e.bits) + step(e.q);
	if (r.tries < 2) {
		if ((s32)e.bits > r.most + r.most / 8)
			q = kind == INTRA ? intra_qp(cost, r.most) : qp_for(cost, r.most);
		else if (kind == INTRA && r.tries < 1 && (s32)e.bits < r.want / 2)
			q = intra_qp(cost, r.want);
		if (q != e.q) {
			r.tries++;
			e.q = q;
			return AGAIN;
		}
	}
	if (r.room && kind == INTER && r.level + (s32)e.bits - r.target > r.room) {
		r.level -= r.target;
		return LEAVE_OUT;
	}
	/* a cut: many more bits than for the pictures before, and than for the next ones */
	if (kind == INTER && cost > *old + 2 * 256) {
		r.cost[INTRA][0] = cost;
		*old = cost - 640;
	} else {
		*old += (cost - *old) * (e.layers > 1 ? 6 : P(1, 3)) / 16;
	}
	r.level += (s32)e.bits - r.target;
	if (r.level < -r.horizon * r.target / 4)
		r.level = -r.horizon * r.target / 4;
	r.owe[e.layer] += (s32)e.bits - r.share[e.layer];
	if (r.owe[e.layer] < -4 * r.share[e.layer])
		r.owe[e.layer] = -4 * r.share[e.layer];
	for (q = 0; q < LAYERS; q++)
		if (kind == INTRA)
			r.last[q] = -1;
		else if (q == e.layer)
			r.last[q] = e.q;
	return 0;
}
