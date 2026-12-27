// SPDX-License-Identifier: MIT
/*
 * HEVC decoding: picture order, reference picture sets and lists, the order of output (ITU-T H.265 clause 8.3, annex C), and the
 * set-up of the decoder core for each picture and slice.
 */
#include "hevc.h"

#define MAX_PICS	33

struct hpic {
	u8 used, ref, lng, show, buf, slot, type, missing;	/* ref: still a reference */
	s32 poc;
	u32 order;				/* counts the starts of a sequence */
	u32 late;				/* pictures decoded while this one waited */
	u32 due;				/* its turn to be shown, 0: not yet decided */
	u32 crop[2];
};
static struct hpic pics[MAX_PICS], *cur;
static struct hslice sl;
static const struct hsps *asps;
static const struct hpps *apps;
static u32 n_bufs, n_mvs, stride[2], scratch, luma[HEVC_BUFS], chroma[HEVC_BUFS], mvs[HEVC_BUFS];
static u32 conf_w, conf_h, turn;		/* what the buffers were made for */
static u32 configured, order, started, eos, no_rasl, w_ctb, h_ctb;
static s32 prev_poc;				/* of the last picture of temporal layer 0 */
static struct hpic *before[16], *after[16], *lterm[16];
static u32 n_before, n_after, n_lterm;
static struct hpic *list[2][16];

static s32 min(s32 a, s32 b) { return a < b ? a : b; }
static s32 max(s32 a, s32 b) { return a > b ? a : b; }

/* ---- pictures ---- */
static void release(void)
{
	u32 i;

	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && &pics[i] != cur && !pics[i].show && !pics[i].ref)
			pics[i].used = 0;
}
static struct hpic *new_pic(void)
{
	u32 i, busy = ~RD(0xf5bc), slots = 0, b;
	struct hpic *p = 0;

	release();
	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used) {
			if (pics[i].buf < 32)
				busy |= 1u << pics[i].buf;
			if (pics[i].ref && pics[i].slot < 32)
				slots |= 1u << pics[i].slot;
		} else if (!p) {
			p = &pics[i];
		}
	for (b = 0; b < n_bufs && busy >> b & 1; b++)
		;
	if (!p || b == n_bufs)
		return 0;
	zero(p, sizeof(*p));
	p->used = 1;
	p->buf = b;
	for (i = 0; i < 15 && slots >> i & 1; i++)
		;
	p->slot = i;
	return p;
}

/*
 * C.5.2: a picture is output once too many are waiting or the buffer is full.
 * The driver takes one at a time, so here it is only given its turn.
 */
static int output(void)
{
	struct hpic *first = 0;
	u32 i;

	for (i = 0; i < MAX_PICS; i++) {
		struct hpic *p = &pics[i];

		if (p->used && p->show && !p->due &&
		    (!first || p->order < first->order || (p->order == first->order && p->poc < first->poc)))
			first = p;
	}
	if (first)
		first->due = ++turn;
	return first != 0;
}
static void bump(u32 room)
{
	u32 i, wait, full, late;

	do {
		wait = full = late = 0;
		for (i = 0; i < MAX_PICS; i++) {
			struct hpic *p = &pics[i];
			u32 w = p->used && p->show && !p->due;

			wait += w;
			full += w || (p->used && p->ref);
			late |= w && asps->latency && p->late >= (u32)asps->reorder + asps->latency - 1;
		}
	} while ((wait > asps->reorder || late || full >= room) && output());
}
static struct hpic *next_output(int all)
{
	struct hpic *first;
	u32 i;

	do {
		for (i = 0, first = 0; i < MAX_PICS; i++)
			if (pics[i].used && pics[i].show && pics[i].due && (!first || pics[i].due < first->due))
				first = &pics[i];
	} while (!first && all && output());
	return first;
}

/* ---- 8.3.1, 8.3.2 ---- */
static struct hpic *find(s32 poc, s32 mask)
{
	u32 i;

	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && pics[i].ref && &pics[i] != cur && (pics[i].poc & mask) == (poc & mask) && pics[i].order == order)
			return &pics[i];
	return 0;
}
/* a reference that is not there: take the nearest one, so that the core has an address to read from */
static struct hpic *instead(s32 poc)
{
	struct hpic *b = 0;
	u32 i;

	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && &pics[i] != cur && (!b || max(poc - pics[i].poc, pics[i].poc - poc) < max(poc - b->poc, b->poc - poc)))
			b = &pics[i];
	return b ? b : cur;
}

static void ref_set(const struct hslice *s)
{
	u32 i, n, keep[MAX_PICS];

	n_before = n_after = n_lterm = 0;
	for (i = 0; i < MAX_PICS; i++)
		keep[i] = 0;
	if (IDR(s->nal)) {
		n = 0;
	} else {
		n = s->st.neg + s->st.pos;
	}
	for (i = 0; !IDR(s->nal) && i < s->n_lt; i++) {
		s32 poc = s->lt_poc[i], mask = (1 << asps->log2_poc_lsb) - 1;
		struct hpic *p;

		if (s->lt_msb[i]) {
			poc += cur->poc - (s32)(s->lt_delta[i] << asps->log2_poc_lsb) - (cur->poc & mask);
			mask = -1;
		}
		p = find(poc, mask);
		if (p)
			keep[p - pics] = 2;
		if (s->lt_used[i] && n_lterm < 16)
			lterm[n_lterm++] = p ? p : instead(poc);
	}
	for (i = 0; i < n; i++) {
		s32 poc = cur->poc + s->st.delta[i];
		struct hpic *p = find(poc, -1);

		if (p && p->lng)
			p = 0;
		if (p && !keep[p - pics])
			keep[p - pics] = 1;
		if (!s->st.used[i])
			continue;
		if (!p)
			p = instead(poc);
		if (i < s->st.neg)
			before[n_before++] = p;
		else
			after[n_after++] = p;
	}
	for (i = 0; i < MAX_PICS; i++) {
		if (!pics[i].used || &pics[i] == cur)
			continue;
		pics[i].ref = keep[i] != 0;
		pics[i].lng = keep[i] == 2;
	}
}

/* 8.3.4 */
static void ref_lists(const struct hslice *s)
{
	u32 l, i, n, k;

	for (l = 0; l < 2; l++) {
		struct hpic *t[48];

		n = 0;
		if (!s->nref[l])
			continue;
		if (!s->total || !(n_before + n_after + n_lterm))	/* none, or all of them are missing */
			t[n++] = instead(cur->poc);
		while (n < 16 && n_before + n_after + n_lterm && s->total) {
			for (i = 0; i < (l ? n_after : n_before) && n < 48; i++)
				t[n++] = l ? after[i] : before[i];
			for (i = 0; i < (l ? n_before : n_after) && n < 48; i++)
				t[n++] = l ? before[i] : after[i];
			for (i = 0; i < n_lterm && n < 48; i++)
				t[n++] = lterm[i];
		}
		for (i = 0; i < s->nref[l]; i++) {
			k = s->mod[l] ? s->mod_e[l][i] : i;
			list[l][i] = t[k < n ? k : 0];
		}
	}
}

/* ---- the core ---- */
/*
 * The work memory: rows above the current one, and columns to the left of a tile.
 * The start of the second row has to be a multiple of 256: otherwise the core
 * overwrites a part of it, and the prediction from above is wrong.
 */
struct work { u32 intra, left, filter, filter_left, end; };
static struct work work_layout(const struct hsps *q)
{
	u32 row = 4 * q->w, rows = (q->h + 63) >> 6;
	struct work m;

	m.intra = (row + 255) & ~255u;
	m.left = m.intra + row;
	m.filter = m.left + 256 * rows;
	m.filter_left = m.filter + 32 * ((q->w + 63) & ~63u) + 2048;
	m.end = (m.filter_left + 8192 * rows + 255) & ~255u;
	return m;
}

/*
 * A picture can only begin in the first row: further down the core waits for the row above.
 * To go on in the middle, after lost data, the rest is decoded as a picture of its own that
 * begins at row "top". (Motion from above that row then takes its first line.)
 */
static u32 top;
/* a block of 64x64 has 256 bytes, one of 16x16 in it 16 */
static u32 vectors_above(const struct hsps *q) { return (top << q->ctb >> 6) * ((q->w + 63) >> 6) * 256; }
static void picture_registers(void)
{
	const struct hsps *q = asps;
	u32 i, a = 1u << q->ctb, down = top << q->ctb, h = q->h - down, rows = h_ctb - top;
	u32 skip_y = down * stride[0], skip_c = (down >> 1) * stride[1], skip_mv = vectors_above(q), y = luma[cur->buf] + skip_y, c = chroma[cur->buf] + skip_c;
	struct work m = work_layout(q);

	WR(0x100c, w_ctb);
	WR(0x1010, rows);
	WR(0x1048, 0);

	WR(0x200c, w_ctb);
	WR(0x2010, rows);
	WR(0x2090, q->w);
	WR(0x2094, h);
	WR(0x2020, scratch);				/* row above */
	WR(0x2024, 0);
	WR(0x20b4, scratch + m.left);
	WR(0x20b8, 0);
	WR(0x2028, mvs[cur->slot] + skip_mv);			/* motion vectors of this picture */
	WR(0x202c, mvs[cur->slot] + skip_mv);			/* and of the collocated one: with tiles it is read in an I slice as well */
	WR(0x2030, 0);
	WR(0x20bc, 8);
	WR(0x20c0, 8);
	WR(0x2a00, q->ctb);
	WR(0x2a04, q->min_cb);
	WR(0x2a08, q->max_tb);
	WR(0x2a0c, q->min_tb);
	WR(0x2a10, q->depth_intra + 1);
	WR(0x2a14, q->depth_inter + 1);
	WR(0x2a18, q->pcm_max);
	WR(0x2a1c, q->pcm_min);
	WR(0x2a20, 1);
	WR(0x2a30, q->pcm);
	WR(0x2a60, !q->pcm_no_filter);
	WR(0x2a68, q->pcm ? q->pcm_c << 4 | q->pcm_y : 0x88);
	WR(0x2a74, q->amp);

	WR(0x9030, q->w);
	WR(0x9034, h);
	WR(0x9050, 0xffff);
	WR(0x9054, 0);
	WR(0x9b40, q->ctb);
	WR(0x9cd4, 8);
	WR(0x9cd8, 8);

	WR(0x8070, q->ctb);
	WR(0x80f4, 8);
	WR(0x80f8, 8);

	WR(0xb01c, scratch + m.intra);
	WR(0xb020, 0);
	WR(0xb0a0, (q->w + a - 1) & ~(a - 1));
	WR(0xb0a4, (h + a - 1) & ~(a - 1));
	WR(0xb00c, w_ctb);
	WR(0xb0a8, rows);
	WR(0xb0ac, q->ctb);
	WR(0xb0b0, q->min_cb);
	WR(0xb0b4, q->strong);
	WR(0xb0d8, 8);
	WR(0xb0dc, 8);

	for (i = 0; i < 16; i++) {
		struct hpic *r = 0;
		u32 k;

		for (k = 0; k < MAX_PICS; k++)
			if (pics[k].used && pics[k].ref && &pics[k] != cur && pics[k].slot == i)
				r = &pics[k];
		WR(0xa100 + 4 * i, r ? luma[r->buf] + skip_y : y);
		WR(0xa180 + 4 * i, r ? chroma[r->buf] + skip_c : c);
		WR(0xa300 + 4 * i, 0);
		WR(0xa380 + 4 * i, 0);
	}
	WR(0xa00c, 0);
	WR(0xa084, stride[0]);
	WR(0xa088, stride[1]);
	WR(0xa0a8, 0);
	WR(0xa0ac, 0);

	WR(0x600c, w_ctb);
	WR(0x6010, rows);
	WR(0x6100, q->w);
	WR(0x6104, h);
	WR(0x6110, q->ctb);
	WR(0x6050, scratch + m.filter);
	WR(0x6028, 0);
	WR(0x602c, stride[0]);
	WR(0x6030, stride[1]);
	WR(0x6160, 0);
	WR(0x6164, 0);
	WR(0x6038, y);
	WR(0x603c, c);
	WR(0x6168, 0);
	WR(0x616c, 0);
	WR(0x6130, scratch + m.filter_left);
	WR(0x6044, 1);
	WR(0x6048, RD(0xf020) & 1);
	WR(0x6054, 0);
	WR(0x6134, 0);
	WR(0x6108, 8);
	WR(0x610c, 8);
	WR(0x6170, 0);
}

/* 7.3.4: the lists lie in columns, those of luma first. Four bytes in a register, the first one on top */
static void scaling_registers(const struct lists *t)
{
	static const u8 order[4][6] = { { 0, 3 }, { 0, 3 }, { 0, 3 }, { 0, 1 } };
	static const u8 colour[4] = { 1, 2, 4, 5 };
	u32 at = 0x8500, part, size, m, i;

	for (i = 0; i < 6; i++)
		WR(0x807c + 4 * i, t->dc16[i]);
	WR(0x8094, t->dc32[0]);
	WR(0x8098, t->dc32[1]);
	for (part = 0; part < 2; part++)
		for (size = 0; size < (part ? 3 : 4); size++)
			for (m = 0; m < (part ? 4 : 2); m++) {
				u32 k = part ? colour[m] : order[size][m], n = size ? 8 : 4, x = 0, y = 0;
				const u8 *f = size == 0 ? t->l4[k] : size == 1 ? t->l8[k] : size == 2 ? t->l16[k] : t->l32[k];
				u8 r[64];

				/* 6.5.3: the diagonal scan, upwards to the right */
				for (i = 0; i < n * n; i++) {
					((volatile u8 *)r)[n * x + y] = f[i];
					if (!y || x + 1 == n) {
						u32 d = x + y + 1;

						y = d < n ? d : n - 1;
						x = d - y;
					} else {
						x++;
						y--;
					}
				}
				for (i = 0; i < n * n; i += 4, at += 4)
					WR(at, (u32)r[i] << 24 | r[i + 1] << 16 | r[i + 2] << 8 | r[i + 3]);
			}
}

/* small ones leave a part of the line memories off */
static void line_memories(u32 tiles)
{
	u32 small = asps->w * asps->h <= 1620 * 256;

	WR(0x20fc, small);
	WR(0x52cc, small);
	WR(0x5acc, small);
	WR(0x80fc, small);
	small |= tiles;
	WR(0xb088, small);
	WR(0x6074, small);
	WR(0xb084, !small);
}

static u32 tile_col[21], tile_row[23], tile_x, tile_y;
static void tile_limits(const struct hpps *p)
{
	u32 i, a, b;

	tile_col[0] = tile_row[0] = 0;
	for (i = 0, a = 0; i < p->cols; i++) {
		b = p->uniform ? divide((i + 1) * w_ctb, p->cols) : i + 1 < p->cols ? a + p->col[i] : w_ctb;
		tile_col[i + 1] = a = b < w_ctb ? b : w_ctb;
	}
	for (i = 0, a = 0; i < p->rows; i++) {
		b = p->uniform ? divide((i + 1) * h_ctb, p->rows) : i + 1 < p->rows ? a + p->row[i] : h_ctb;
		tile_row[i + 1] = a = b < h_ctb ? b : h_ctb;
	}
}
static void tile_registers(void)
{
	static const u16 at[3][4] = { { 0x20a4, 0x20a8, 0x20ac, 0x20b0 }, { 0xb0bc, 0xb0c4, 0xb0c0, 0xb0c8 }, { 0x6144, 0x6148, 0x614c, 0x6150 } };
	u32 i;

	for (i = 0; i < 3; i++) {
		WR(at[i][0], tile_col[tile_x]);
		WR(at[i][1], tile_row[tile_y]);
		WR(at[i][2], tile_col[tile_x + 1]);
		WR(at[i][3], tile_row[tile_y + 1]);
	}
}

static void slice_registers(const struct hslice *s, int first)
{
	const struct hsps *q = asps;
	const struct hpps *p = apps;
	u32 t = 2 - s->type, l, i, x, y;		/* 0 I, 1 P, 2 B */

	y = divide(s->addr, w_ctb);
	if (first && y) {
		top = p->tiles ? 0 : y;
		picture_registers();
	}
	line_memories(p->tiles);
	WR(0x1014, t);
	WR(0x2034, s->qp);
	WR(0x2a24, p->wpp);
	WR(0x2a28, p->tskip);
	WR(0x2a2c, p->bypass);
	WR(0x2a34, p->sign_hiding);
	WR(0x2a38, p->par_merge);
	WR(0x2a3c, s->dependent);
	WR(0x2a40, t);
	WR(0x2a44, t && s->cabac_init ? 3 - t : t);
	WR(0x2a48, p->cu_qp_delta);
	WR(0x2a4c, p->qp_delta_depth);
	WR(0x2a50, p->constrained);
	WR(0x2a54, s->db_off);
	WR(0x2a58, s->across);
	WR(0x2a5c, p->across_tiles);
	WR(0x2a64, s->sao_y | (s->sao_c ? 6 : 0));
	WR(0x2a6c, s->nref[0] - 1);
	WR(0x2a70, s->nref[1] - 1);
	WR(0x2a78, s->merge);
	WR(0x2a7c, s->mvd_zero);
	WR(0x2a80, t && s->tmvp);
	WR(0x2a84, !s->col_l0);
	WR(0x20a0, p->tiles);
	WR(0xb0b8, p->tiles);
	WR(0x6140, p->tiles);
	WR(0xb024, p->constrained);
	WR(0x9014, t);
	WR(0x6120, (p->cr & 31) << 5 | (p->cb & 31));
	WR(0x6124, s->beta >> 1);
	WR(0x6128, s->tc >> 1);
	WR(0x8074, ((p->cr + s->cr) & 31) << 5 | ((p->cb + s->cb) & 31));
	WR(0x8078, q->scaling);
	if (q->scaling)
		scaling_registers(p->scaling_data ? &p->lists : &q->lists);

	if (t) {
		struct hpic *col = list[!s->col_l0][s->col_ref];
		u32 low = 1, lng = 0;

		for (l = 0; l < 2; l++)
			for (i = 0; i < s->nref[l]; i++) {
				WR(0x2c00 + 0x40 * l + 4 * i, list[l][i]->slot);
				WR(0x2c80 + 4 * list[l][i]->slot, max(-128, min(127, cur->poc - list[l][i]->poc)));
				if (list[l][i]->lng)
					lng |= 1u << list[l][i]->slot;
				if (list[l][i]->poc > cur->poc)
					low = 0;
			}
		WR(0x202c, mvs[col->slot] + vectors_above(q));
		WR(0x9058, col->slot);
		WR(0x2a88, lng);			/* long-term references, by slot */
		WR(0x2a8c, low);
	}
	i = t == 1 ? p->weighted : t == 2 ? p->bipred : 0;
	WR(0x9b44, i);
	if (i) {
		WR(0x9b48, s->wlog2[0]);
		WR(0x9b4c, s->wlog2[1]);
		for (l = 0; l < 2; l++)
			for (i = 0; i < s->nref[l]; i++)
				for (x = 0; x < 3; x++)
					WR(0x9b54 + 0xc0 * l + 0x40 * x + 4 * i, (u32)s->w[l][i][x].o << 16 | (s->w[l][i][x].w & 0xffff));
	}
	y = divide(s->addr, w_ctb);
	x = s->addr - y * w_ctb;
	if (p->tiles) {
		tile_limits(p);
		for (tile_x = 0; x >= tile_col[tile_x + 1]; tile_x++)
			;
		for (tile_y = 0; y >= tile_row[tile_y + 1]; tile_y++)
			;
		tile_registers();
	}
	WR(0x7020, 0);
	WR(0xa000, 0);
	WR(0x1024, x);
	WR(0x1028, y - top);
	if (first)
		WR(0x102c, 1);
	WR(0x2040, 0);
	WR(0x204c, 0);
}

/* the number of a block in the order of decoding (6.5.1), and back */
static u32 number_of(u32 where)
{
	u32 x = where & 0xffff, y = where >> 16, i, k, n;

	if (!apps->tiles)
		return y * w_ctb + x;
	if (x >= w_ctb || y >= h_ctb)
		return w_ctb * h_ctb;
	for (i = 0; x >= tile_col[i + 1]; i++)
		;
	for (k = 0; y >= tile_row[k + 1]; k++)
		;
	n = tile_row[k] * w_ctb + tile_col[i] * (tile_row[k + 1] - tile_row[k]);
	return n + (y - tile_row[k]) * (tile_col[i + 1] - tile_col[i]) + x - tile_col[i];
}
/* where the slice ended. At the end of a tile the core points to the first block at the right of the tile */
static u32 end_of(u32 next)
{
	u32 x = next & 0xffff, y = next >> 16;

	if (apps->tiles && (x >= tile_col[tile_x + 1] || y >= tile_row[tile_y + 1]))
		return number_of((tile_row[tile_y + 1] - 1) << 16 | (tile_col[tile_x + 1] - 1)) + 1;
	return number_of(next);
}
static u32 place_of(u32 n)
{
	u32 i, k, w, h, y;

	for (k = 0; k + 1 < apps->rows && n >= tile_row[k + 1] * w_ctb; k++)
		;
	n -= tile_row[k] * w_ctb;
	h = tile_row[k + 1] - tile_row[k];
	for (i = 0; i + 1 < apps->cols && n >= tile_col[i + 1] * h; i++)
		;
	n -= tile_col[i] * h;
	w = tile_col[i + 1] - tile_col[i];
	y = w ? divide(n, w) : 0;
	return (tile_row[k] + y) << 16 | (tile_col[i] + n - y * w);
}
static u32 expect, began;		/* the block that has to come next, and the first one of the slice before */
static int last_buf;
static void arrived(u32 from, u32 to)
{
	if (from > expect)
		conceal_add(expect, from);
	else if (from < expect && from > began)	/* the slice before went on too far: it was damaged */
		conceal_add(began, from);
	began = from;
	expect = to;
}
static void fill_gaps(void)
{
	const struct hpic *r = instead(cur->poc);
	int b = r != cur ? r->buf : last_buf;
	struct planes p = { { luma[cur->buf], chroma[cur->buf] }, { 0, 0 }, { stride[0], stride[1] }, (asps->h + 15) & ~15u, 0 };

	arrived(w_ctb * h_ctb, 0);
	if (b >= 0 && b != cur->buf) {
		p.from[0] = luma[b];
		p.from[1] = chroma[b];
		conceal(&p, 1u << asps->ctb, w_ctb, h_ctb, apps->tiles ? place_of : 0);
	}
	last_buf = cur->buf;
}

/* decodes a slice; one with several tiles in as many steps */
static int run(void)
{
	u32 left = apps->tiles && !apps->wpp ? sl.entries : 0;
	int r = core_run(left);

	while (r == CORE_TILE) {
		if (++tile_x == apps->cols) {
			tile_x = 0;
			tile_y++;
		}
		if (tile_y >= apps->rows)
			return -1;
		tile_registers();
		WR(0x6074, 1);
		WR(0xb088, 1);
		WR(0xb084, 0);
		WR(0x1024, tile_col[tile_x]);
		WR(0x1028, tile_row[tile_y]);
		WR(0x2040, 0);
		WR(0x204c, 0);
		if (left)
			left--;
		r = core_next_tile(left);
	}
	return r;
}

#ifdef SIM
#include <stdio.h>
/* every value of the headers, to find out what the registers mean */
static void dump(const struct hslice *s)
{
	const struct hsps *q = asps;
	const struct hpps *p = apps;

	printf("H");
#define D(n, v) printf(" %s=%d", n, (int)(v))
	D("chroma", q->chroma); D("w", q->w); D("h", q->h); D("min_cb", q->min_cb); D("ctb", q->ctb); D("min_tb", q->min_tb); D("max_tb", q->max_tb); D("depth_inter", q->depth_inter); D("depth_intra", q->depth_intra);
	D("scaling", q->scaling); D("sps_lists", q->scaling_data); D("pps_lists", p->scaling_data); D("amp", q->amp); D("sao", q->sao); D("pcm", q->pcm); D("pcm_y", q->pcm_y); D("pcm_c", q->pcm_c); D("pcm_min", q->pcm_min); D("pcm_max", q->pcm_max);
	D("pcm_size", q->pcm_max - q->pcm_min); D("pcm_nf", q->pcm_no_filter); D("lt", q->long_term); D("tmvp_sps", q->tmvp); D("strong", q->strong); D("dep", p->dependent); D("sign", p->sign_hiding); D("cabac_present", p->cabac_init);
	D("constrained", p->constrained); D("tskip", p->tskip); D("cu_qp_delta", p->cu_qp_delta); D("qp_delta_depth", p->qp_delta_depth); D("qg", q->ctb - p->qp_delta_depth); D("pcb", p->cb); D("pcr", p->cr); D("schroma", p->slice_chroma);
	D("weighted", p->weighted); D("bipred", p->bipred); D("bypass", p->bypass); D("tiles", p->tiles); D("wpp", p->wpp); D("cols", p->cols); D("rows", p->rows); D("uniform", p->uniform); D("across_tiles", p->across_tiles);
	D("across_slices", p->across_slices); D("db_control", p->db_control); D("db_override_p", p->db_override); D("db_off_p", p->db_off); D("beta_p", p->beta); D("tc_p", p->tc); D("mod", p->mod_present); D("par_merge", p->par_merge);
	D("initqp", p->qp); D("nal", s->nal); D("first", s->first); D("dependent", s->dependent); D("addr", s->addr); D("type", 2 - s->type); D("tmvp", s->tmvp); D("sao_y", s->sao_y); D("sao_c", s->sao_c); D("nref0", s->nref[0]); D("nref1", s->nref[1]);
	D("mvd_zero", s->mvd_zero); D("cabac_init", s->cabac_init); D("col_l0", s->col_l0); D("col_ref", s->col_ref); D("merge", s->merge); D("qp", s->qp); D("cb", s->cb); D("cr", s->cr); D("cbs", s->cb + p->cb); D("crs", s->cr + p->cr); D("db_override", s->db_override); D("db_off", s->db_off);
	D("dpb", q->dpb); D("reorder", q->reorder); D("latency", q->latency); D("no_out", s->no_output); D("beta", s->beta); D("tc", s->tc); D("beta2", s->beta / 2); D("tc2", s->tc / 2); D("across", s->across); D("entries", s->entries); D("wl", s->wlog2[0]); D("wc", s->wlog2[1]); D("poc", cur->poc); D("slot", cur->slot); D("n_lterm", n_lterm); D("total", s->total);
	D("wp_active", (s->type == 1 && p->weighted) || (s->type == 0 && p->bipred));
	{
		u32 l, i;

		for (l = 0; l < 2; l++)
			for (i = 0; i < s->nref[l]; i++) {
				printf(" L%u_%u=%d:%u:%u", l, i, list[l][i]->poc, list[l][i]->slot, list[l][i]->lng);
				printf(" W%u_%u=%d:%d:%d:%d:%d:%d", l, i, s->w[l][i][0].w, s->w[l][i][0].o, s->w[l][i][1].w, s->w[l][i][1].o, s->w[l][i][2].w, s->w[l][i][2].o);
			}
	}
	if (q->scaling) {
		const struct lists *t = p->scaling_data ? &p->lists : &q->lists;
		const u8 *b = (const u8 *)t;
		u32 i;

		printf(" LISTS=");
		for (i = 0; i < sizeof(*t); i++)
			printf("%02x", b[i]);
	}
	printf("\n");
}
#endif

/* ---- commands of the driver ---- */
static void show(struct hpic *p, u32 decoded)
{
	WR(0xf600, (conf_w + 7) & ~7);
	WR(0xf604, (conf_h + 7) & ~7);
	if (p) {
		WR(0xf61c, p->crop[0]);
		WR(0xf620, p->crop[1]);
		WR(0xf60c, luma[p->buf]);
		WR(0xf610, chroma[p->buf]);
		WR(0xf618, p->type == 0 ? 1 : p->type == 1 ? 2 : 3);
		p->show = p->due = 0;
	}
	WR(0xf608, p ? (decoded ? 1 : 2) : decoded ? 0 : 3);
}

void hevc_flush(void)
{
	zero(pics, sizeof(pics));
	cur = 0;
	order = started = turn = 0;
	eos = 1;
	prev_poc = 0;
}
int hevc_open(void *memory)
{
	hsps = memory;
	hpps = (struct hpps *)(hsps + 16);
	zero(memory, 16 * sizeof(*hsps) + 64 * sizeof(*hpps));
	configured = 0;
	asps = 0;
	hevc_flush();
	return 0;
}
void hevc_close(void) { configured = 0; }

static void open_input(void)
{
	u32 a = RD(0xf5b0), off = RD(0xf5c0);

	stream_open(a + off, a + RD(0xf5b4), RD(0xf5d0));
}
/* the next unit of layer 0: its type, or -1; the second byte of the header has the temporal layer */
static int next_unit(u32 *tid)
{
	int h = stream_next_nal(), l;

	if (h < 0)
		return -1;
	l = u(8);
	*tid = (l & 7) - 1;
	return (h & 1) || l >> 3 ? 64 : h >> 1 & 63;
}

int hevc_header(void)
{
	int nal, id = -1, n;
	u32 tid;
	const struct hsps *q;

	core_reset();
	core_clear(CORE_HEVC, 0);
	open_input();
	while ((nal = next_unit(&tid)) >= 0) {
		if (nal == 33) {
			n = hevc_sps();
			id = n >= 0 ? n : id;
		} else if (nal == 34) {
			hevc_pps();
		} else if (nal < 32) {
			if (!hevc_slice(&sl, nal, tid))
				id = hpps[sl.pps].sps;
			break;
		}
	}
	WR(0xf664, stream_pos());
	if (id < 0)
		return ERR_NO_SEQ_HEADER;
	q = asps = &hsps[id];
	if (q->chroma != 1 || q->depth_y != 8 || q->depth_c != 8 || q->h > 8192)
		return ERR_UNSUPPORTED;
	conf_w = q->w;
	conf_h = q->h;
	show(0, 1);
	WR(0xf61c, q->crop[1] << 16 | q->crop[0]);
	WR(0xf620, q->crop[3] << 16 | q->crop[2]);
	WR(0xf0f0, min(HEVC_BUFS, q->dpb + 1));
	WR(0xf100, min(16, q->dpb + 1));
	WR(0xf0f4, ((q->w + 15) & ~15) * ((q->h + 15) & ~15) + 64);
	WR(0xf0f8, ((q->w + 15) & ~15) * ((q->h + 15) & ~15) / 2 + 64);
	WR(0xf104, 1);
	WR(0xf108, work_layout(q).end);
	return 0;
}

int hevc_buffers(void)
{
	u32 i;

	n_bufs = RD(0xf130);
	n_mvs = RD(0xf134);
	if (n_bufs > HEVC_BUFS || !n_bufs || n_mvs > HEVC_BUFS || !n_mvs)
		return ERR_UNSUPPORTED;
	stride[0] = RD(0xf138);
	stride[1] = RD(0xf13c);
	scratch = RD(0xf560);
	for (i = 0; i < n_bufs; i++) {
		luma[i] = RD(0xf160 + 4 * i);
		chroma[i] = RD(0xf260 + 4 * i);
	}
	for (i = 0; i < n_mvs; i++)
		mvs[i] = RD(0xf460 + 4 * i);
	for (; i < HEVC_BUFS; i++)
		mvs[i] = mvs[n_mvs - 1];
	hevc_flush();
	last_buf = -1;
	configured = 1;
	return 0;
}

/* a new picture. 1: leave it out */
/* 0; 1: this picture is left out; NEW_SIZE: other buffers are needed first */
enum { NEW_SIZE = 2, NEW_SIZE_SMALLER = 3 };
static int begin(struct hslice *s)
{
	const struct hsps *q = &hsps[hpps[s->pps].sps];
	u32 i, a = 1u << q->ctb, irap = IRAP(s->nal);
	s32 msb, half = 1 << q->log2_poc_lsb >> 1, full = 2 * half, prev_lsb;
	struct hpic *p;
	s32 poc;

	if (irap)
		no_rasl = s->nal != 21 || eos;		/* IDR, BLA, or a CRA picture at the beginning */
	if (!started && !irap)
		return 1;
	if ((s->nal == 8 || s->nal == 9) && no_rasl)
		return 1;
	if (asps != q && !(irap && no_rasl))
		return 1;
	if (irap && no_rasl && started) {
		/* C.5.2.2: those that had their turn already are shown in any case */
		for (i = 0; i < MAX_PICS; i++)
			if ((s->no_output || s->nal == 21) && !pics[i].due)
				pics[i].show = 0;
		while (output())
			;
	}
	if (q->w != conf_w || q->h != conf_h || q->dpb + 1u > n_bufs || (u32)min(16, q->dpb + 1) > n_mvs)
		return q->w * q->h < conf_w * conf_h ? NEW_SIZE_SMALLER : NEW_SIZE;
	asps = q;
	apps = &hpps[s->pps];
	w_ctb = (q->w + a - 1) >> q->ctb;
	h_ctb = (q->h + a - 1) >> q->ctb;
	if (irap && no_rasl) {
		for (i = 0; i < MAX_PICS; i++)
			pics[i].ref = 0;
		order++;
	}
	eos = 0;
	started = 1;
	prev_lsb = prev_poc & (full - 1);
	msb = prev_poc - prev_lsb;
	if (irap && no_rasl)
		msb = 0;
	else if (s->poc_lsb < prev_lsb && prev_lsb - s->poc_lsb >= half)
		msb += full;
	else if (s->poc_lsb > prev_lsb && s->poc_lsb - prev_lsb > half)
		msb -= full;
	poc = msb + s->poc_lsb;
	{
		static struct hpic t;

		/* the set is applied first: it frees buffers */
		zero(&t, sizeof(t));
		t.poc = poc;
		cur = &t;
		ref_set(s);
		cur = 0;
	}
	bump(q->dpb);
	p = new_pic();
	if (!p)
		return -1;
	p->poc = poc;
	p->order = order;
	p->ref = 1;
	p->show = s->output;
	p->type = 2 - s->type;
	p->crop[0] = q->crop[1] << 16 | q->crop[0];
	p->crop[1] = q->crop[3] << 16 | q->crop[2];
	if (!s->tid && !(s->nal >= 6 && s->nal <= 9) && !(s->nal < 16 && !(s->nal & 1)))
		prev_poc = poc;
	for (i = 0; i < MAX_PICS; i++)
		if (pics[i].used && pics[i].show && &pics[i] != p && p->show && pics[i].order == order && pics[i].poc > poc)
			pics[i].late++;
	cur = p;
	core_clear(CORE_HEVC, 0);
	top = 0;
	picture_registers();
	return 0;
}

#ifdef CUT
static u32 cuts;
#endif
int hevc_frame(int last)
{
	int nal, err = 0, r, first, again = 0, skip = 0;
	u32 pos = 0, tid, at, size = RD(0xf5d0);
	struct hpic *p, *done = 0;

	if (!configured)
		return ERR_NO_SEQ_HEADER;
	p = asps ? next_output(last || !size) : 0;
	if (p || last || !size) {
		/* more than one picture can be due: the driver sends the data again after each */
		show(p, 0);
		WR(0xf644, 3);
		WR(0xf654, 0);
		WR(0xf664, 0);
		return 0;
	}
	core_reset();
	core_clear(CORE_HEVC, 0);
	open_input();
	while ((nal = next_unit(&tid)) >= 0) {
		if (nal == 33) {
			if (!cur)			/* never in the middle of a picture */
				hevc_sps();
		} else if (nal == 34) {
			if (!cur)
				hevc_pps();
		} else if (nal == 36 || nal == 37) {
			eos = 1;
		} else if (nal < 32) {
			if (hevc_slice(&sl, nal, tid))
				continue;
			if (sl.first && cur)
				break;
			first = !cur && (sl.first || !skip);	/* the real first slice can be lost */
			if (first) {
				r = begin(&sl);
				skip = r == 1;
				if (r < 0) {
					err = ERR_UNSUPPORTED;
					break;
				}
				if (r >= NEW_SIZE) {
					/* the driver fetches the rest, reads the header again and brings new buffers */
					show(0, 0);
					WR(0xf608, r == NEW_SIZE ? 0x10 : 0x20);
					WR(0xf644, 3);
					WR(0xf654, 0);
					WR(0xf664, 0);
					return 0;
				}
			}
			if (skip || !cur || &hsps[hpps[sl.pps].sps] != asps) {	/* all slices of a picture have the same SPS */
				sl.whole = 0;
				continue;
			}
			apps = &hpps[sl.pps];
			if (!sl.dependent)
				ref_lists(&sl);
			slice_registers(&sl, first || again);
			again = 0;
			pos = stream_pos();
#ifdef SIM
			dump(&sl);
#endif
			if (first) {
				conceal_none();
				expect = 0;
			}
			at = number_of(divide(sl.addr, w_ctb) << 16 | (sl.addr - divide(sl.addr, w_ctb) * w_ctb));
			r = run();
			arrived(at, end_of(RD(NEXT_BLOCK) + (top << 16)));
			if (r)
				err = ERR_WARNING;
#ifdef CUT	/* test: an undamaged video, with a new beginning after every Nth slice */
			if (!r && !apps->tiles && ++cuts % CUT == 0) {
				pos = stream_pos();
				r = CORE_STALL;
			}
#endif
			if (r == CORE_STALL) {
				/* go on behind the header, with what comes next. The last two blocks are still on their way and get lost */
				conceal_add(at > 2 ? at - 2 : 0, expect);
				core_reset();
				core_clear(CORE_HEVC, 0);
				open_input();
				stream_seek(pos);
				top = 0;
				picture_registers();
				again = 1;
				continue;
			}
			pos = stream_pos();
			stream_seek(pos);
		}
	}
	if (cur)
		fill_gaps();
	done = cur;
	cur = 0;
	if (done)
		bump(~0u);
	p = asps ? next_output(0) : 0;
	show(p, done != 0);
	WR(0xf644, done ? 1 : 3);
	WR(0xf654, done ? (done->type == 0 ? 1 : done->type == 1 ? 2 : 3) : 0);
	if (done) {
		WR(0xf648, luma[done->buf]);
		WR(0xf64c, chroma[done->buf]);
	}
	WR(0xf664, pos);
	return err;
}
