// SPDX-License-Identifier: MIT
/*
 * H.264 decoding: picture order, reference lists, reference marking and the
 * order of output (ITU-T H.264 clause 8.2, annex C), and the set-up of the
 * decoder core for each picture and slice.
 */
#include "h264.h"

/* the driver's registers */
#define H_CONTEXT_ADDR		0xf014
#define H_PIXEL_FORMAT		0xf020
#define H_NUM_DPB		0xf130
#define H_NUM_MV		0xf134
#define H_STRIDE		0xf138
#define H_LUMA_ADDR		0xf160
#define H_CHROMA_ADDR		0xf260
#define H_MV_ADDR		0xf460
#define H_SCRATCH_ADDR		0xf560
#define H_CPB_ADDR		0xf5b0
#define H_CPB_SIZE		0xf5b4
#define H_AVAILABLE		0xf5bc
#define H_CPB_OFFSET		0xf5c0
#define H_PICTURE_TAG		0xf5c8
#define H_DATA_SIZE		0xf5d0

static struct pic pics[MAX_PICS], *cur;
static struct pic *half;		/* the first field of it is there */
static struct slice sl;
static const struct sps *asps;		/* the active one */
static u32 n_bufs, n_mvs, stride[2], scratch, luma[MAX_BUFS], chroma[MAX_BUFS], mvs[MAX_BUFS];
static u32 configured, w_mb, h_mb, order;
static s32 prev_poc_msb, prev_poc_lsb, prev_frame_num, prev_offset, prev_ref_frame_num;
static u32 prev_mmco5;
static struct ref list[2][33];
static struct pic *store[32];		/* reference pictures by their number for the core */
static u32 next_id;

static u32 udiv(u32 a, u32 b)		/* the processor has no division */
{
	u32 q = 0, i = 0;

	if (!b)
		return 0;
	while (b < 0x80000000 && b << 1 <= a) {
		b <<= 1;
		i++;
	}
	for (;; b >>= 1) {
		q <<= 1;
		if (a >= b) {
			a -= b;
			q |= 1;
		}
		if (!i--)
			return q;
	}
}

static s32 sdiv(s32 a, s32 b)
{
	u32 q = udiv(a < 0 ? -a : a, b < 0 ? -b : b);

	return (a < 0) != (b < 0) ? -(s32)q : (s32)q;
}

static s32 min(s32 a, s32 b) { return a < b ? a : b; }
static s32 max(s32 a, s32 b) { return a > b ? a : b; }
static s32 clip(s32 lo, s32 hi, s32 v) { return max(lo, min(hi, v)); }

/* order count of a picture, or of a field of it */
static s32 poc_of(const struct pic *p, u32 fields)
{
	fields &= p->fields;
	return fields == TOP ? p->poc[0] : fields == BOTTOM ? p->poc[1] : min(p->poc[0], p->poc[1]);
}

/* ---- 8.2.1 picture order count ---- */

static void order_count(const struct sps *q, const struct slice *s, s32 poc[2])
{
	s32 num = s->frame_num, off, i;

	if (q->poc_type == 0) {
		s32 lsb = s->poc_lsb, size = 1 << q->log2_poc_lsb, msb;

		if (s->idr)
			prev_poc_msb = prev_poc_lsb = 0;
		msb = prev_poc_msb;
		if (lsb < prev_poc_lsb && prev_poc_lsb - lsb >= size / 2)
			msb += size;
		else if (lsb > prev_poc_lsb && lsb - prev_poc_lsb > size / 2)
			msb -= size;
		poc[0] = poc[1] = msb + lsb;
		if (s->structure == FRAME)
			poc[1] += s->delta_bottom;
		if (s->ref_idc) {
			prev_poc_msb = msb;
			prev_poc_lsb = lsb;
		}
		return;
	}
	if (s->idr)
		off = 0;
	else if (prev_mmco5)
		off = num < 0 ? 1 << q->log2_frame_num : 0;
	else
		off = prev_offset + (prev_frame_num > num ? 1 << q->log2_frame_num : 0);
	prev_offset = off;
	if (q->poc_type == 1) {
		s32 abs = q->poc_cycle ? off + num : 0, expect = 0, cycle = 0;

		if (!s->ref_idc && abs > 0)
			abs--;
		for (i = 0; i < q->poc_cycle; i++)
			cycle += q->poc_ref[i];
		if (abs > 0) {
			u32 n = udiv(abs - 1, q->poc_cycle), in = abs - 1 - n * q->poc_cycle;

			expect = n * cycle;
			for (i = 0; i <= (s32)in; i++)
				expect += q->poc_ref[i];
		}
		if (!s->ref_idc)
			expect += q->poc_non_ref;
		poc[0] = expect + s->delta_poc[0];
		poc[1] = s->structure == FRAME ? poc[0] + q->poc_bottom + s->delta_poc[1] :
						 expect + q->poc_bottom + s->delta_poc[0];
	} else {
		poc[0] = poc[1] = s->idr ? 0 : 2 * (off + num) - !s->ref_idc;
	}
}

/* ---- pictures and buffers ---- */

static int refd(const struct pic *p) { return p->used && (p->shrt | p->lng); }

static void release(void)
{
	u32 i;

	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && &pics[i] != cur && &pics[i] != half && !pics[i].show && !refd(&pics[i]))
			pics[i].used = 0;
}

static struct pic *new_pic(void)
{
	u32 i;

	release();
	for (i = 0; i < MAX_PICS; i++)
		if (!pics[i].used) {
			zero(&pics[i], sizeof(pics[i]));
			pics[i].used = 1;
			pics[i].id = ++next_id;
			pics[i].buf = pics[i].mv = pics[i].slot = 0xff;
			return &pics[i];
		}
	return 0;
}

static int free_buf(void)
{
	u32 busy = ~RD(H_AVAILABLE), i;

	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && pics[i].buf != 0xff)
			busy |= 1u << pics[i].buf;
	for (i = 0; i < n_bufs; i++)
		if (!(busy >> i & 1))
			return i;
	return -1;
}

/*
 * A reference picture keeps one number for the core as long as it is one: the
 * core writes the numbers into the motion vector buffer, for temporal direct
 * prediction later on.
 */
static u32 free_slot(void)
{
	u32 busy = 0, i;

	for (i = 0; i < MAX_PICS; i++)
		if (refd(&pics[i]) && &pics[i] != cur && pics[i].slot != 0xff)
			busy |= 1u << pics[i].slot;
	for (i = 0; i < 31 && busy >> i & 1; i++)
		;
	return i;
}

/* 8.2.5.3: the oldest short-term picture goes when there are too many */
static void slide(struct pic *except)
{
	struct pic *old = 0;
	u32 i, n = 0;

	for (i = 0; i < MAX_PICS; i++) {
		struct pic *p = &pics[i];

		if (!refd(p) || p == except)
			continue;
		n++;
		if (p->shrt && (!old || p->wrap < old->wrap))
			old = p;
	}
	if ((s32)n >= max(asps->num_refs, 1) && old)
		old->shrt = old->lng = 0;
}

static void wraps(s32 num)
{
	u32 i;

	for (i = 0; i < MAX_PICS; i++)
		pics[i].wrap = pics[i].frame_num - (pics[i].frame_num > num ? 1 << asps->log2_frame_num : 0);
}

static struct pic *find_pic(u32 lt, s32 num)
{
	u32 i;

	for (i = 0; i < MAX_PICS; i++) {
		struct pic *p = &pics[i];

		if (p->used && (lt ? p->lng && p->lt_idx == num : p->shrt && p->wrap == num))
			return p;
	}
	return 0;
}

/* a picture number is a frame's, or with fields twice that plus the parity */
static struct pic *by_num(const struct slice *s, u32 lt, s32 num, u32 *fields)
{
	*fields = FRAME;
	if (s->structure != FRAME) {
		*fields = num & 1 ? s->structure : FRAME - s->structure;
		num >>= 1;
	}
	return find_pic(lt, num);
}

static void no_long(u32 idx, const struct pic *but)
{
	u32 i;

	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && pics[i].lng && pics[i].lt_idx == idx && &pics[i] != but)
			pics[i].lng = 0;
}

/* 8.2.5 */
static void mark(struct slice *s)
{
	u32 i, j, f = s->structure, fields;

	prev_mmco5 = 0;
	if (!s->ref_idc)
		return;
	if (s->idr) {
		for (i = 0; i < MAX_PICS; i++)
			if (&pics[i] != cur)
				pics[i].shrt = pics[i].lng = 0;
		if (s->long_idr) {
			cur->lng |= f;
			cur->lt_idx = 0;
		} else {
			cur->shrt |= f;
		}
		return;
	}
	if (!s->adaptive) {
		if (!(cur->shrt & ~f))		/* not for the second field of a frame */
			slide(cur);
		cur->shrt |= f;
		return;
	}
	for (i = 0; i < s->mark_n; i++) {
		s32 num = f == FRAME ? s->frame_num : 2 * s->frame_num + 1;
		struct pic *p;

		switch (s->mark[i].op) {
		case 1:
			p = by_num(s, 0, num - (s32)(s->mark[i].a + 1), &fields);
			if (p)
				p->shrt &= ~fields;
			break;
		case 2:
			p = by_num(s, 1, s->mark[i].a, &fields);
			if (p)
				p->lng &= ~fields;
			break;
		case 3:
			p = by_num(s, 0, num - (s32)(s->mark[i].a + 1), &fields);
			if (!p)
				break;
			no_long(s->mark[i].b, p);
			p->shrt &= ~fields;
			p->lng |= fields;
			p->lt_idx = s->mark[i].b;
			break;
		case 4:
			for (j = 0; j < MAX_PICS; j++)
				if (pics[j].lng && pics[j].lt_idx >= s->mark[i].a)
					pics[j].lng = 0;
			break;
		case 5:
			for (j = 0; j < MAX_PICS; j++)
				if (&pics[j] != cur)
					pics[j].shrt = pics[j].lng = 0;
			prev_mmco5 = 1;
			break;
		case 6:
			no_long(s->mark[i].a, cur);
			cur->lng |= f;
			cur->lt_idx = s->mark[i].a;
			break;
		}
	}
	if (!(cur->lng & f))
		cur->shrt |= f;
	if (prev_mmco5) {
		s32 t = poc_of(cur, FRAME);

		cur->poc[0] -= t;
		cur->poc[1] -= t;
		cur->frame_num = cur->wrap = 0;
		cur->order = ++order;
	}
}

/* 8.2.5.2: frame numbers that were left out on purpose, or lost */
static void gaps(const struct slice *s)
{
	s32 num, size = 1 << asps->log2_frame_num, n = 0;
	struct slice f;

	if (s->idr || (s32)s->frame_num == prev_ref_frame_num)
		return;
	for (num = (prev_ref_frame_num + 1) & (size - 1); num != (s32)s->frame_num && n < 64;
	     num = (num + 1) & (size - 1), n++) {
		struct pic *p;

		wraps(num);
		slide(0);
		p = new_pic();
		if (!p)
			return;
		zero(&f, sizeof(f));
		f.frame_num = num;
		f.ref_idc = 1;
		f.structure = FRAME;
		p->frame_num = p->wrap = num;
		p->fields = p->shrt = FRAME;
		p->missing = 1;
		p->order = order;
		if (asps->poc_type)
			order_count(asps, &f, p->poc);
		prev_frame_num = prev_ref_frame_num = num;
		prev_mmco5 = 0;
	}
}

/* ---- 8.2.4 reference lists ---- */

static void sort(struct ref *r, u32 n, s32 (*key)(const struct pic *), int down)
{
	u32 i, j;

	for (i = 1; i < n; i++)
		for (j = i; j; j--) {
			s32 a = key(r[j - 1].p), b = key(r[j].p);
			struct ref t;

			if (down ? a >= b : a <= b)
				break;
			t = r[j];
			r[j] = r[j - 1];
			r[j - 1] = t;
		}
}

static s32 k_wrap(const struct pic *p) { return p->wrap; }
static s32 k_long(const struct pic *p) { return p->lt_idx; }
/* for a field, frames count of which only one field is a reference or decoded so far */
static s32 k_poc(const struct pic *p) { return poc_of(p, FRAME); }

static u32 collect(struct ref *r, u32 lt, int side, s32 poc, u32 fields)
{
	u32 i, n = 0;

	for (i = 0; i < MAX_PICS; i++) {
		struct pic *p = &pics[i];
		u32 f = lt ? p->lng : p->shrt;

		if (!p->used || (fields ? !f : f != FRAME || p == cur))
			continue;
		if (side && !(side < 0 ? k_poc(p) <= poc : k_poc(p) > poc))
			continue;
		r[n].p = p;
		r[n++].fields = f;
	}
	return n;
}

/* 8.2.4.2.5: fields alternate in parity, starting with the current one */
static u32 alternate(struct ref *out, const struct ref *in, u32 n, u32 parity)
{
	u32 at[2] = { 0, 0 }, k = 0, o = 0, want[2] = { parity, FRAME - parity };

	for (;;) {
		while (at[k] < n && !(in[at[k]].fields & want[k]))
			at[k]++;
		if (at[k] >= n)
			break;
		out[o].p = in[at[k]++].p;
		out[o++].fields = want[k];
		k ^= 1;
	}
	for (k ^= 1; at[k] < n; at[k]++)
		if (in[at[k]].fields & want[k]) {
			out[o].p = in[at[k]].p;
			out[o++].fields = want[k];
		}
	return o;
}

static u32 joined(struct ref *l, const struct slice *s, struct ref *sh, u32 n, struct ref *lo, u32 m)
{
	u32 i;

	if (s->structure == FRAME) {
		for (i = 0; i < n; i++)
			l[i] = sh[i];
		for (i = 0; i < m; i++)
			l[n + i] = lo[i];
		return n + m;
	}
	n = alternate(l, sh, n, s->structure);
	return n + alternate(l + n, lo, m, s->structure);
}

static void init_lists(const struct slice *s)
{
	static struct ref a[MAX_PICS], b[MAX_PICS], lo[MAX_PICS], full[2 * MAX_PICS];
	u32 fields = s->structure != FRAME, m, n, i, l, k, cnt[2] = { 0, 0 };
	s32 poc = fields ? cur->poc[s->structure == BOTTOM] : poc_of(cur, FRAME);

	for (l = 0; l < 2; l++)
		for (i = 0; i < 33; i++)
			list[l][i].p = 0;
	if (s->type == 2)
		return;
	m = collect(lo, 1, 0, 0, fields);
	sort(lo, m, k_long, 0);
	for (l = 0; l < (s->type == 1 ? 2u : 1u); l++) {
		if (s->type == 0) {
			n = collect(a, 0, 0, 0, fields);
			sort(a, n, k_wrap, 1);
		} else {
			n = collect(a, 0, l ? 1 : -1, poc, fields);
			sort(a, n, k_poc, !l);
			k = collect(b, 0, l ? -1 : 1, poc, fields);
			sort(b, k, k_poc, l);
			for (i = 0; i < k; i++)
				a[n + i] = b[i];
			n += k;
		}
		cnt[l] = joined(full, s, a, n, lo, m);
		for (i = 0; i < 32 && i < cnt[l]; i++)
			list[l][i] = full[i];
	}
	if (s->type == 1 && cnt[1] > 1 && cnt[0] == cnt[1]) {
		for (i = 0; i < 32 && i < cnt[1]; i++)
			if (list[0][i].p != list[1][i].p || list[0][i].fields != list[1][i].fields)
				break;
		if (i == cnt[1] || i == 32) {
			struct ref t = list[1][0];

			list[1][0] = list[1][1];
			list[1][1] = t;
		}
	}
	for (l = 0; l < 2; l++)
		for (i = s->nref[l]; i < 33; i++)
			list[l][i].p = 0;
}

/* 8.2.4.3 */
static void modify_lists(const struct slice *s)
{
	s32 size = (s->structure == FRAME ? 1 : 2) << asps->log2_frame_num;
	s32 num = s->structure == FRAME ? s->frame_num : 2 * s->frame_num + 1;
	u32 l, i, j, k, to;

	for (l = 0; l < 2; l++) {
		s32 pred = num;

		for (i = to = 0; i < s->mod_n[l] && to < s->nref[l]; i++) {
			u32 op = s->mod[l][i].op, fields;
			struct pic *p;

			if (op < 2) {
				pred += op ? (s32)(s->mod[l][i].v + 1) : -(s32)(s->mod[l][i].v + 1);
				pred &= size - 1;
				p = by_num(s, 0, pred > num ? pred - size : pred, &fields);
			} else {
				p = by_num(s, 1, s->mod[l][i].v, &fields);
			}
			if (!p)
				continue;
			for (j = s->nref[l]; j > to; j--)
				list[l][j] = list[l][j - 1];
			list[l][to].p = p;
			list[l][to++].fields = fields;
			for (j = k = to; j <= s->nref[l]; j++)
				if (list[l][j].p != p || list[l][j].fields != fields)
					list[l][k++] = list[l][j];
		}
		list[l][s->nref[l]].p = 0;
	}
	/* something to predict from in every place, whatever got lost */
	for (l = 0; l < 2; l++)
		for (i = 0; i < s->nref[l]; i++)
			if (!list[l][i].p || list[l][i].p->buf == 0xff) {
				struct pic *p = 0;

				for (j = 0; j < MAX_PICS; j++)
					if (pics[j].used && pics[j].buf != 0xff && &pics[j] != cur &&
					    (!p || pics[j].order > p->order ||
					     (pics[j].order == p->order && k_poc(&pics[j]) > k_poc(p))))
						p = &pics[j];
				list[l][i].p = p ? p : cur;
				list[l][i].fields = s->structure;
			}
}

/* ---- the decoder core ---- */

/* the same three values start the registers of every block */
static void block_size(u32 block, u32 profile, const struct slice *s)
{
	WR(block, 0);
	WR(block + 0x04, 0);
	WR(block + 0x08, profile);
	WR(block + 0x0c, w_mb);
	WR(block + 0x10, h_mb >> (s->structure != FRAME));
}

/* small pictures leave a part of the line memories off */
static void line_memory(void)
{
	static const u16 off[] = { 0x20fc, 0x52cc, 0x5acc, 0x80fc, 0xb088, 0x6074 };
	u32 small = w_mb * h_mb <= 1620, i;

	for (i = 0; i < 6; i++)
		WR(off[i], small);
	WR(0xb084, !small);
}

/* scaling lists: 8x8 intra, 8x8 inter, then six of 4x4 (Y intra, Y inter, Cb and Cr intra, Cb and Cr inter), in rows. They are transmitted in zigzag
 * order, for field pictures too */
static const struct pps *lists;

static void scaling(const struct pps *p)
{
	static const u8 zz4[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
	static const u8 zz8[64] = {
		0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
		35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
	};
	static const u8 order[6] = { 0, 3, 1, 2, 4, 5 };
	u32 on = asps->scaling || p->scaling, i, j;

	if (lists == p)
		return;
	lists = p;
	WR(0x8024, on);
	if (!on)
		return;
	for (i = 0; i < 2; i++)
		for (j = 0; j < 64; j++)
			WR(0x8100 + 0x100 * i + 4 * zz8[j], p->list8[i][j]);
	for (i = 0; i < 6; i++)
		for (j = 0; j < 16; j++)
			WR(0x8300 + 0x40 * i + 4 * zz4[j], p->list4[order[i]][j]);
}

static u32 begun;			/* the core has started with this picture */
static void start_picture(const struct slice *s)
{
	const struct pps *p = &pps[s->pps];
	const struct sps *q = asps;
	u32 profile = q->profile == 66 ? 0 : q->profile >= 100 ? 2 : 1;
	u32 mbaff = q->mbaff && s->structure == FRAME, i, qp;
	u32 field = s->structure != FRAME, bottom = s->structure == BOTTOM;

	block_size(0x1000, profile, s);
	WR(0x1018, field);
	WR(0x101c, bottom);
	WR(0x1020, mbaff);
	WR(0x10e0, 0);

	block_size(0x2000, profile, s);
	WR(0x2018, field);
	WR(0x201c, bottom);
	WR(0x2020, scratch);			/* row above, 128 bytes per macroblock */
	WR(0x2024, 0);
	WR(0x2028, mvs[cur->mv]);		/* motion vectors of this picture, for B pictures */
	WR(0x2030, 0);
	WR(0x2100, mbaff);
	WR(0x2104, s->ref_idc != 0);
	WR(0x2108, p->cabac);
	WR(0x211c, q->chroma_format);
	WR(0x2120, p->t8x8);
	WR(0x2124, p->constrained);
	WR(0x2134, q->direct8);
	WR(0x2138, q->frame_only);
	WR(0x2148, n_bufs > 16);
	WR(0x2180, 0);

	lists = 0;
	begun = 0;
	scaling(p);
	block_size(0x8000, profile, s);
	WR(0x8018, field);
	qp = (p->cr_qp & 31) << 5 | (p->cb_qp & 31);
	WR(0x8028, qp);

	WR(0xb000, 0);
	WR(0xb004, 0);
	WR(0xb00c, w_mb);
	WR(0xb014, mbaff);
	WR(0xb018, q->chroma_format);
	WR(0xb01c, scratch + 0x80 * w_mb + 0x80);
	WR(0xb020, 0);
	WR(0xb024, p->constrained);
	WR(0xb038, 0);
	WR(0xb0a0, 16 * w_mb);
	WR(0xb0a4, 16 * h_mb >> field);
	WR(0xb0a8, h_mb >> field);

	block_size(0x9000, profile, s);
	WR(0x9018, field);
	WR(0x901c, bottom);
	WR(0x9030, 16 * w_mb);
	WR(0x9034, 16 * h_mb >> field);
	WR(0x9080, mbaff);
	WR(0x9084, q->chroma_format);
	WR(0x9050, 0xffffffff);
	WR(0x9054, 0);
	WR(0x9058, n_mvs > 1 ? cur->slot : 0);

	WR(0xa000, 0);
	WR(0xa00c, 0);
	WR(0xa084, stride[0]);
	WR(0xa088, stride[1]);
	WR(0xa08c, 0);

	block_size(0x6000, profile, s);
	WR(0x601c, field);
	WR(0x6020, bottom);
	WR(0x6028, 0);
	WR(0x602c, stride[0]);
	WR(0x6030, stride[1]);
	WR(0x6034, 0);
	WR(0x6038, luma[cur->buf]);
	WR(0x603c, chroma[cur->buf]);
	WR(0x6040, 0);
	WR(0x6050, scratch + 0xc0 * w_mb + 0x80);
	WR(0x6054, 0);
	WR(0x6044, 1);
	WR(0x6048, RD(H_PIXEL_FORMAT) & 1);
	WR(0x605c, 0);
	WR(0x6090, mbaff);
	WR(0x6094, qp);
	WR(0x6098, q->chroma_format);

	/* the references by their number; unused places show the current picture */
	for (i = 0; i < 32; i++)
		store[i] = 0;
	for (i = 0; i < MAX_PICS; i++)
		if (refd(&pics[i]) && &pics[i] != cur && pics[i].buf != 0xff && pics[i].slot < 32)
			store[pics[i].slot] = &pics[i];
	for (i = 0; i < 32; i++) {
		u32 b = store[i] ? store[i]->buf : cur->buf;

		WR(0xa100 + 4 * i, luma[b]);
		WR(0xa180 + 4 * i, chroma[b]);
		WR(0xa200 + 4 * i, 0);
		if (store[i])
			cur->store[i] = store[i]->id;
		else if (i == cur->slot)
			cur->store[i] = cur->id;	/* for the second field */
	}
}

/* 8.4.2.3.1: 256 times the position between two references */
static s32 dist_scale(s32 now, s32 p0, s32 p1)
{
	s32 tb = clip(-128, 127, now - p0), td = clip(-128, 127, p1 - p0);

	if (!td)
		return 256;
	return clip(-1024, 1023, (tb * sdiv(16384 + (td < 0 ? -td : td) / 2, td) + 32) >> 6);
}

static u32 mbaff(const struct slice *s) { return asps->mbaff && s->structure == FRAME; }

/*
 * Order count of a reference. With "parity" for the field macroblocks of a
 * frame: their references are the fields of the frames in the list, the one
 * of the same parity first.
 */
static s32 ref_poc(u32 l, u32 i, u32 parity)
{
	const struct ref *r = &list[l][parity ? i >> 1 : i];

	return poc_of(r->p, !parity ? r->fields : i & 1 ? FRAME - parity : parity);
}

static u32 dist(s32 a, s32 b) { return a > b ? a - b : b - a; }

/* 8.4.1.2.1: the field of the co-located picture that is nearer: 0 top, 1 bottom */
static u32 col_bottom(s32 now)
{
	const struct pic *p = list[1][0].p;

	return dist(p->poc[0], now) >= dist(p->poc[1], now);
}

static u32 direct_scale(u32 i, u32 parity, s32 now)
{
	if (list[0][parity ? i >> 1 : i].p->lng)
		return 256;
	return dist_scale(now, ref_poc(0, i, parity), ref_poc(1, 0, parity)) & 0xfff;
}

/* 8.4.1.2.3: temporal direct prediction */
static void direct(const struct slice *s, s32 now)
{
	const struct pic *col = list[1][0].p;
	u32 i, k;

	/* references of the co-located picture, as numbered when it was decoded, in our list */
	for (k = 0; k < 34; k++) {
		u32 field = s->structure != FRAME, id = k >> field < 32 ? col->store[k >> field] : 0;

		for (i = 0; i < s->nref[0]; i++)
			if (id && list[0][i].p->id == id && (!field || list[0][i].fields == (k & 1 ? BOTTOM : TOP)))
				break;
		WR(0x2300 + 4 * k, i < s->nref[0] ? i : 0);
	}
	if (!mbaff(s)) {
		for (i = 0; i < s->nref[0]; i++)
			WR(0x2400 + 4 * i, direct_scale(i, 0, now));
		return;
	}
	for (i = 0; i < s->nref[0]; i++)
		WR(0x2500 + 4 * i, direct_scale(i, 0, now));
	for (i = 0; i < 2u * s->nref[0]; i++) {
		WR(0x2400 + 4 * i, direct_scale(i, TOP, cur->poc[0]));
		WR(0x2480 + 4 * i, direct_scale(i, BOTTOM, cur->poc[1]));
	}
}

/* 8.4.2.3.1: weights from the distances. The core wants 32 minus the second one, 4 in a register */
static void implicit(const struct slice *s, u32 reg, s32 now, u32 parity)
{
	u32 n0 = s->nref[0] << (parity != 0), n1 = s->nref[1] << (parity != 0), i, j, k;

	for (j = 0; j < n1; j++)
		for (i = 0; i < n0; i += 4) {
			u32 v = 0;

			for (k = i; k < i + 4 && k < n0; k++) {
				const struct pic *a = list[0][parity ? k >> 1 : k].p;
				const struct pic *b = list[1][parity ? j >> 1 : j].p;
				s32 p0 = ref_poc(0, k, parity), p1 = ref_poc(1, j, parity);
				s32 d = dist_scale(now, p0, p1) >> 2;

				if (a->lng || b->lng || p0 == p1 || d < -64 || d > 128)
					d = 32;
				v |= (u32)((32 - d) & 0xff) << 8 * (k & 3);
			}
			WR(reg + 0x20 * j + i, v);
		}
}

static void start_slice(const struct slice *s)
{
	static const u16 types[] = { 0x1014, 0x2014 }, more[] = { 0x8014, 0xb010, 0x9014, 0x6014, 0x2114 };
	const struct pps *p = &pps[s->pps];
	u32 type = s->type == 2 ? 0 : s->type + 1, i, l, wp;
	s32 now = poc_of(cur, s->structure);

	if (p != lists) {			/* another picture parameter set than the slice before */
		WR(0x2108, p->cabac);
		WR(0x2120, p->t8x8);
		WR(0x2124, p->constrained);
		WR(0xb024, p->constrained);
		WR(0x8028, (p->cr_qp & 31) << 5 | (p->cb_qp & 31));
		scaling(p);
	}
	for (i = 0; i < 2; i++)
		WR(types[i], type);
	WR(0x2050, s->type == 2);
	WR(0x2034, s->qp);
	for (i = 0; i < 5; i++)
		WR(more[i], type);
	WR(0x210c, s->cabac_init);
	WR(0x2130, s->direct_spatial);
	WR(0x2128, s->nref[0] - 1);
	WR(0x212c, s->nref[1] - 1);
	WR(0x202c, s->type == 1 && list[1][0].p->mv != 0xff ? mvs[list[1][0].p->mv] : 0);
	WR(0x213c, s->type == 1 && list[1][0].p->paired);	/* the co-located picture is two fields */
	WR(0x2140, s->type == 1 && col_bottom(now));
	WR(0x2144, s->type == 1 && list[1][0].p->lng);		/* 8.4.1.2.2: it never counts as still */
	for (l = 0; l < 2; l++)
		for (i = 0; i < s->nref[l]; i++)
			WR(0x2200 + 0x80 * l + 4 * i, (list[l][i].p->slot & 31) | (list[l][i].fields == BOTTOM) << 5);
	if (s->type == 1)
		direct(s, now);
	WR(0x2150, s->deblock);
	WR(0x2154, 2 * s->alpha);
	WR(0x2158, 2 * s->beta);

	wp = s->type == 0 ? p->weighted : s->type == 1 ? p->bipred : 0;
	WR(0x908c, wp);
	if (wp == 1) {
		WR(0x9090, s->wlog2[0]);
		WR(0x9094, s->wlog2[1]);
		WR(0x90a0, 0);
		WR(0x90a4, 0);
		WR(0x90a8, 0);
		WR(0x90ac, 0);
		for (l = 0; l < 2; l++)
			for (i = 0; i < s->nref[0]; i++) {
				const struct weight *w = s->w[l][i];
				u32 none = 1 << s->wlog2[0], nonec = 0x10001 << s->wlog2[1];

				WR(0x9100 + 0x100 * l + 4 * i, i < s->nref[l] ? (w[0].w & 0xff) | (w[0].o & 0xff) << 8 : none);
				WR(0x9180 + 0x100 * l + 4 * i,
				   i < s->nref[l] ? (w[1].w & 0xff) | (w[1].o & 0xff) << 8 |
						    (w[2].w & 0xff) << 16 | (u32)(w[2].o & 0xff) << 24 : nonec);
			}
	} else if (wp == 2) {
		WR(0x9090, 5);
		WR(0x9094, 5);
		implicit(s, 0x9100, now, 0);
		if (mbaff(s)) {
			implicit(s, 0x9200, cur->poc[0], TOP);
			implicit(s, 0x9600, cur->poc[1], BOTTOM);
		}
	}
	WR(0x1024, s->first_mb - udiv(s->first_mb, w_mb) * w_mb);
	WR(0x1028, udiv(s->first_mb, w_mb) << mbaff(s));	/* pairs of macroblocks */
	if (!begun)
		WR(0x102c, 1);			/* a new picture */
	begun = 1;
	WR(0x2040, 0);
	WR(0x204c, 0);
}

/* ---- pictures ---- */

static u32 dpb_frames(const struct sps *q)
{
	/* table A-1, MaxDpbMbs */
	static const struct { u8 level; u32 mbs; } t[] = {
		{ 10, 396 }, { 11, 900 }, { 12, 2376 }, { 13, 2376 }, { 20, 2376 }, { 21, 4752 }, { 22, 8100 },
		{ 30, 8100 }, { 31, 18000 }, { 32, 20480 }, { 40, 32768 }, { 41, 32768 }, { 42, 34816 },
		{ 50, 110400 }, { 51, 184320 }, { 52, 184320 }, { 255, 696320 },
	};
	u32 i = 0;

	while (t[i].level < q->level)
		i++;
	return max(1, max(q->num_refs, min(16, udiv(t[i].mbs, q->mb_w * q->mb_h))));
}

static u32 max_buffering(const struct sps *q)
{
	return q->has_reorder ? max(max(q->buffering, q->num_refs), 1) : dpb_frames(q);
}

static u32 reorder_depth(const struct sps *q)
{
	if (q->has_reorder)
		return q->reorder;
	if (q->poc_type == 2)
		return 0;
	return dpb_frames(q);
}

/*
 * C.4: the pictures leave in the order of their count. One goes when more wait
 * than the stream reorders, when the buffer of the standard is full, or when a
 * new sequence has started. "all": at the end of the stream.
 */
static struct pic *next_output(int all)
{
	struct pic *first = 0;
	u32 i, wait = 0, full = 0;

	for (i = 0; i < MAX_PICS; i++) {
		struct pic *p = &pics[i];

		if (!p->used || p == cur)
			continue;
		full += p->show || refd(p);
		if (!p->show)
			continue;
		wait++;
		if (!first || p->order < first->order || (p->order == first->order && k_poc(p) < k_poc(first)))
			first = p;
	}
	if (!first || all || first->order != order)
		return first;
	return wait > reorder_depth(asps) || full > max_buffering(asps) ? first : 0;
}

/* the other field of a picture will not come any more */
static void lone_field(void)
{
	if (!half)
		return;
	half->poc[half->fields == TOP] = half->poc[half->fields == BOTTOM];
	half->show = 1;
	half = 0;
}

/* what the driver has to bring */
static u32 buffers(const struct sps *q) { return min(MAX_BUFS, max(q->num_refs, reorder_depth(q)) + 2); }
/* Baseline has no B slices, and these are for the direct mode only */
static u32 vectors(const struct sps *q) { return q->profile == 66 ? 1 : min(16, max(q->num_refs, 1)) + 1; }

/* 0, or NEW_SIZE: other buffers are needed first */
enum { NEW_SIZE = 2, NEW_SIZE_SMALLER = 3 };
static int begin(struct slice *s)
{
	const struct sps *q = &sps[pps[s->pps].sps];
	s32 poc[2];
	int b;

	if (q->mb_w != w_mb || q->mb_h != h_mb || (s->idr && buffers(q) > n_bufs) || (s->idr && vectors(q) > n_mvs)) {
		if (!s->idr)
			return -1;
		lone_field();
		for (b = 0; s->no_output && b < MAX_PICS; b++)
			pics[b].show = 0;
		return q->mb_w * q->mb_h < w_mb * h_mb ? NEW_SIZE_SMALLER : NEW_SIZE;
	}
	asps = q;
	if (half && s->structure == FRAME - half->fields && (s32)s->frame_num == half->frame_num &&
	    !s->ref_idc == !half->ref && (!s->idr || half->idr)) {
		cur = half;
		half = 0;
		wraps(s->frame_num);
		order_count(q, s, poc);
		cur->poc[s->structure == BOTTOM] = poc[s->structure == BOTTOM];
		cur->fields = FRAME;
		if (s->type != 2)
			cur->type = s->type;
		core_clear(CORE_H264, 0);
		line_memory();
		start_picture(s);
		return 0;
	}
	lone_field();
	if (s->idr) {
		order++;
		prev_ref_frame_num = 0;
	}
	gaps(s);
	b = free_buf();
	if (b < 0)
		return -1;
	cur = new_pic();
	if (!cur)
		return -1;
	cur->buf = b;
	wraps(s->frame_num);
	order_count(q, s, poc);
	cur->poc[0] = poc[0];
	cur->poc[1] = poc[1];
	cur->frame_num = cur->wrap = s->frame_num;
	cur->fields = s->structure;
	cur->order = order;
	cur->type = s->type;
	cur->paired = s->structure != FRAME;
	cur->ref = s->ref_idc != 0;
	cur->idr = s->idr;
	cur->crop[0] = q->crop[1] << 16 | q->crop[0];
	cur->crop[1] = q->crop[3] << 16 | q->crop[2];
	cur->slot = free_slot();
	cur->mv = cur->slot < n_mvs ? cur->slot : 0;
	core_clear(CORE_H264, 0);
	line_memory();
	start_picture(s);
	return 0;
}


/*
 * Macroblocks (pairs with MBAFF) that no slice brought, as data got lost: the core copies
 * them from a reference. "start": where the header of the next slice is, to read it again,
 * since the core moves the stream; ~0 for none.
 */
#define NEXT_BLOCK	0x10b4		/* row << 16 | column */
#define RUN_SKIPPED	0x204c
static u32 expect;			/* the macroblock that has to come next */
static u32 units(const struct slice *s) { return w_mb * h_mb >> (s->structure != FRAME || mbaff(s)); }
static void fill(const struct slice *s, u32 to, u32 start)
{
	static const u16 types[] = { 0x1014, 0x2014, 0x2114, 0x6014, 0x8014, 0x9014, 0xb010 };
	static struct slice again;
	const struct pic *p = 0;
	u32 i, row = udiv(expect, w_mb);
	int nal;

	for (i = 0; i < 32; i++)		/* the newest one */
		if (store[i] && (!p || store[i]->id > p->id))
			p = store[i];
	if (p && expect < to) {
		for (i = 0; i < sizeof(types) / 2; i++)
			WR(types[i], 1);
		WR(0x2050, 0);
		WR(0x2128, 0);
		WR(0x2200, (p->slot & 31) | (s->structure == BOTTOM) << 5);
		WR(0x908c, 0);
		WR(0x2150, 1);			/* no deblocking */
		WR(0x1024, expect - row * w_mb);
		WR(0x1028, row << mbaff(s));
		WR(0x2040, 0);
		WR(RUN_SKIPPED, (to - expect) << mbaff(s));
		if (!begun)
			WR(0x102c, 1);
		begun = 1;
		core_run(0);
		WR(RUN_SKIPPED, 0);
		if (start != ~0u) {
			stream_seek(start);
			nal = stream_next_nal();
			if (nal >= 0)
				parse_slice(&again, nal);
		}
	}
	expect = to;
}

static void end(struct slice *s)
{
	mark(s);
	prev_frame_num = prev_mmco5 ? 0 : s->frame_num;
	if (s->ref_idc)
		prev_ref_frame_num = prev_frame_num;
	if (prev_mmco5) {
		prev_poc_msb = 0;
		prev_poc_lsb = s->structure == BOTTOM ? 0 : cur->poc[0];
		prev_offset = 0;
	}
	if (cur->fields == FRAME)
		cur->show = 1;
	else
		half = cur;
	cur = 0;
}

static void show(struct pic *p, u32 decoded)
{
	WR(0xf600, 16 * w_mb);
	WR(0xf604, 16 * h_mb);
	if (p) {
		WR(0xf61c, p->crop[0]);
		WR(0xf620, p->crop[1]);
		WR(0xf60c, luma[p->buf]);
		WR(0xf610, chroma[p->buf]);
		WR(0xf618, p->type == 2 ? 1 : p->type == 0 ? 2 : 3);
		p->show = 0;
	}
	WR(0xf608, p ? (decoded ? 1 : 2) : decoded ? 0 : 3);
}

int h264_open(void *memory)
{
	sps = memory;
	pps = (struct pps *)(sps + 32);
	zero(memory, 32 * sizeof(*sps) + 256 * sizeof(*pps));
	configured = 0;
	h264_flush();
	return 0;
}

void h264_close(void)
{
	configured = 0;
}

void h264_flush(void)
{
	zero(pics, sizeof(pics));
	cur = half = 0;
	asps = 0;
	order = 0;
	prev_ref_frame_num = prev_frame_num = prev_offset = prev_poc_msb = prev_poc_lsb = 0;
	prev_mmco5 = 0;
}

static void open_input(void)
{
	u32 a = RD(H_CPB_ADDR), off = RD(H_CPB_OFFSET);

	stream_open(a + off, a + RD(H_CPB_SIZE), RD(H_DATA_SIZE));
}

/* command 3: read the parameter sets and say what the driver has to provide */
int h264_header(void)
{
	int nal, id = -1;
	const struct sps *q;

	core_reset();
	core_clear(CORE_H264, 0);
	open_input();
	while ((nal = stream_next_nal()) >= 0) {
		u32 t = nal & 31;

		if (t == 7) {
			int n = parse_sps();

			id = n >= 0 ? n : id;
		} else if (t == 8) {
			parse_pps();
		} else if (t == 1 || t == 5) {
			struct slice *s = &sl;

			if (!parse_slice(s, nal))
				id = pps[s->pps].sps;
			break;
		}
	}
	WR(0xf664, stream_pos());
	if (id < 0)
		return ERR_NO_SEQ_HEADER;
	q = &sps[id];
	w_mb = q->mb_w;
	h_mb = q->mb_h;
	show(0, 1);
	WR(0xf61c, q->crop[1] << 16 | q->crop[0]);
	WR(0xf620, q->crop[3] << 16 | q->crop[2]);
	WR(0xf0f4, 256 * w_mb * h_mb + 64);
	WR(0xf0f8, 128 * w_mb * h_mb + 64);
	WR(0xf0f0, buffers(q));
	WR(0xf100, vectors(q));
	WR(0xf104, 1);
	WR(0xf108, (704 * w_mb + 2176 + 255) & ~255u);
	return 0;
}

/* command 4 */
int h264_buffers(void)
{
	u32 i;

	n_bufs = RD(H_NUM_DPB);
	n_mvs = RD(H_NUM_MV);
	if (n_bufs > MAX_BUFS || !n_bufs || n_mvs > MAX_BUFS || !n_mvs)
		return ERR_UNSUPPORTED;
	stride[0] = RD(H_STRIDE);
	stride[1] = RD(H_STRIDE + 4);
	scratch = RD(H_SCRATCH_ADDR);
	for (i = 0; i < n_bufs; i++) {
		luma[i] = RD(H_LUMA_ADDR + 4 * i);
		chroma[i] = RD(H_CHROMA_ADDR + 4 * i);
	}
	for (i = 0; i < n_mvs; i++)
		mvs[i] = RD(H_MV_ADDR + 4 * i);
	h264_flush();
	configured = 1;
	return 0;
}

/* commands 5 and 9: decode one picture; without data left, show one that waits */
int h264_frame(int last)
{
	int nal, err = 0, r, first;
	u32 pos, start, at, size = RD(H_DATA_SIZE);
	struct pic *p, *done = 0;

	if (!configured)
		return ERR_NO_SEQ_HEADER;
	if (last || !size) {
		lone_field();
		show(next_output(1), 0);
		WR(0xf644, 3);
		WR(0xf654, 0);
		WR(0xf664, 0);
		return 0;
	}
	/* more than one picture can be due: the driver sends the data again after each */
	p = asps ? next_output(0) : 0;
	if (p) {
		show(p, 0);
		WR(0xf644, 3);
		WR(0xf654, 0);
		WR(0xf664, 0);
		return 0;
	}
	core_reset();
	core_clear(CORE_H264, 0);
	open_input();
	pos = 0;
	while (start = stream_pos(), (nal = stream_next_nal()) >= 0) {
		u32 t = nal & 31;

		if (t == 7) {
			if (!cur)			/* never in the middle of a picture */
				parse_sps();
		} else if (t == 8) {
			parse_pps();
		} else if (t == 1 || t == 5) {
			static struct slice n;

			r = parse_slice(&n, nal);
			if (r)
				continue;
			if (cur && (n.frame_num != sl.frame_num || n.pps != sl.pps || n.structure != sl.structure ||
				    !n.ref_idc != !sl.ref_idc || n.idr != sl.idr || n.idr_id != sl.idr_id ||
				    n.poc_lsb != sl.poc_lsb || n.delta_bottom != sl.delta_bottom ||
				    n.delta_poc[0] != sl.delta_poc[0] || n.delta_poc[1] != sl.delta_poc[1])) {
				/* the next picture: usually the other field, the driver sends each buffer once */
				done = cur;
				fill(&sl, units(&sl), start);
				end(&sl);
			}
			{
				volatile u8 *d = (volatile u8 *)&sl;
				const u8 *f = (const u8 *)&n;
				u32 i;

				for (i = 0; i < sizeof(sl); i++)
					d[i] = f[i];
			}
			first = !cur;
			r = first ? begin(&sl) : 0;
			if (r >= NEW_SIZE && !done) {
				/* the driver fetches the rest, reads the header again and brings new buffers */
				show(0, 0);
				WR(0xf608, r == NEW_SIZE ? 0x10 : 0x20);
				WR(0xf644, 3);
				WR(0xf654, 0);
				WR(0xf664, 0);
				return 0;
			}
			if (r) {
				err = ERR_UNSUPPORTED;
				break;
			}
			expect = first ? 0 : expect;
			if (sl.first_mb > expect && sl.first_mb < units(&sl))
				fill(&sl, sl.first_mb, start);
			init_lists(&sl);
			modify_lists(&sl);
			start_slice(&sl);
			at = stream_pos();
			r = core_run(0);
			if (r)
				err = ERR_WARNING;
			if (r == CORE_STALL) {
				/* go on behind the header, with what comes next */
				core_reset();
				core_clear(CORE_H264, 0);
				line_memory();
				open_input();
				stream_seek(at);
				start_picture(&sl);
				continue;
			}
			at = RD(NEXT_BLOCK);
			at = (at >> 16 >> mbaff(&sl)) * w_mb + (at & 0xffff);
			expect = at > expect ? at : expect;
			pos = stream_pos();
			stream_seek(pos);
		}
	}
	if (cur) {
		done = cur;
		fill(&sl, units(&sl), ~0u);
		end(&sl);
	}
	p = asps ? next_output(0) : 0;
	show(p, done != 0);
	WR(0xf644, done ? 1 : 3);
	WR(0xf654, done ? (done->type == 2 ? 1 : done->type == 0 ? 2 : 3) : 0);
	if (done) {
		WR(0xf648, luma[done->buf]);
		WR(0xf64c, chroma[done->buf]);
	}
	WR(0xf664, pos);
	return done || err ? err : ERR_INCOMPLETE_FRAME;
}
