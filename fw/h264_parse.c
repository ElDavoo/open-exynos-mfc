// SPDX-License-Identifier: MIT
// Parameter sets and slice header, ITU-T H.264 clause 7.3
#include "h264.h"

struct sps *sps;
struct pps *pps;

/* tables 7-3 and 7-4, in the order they are coded (zig-zag) */
static const u8 flat16 = 16;
static const u8 default4[2][16] = {
	{ 6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42 },
	{ 10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34 },
};
static const u8 default8[2][64] = {
	{ 6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23,
	  23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27,
	  27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31,
	  31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42 },
	{ 9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21,
	  21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 24, 24, 24, 24,
	  24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27,
	  27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35 },
};

static void copy(u8 *d, const u8 *s, u32 n)
{
	while (n--)
		*d++ = *s++;
}

/* fall4, fall8: what lists take that are not transmitted at the start of their chain */
static void scaling_lists(u8 list4[6][16], u8 list8[2][64], u32 n8, const u8 (*fall4)[16],
			  const u8 (*fall8)[64])
{
	u32 i, j;

	for (i = 0; i < 6 + n8; i++) {
		u32 n = i < 6 ? 16 : 64, last = 8, next = 8;
		u8 *l = i < 6 ? list4[i] : list8[(i - 6) & 1];
		const u8 *def = i < 6 ? default4[i / 3] : default8[(i - 6) & 1];

		if (i >= 8) {			/* only 4:4:4 has more, not supported */
			if (u(1))
				for (j = 0; j < 64 && next; j++) {
					next = (last + se()) & 0xff;
					last = next ? next : last;
				}
			continue;
		}
		if (!u(1)) {
			if (i < 6)
				copy(l, i % 3 ? list4[i - 1] : fall4[i / 3], 16);
			else
				copy(l, fall8[i - 6], 64);
			continue;
		}
		for (j = 0; j < n; j++) {
			if (next) {
				next = (last + se()) & 0xff;
				if (!j && !next) {
					copy(l, def, n);
					break;
				}
			}
			l[j] = next ? next : last;
			last = l[j];
		}
	}
	if (!n8)
		for (i = 0; i < 2; i++)
			copy(list8[i], fall8[i], 64);
}

static void flat(u8 list4[6][16], u8 list8[2][64])
{
	u32 i;

	for (i = 0; i < 96; i++)
		list4[i / 16][i % 16] = flat16;
	for (i = 0; i < 128; i++)
		list8[i / 64][i % 64] = flat16;
}

static void hrd(void)
{
	u32 n = ue();

	u(8);
	for (n = n < 32 ? n + 1 : 32; n--;) {	/* the standard ends at 31; damaged streams do not */
		ue();
		ue();
		u(1);
	}
	u(20);
}

static void vui(struct sps *s)
{
	u32 nal, vcl;

	if (u(1) && u(8) == 255)
		u(32);			/* sample aspect ratio */
	if (u(1))
		u(1);			/* overscan */
	if (u(1)) {
		u(4);			/* video format, range */
		if (u(1))
			u(24);		/* colours */
	}
	if (u(1)) {
		ue();
		ue();
	}
	if (u(1)) {
		u(32);
		u(32);
		u(1);
	}
	nal = u(1);
	if (nal)
		hrd();
	vcl = u(1);
	if (vcl)
		hrd();
	if (nal || vcl)
		u(1);
	u(1);
	if (u(1)) {
		u(1);
		ue();
		ue();
		ue();
		ue();
		s->reorder = ue();
		s->buffering = ue();
		s->has_reorder = 1;
	}
}

int parse_sps(void)
{
	static struct sps n;
	u32 id, i, c[4], profile;

	zero(&n, sizeof(n));
	n.profile = profile = u(8);
	n.constraints = u(8);
	n.level = u(8);
	id = ue();
	if (id > 31)
		return -1;
	n.chroma_format = 1;
	flat(n.list4, n.list8);
	if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
	    profile == 83 || profile == 86 || profile == 118 || profile == 128) {
		n.chroma_format = ue();
		if (n.chroma_format == 3)
			u(1);
		if (ue() | ue())		/* more than 8 bits */
			return -1;
		u(1);
		n.scaling = u(1);
		if (n.scaling)
			scaling_lists(n.list4, n.list8, n.chroma_format == 3 ? 6 : 2, default4, default8);
	}
	n.log2_frame_num = ue() + 4;
	n.poc_type = ue();
	if (n.poc_type == 0) {
		n.log2_poc_lsb = ue() + 4;
	} else if (n.poc_type == 1) {
		n.delta_poc_zero = u(1);
		n.poc_non_ref = se();
		n.poc_bottom = se();
		n.poc_cycle = ue();
		for (i = 0; i < n.poc_cycle; i++)
			n.poc_ref[i] = se();
	}
	n.num_refs = ue();
	n.gaps = u(1);
	n.mb_w = ue() + 1;
	n.mb_h = ue() + 1;
	n.frame_only = u(1);
	if (!n.frame_only) {
		n.mb_h *= 2;
		n.mbaff = u(1);
	}
	n.direct8 = u(1);
	if (u(1)) {
		for (i = 0; i < 4; i++)
			c[i] = ue();
		n.crop[0] = 2 * c[0];
		n.crop[1] = 2 * c[1];
		n.crop[2] = (n.frame_only ? 2 : 4) * c[2];
		n.crop[3] = (n.frame_only ? 2 : 4) * c[3];
	}
	if (u(1))
		vui(&n);
	if (n.chroma_format > 1 || n.num_refs > 16 || n.mb_w > 256 || n.mb_h > 256 || n.log2_frame_num > 16 ||
	    n.log2_poc_lsb > 16 || n.poc_type > 2 || n.crop[0] + n.crop[1] >= 16 * n.mb_w || n.crop[2] + n.crop[3] >= 16 * n.mb_h)
		return -1;
	n.valid = 1;
	copy((u8 *)&sps[id], (u8 *)&n, sizeof(n));
	return id;
}

int parse_pps(void)
{
	static struct pps n;
	const struct sps *s;
	u32 id = ue(), i;

	zero(&n, sizeof(n));
	n.sps = ue();
	if (id > 255 || n.sps > 31)
		return -1;
	s = &sps[n.sps];
	n.cabac = u(1);
	n.bottom_poc = u(1);
	if (ue())				/* slice groups */
		return -1;
	n.refs[0] = ue() + 1;
	n.refs[1] = ue() + 1;
	n.weighted = u(1);
	n.bipred = u(2);
	n.qp = 26 + se();
	se();
	n.cb_qp = n.cr_qp = se();
	n.deblock = u(1);
	n.constrained = u(1);
	n.redundant = u(1);
	copy(n.list4[0], s->list4[0], 96);
	copy(n.list8[0], s->list8[0], 128);
	if (more_data()) {
		n.t8x8 = u(1);
		n.scaling = u(1);
		if (n.scaling) {
			u8 f4[2][16], f8[2][64];

			for (i = 0; i < 2; i++) {
				copy(f4[i], s->scaling ? s->list4[3 * i] : default4[i], 16);
				copy(f8[i], s->scaling ? s->list8[i] : default8[i], 64);
			}
			scaling_lists(n.list4, n.list8, n.t8x8 ? 2 : 0, (const u8 (*)[16])f4,
				      (const u8 (*)[64])f8);
		}
		n.cr_qp = se();
	}
	n.valid = 1;
	copy((u8 *)&pps[id], (u8 *)&n, sizeof(n));
	return id;
}

static void weights(struct slice *s, u32 chroma)
{
	u32 l, i, c;

	s->wlog2[0] = at_most(7, ue());			/* more is not allowed */
	s->wlog2[1] = chroma ? at_most(7, ue()) : 0;
	for (l = 0; l < (s->type == 1 ? 2u : 1u); l++)
		for (i = 0; i < s->nref[l]; i++) {
			struct weight *w = s->w[l][i];

			for (c = 0; c < 3; c++) {
				w[c].w = 1 << s->wlog2[c > 0];
				w[c].o = 0;
			}
			if (u(1)) {
				w[0].w = se();
				w[0].o = se();
			}
			if (chroma && u(1))
				for (c = 1; c < 3; c++) {
					w[c].w = se();
					w[c].o = se();
				}
		}
}

int parse_slice(struct slice *s, int nal)
{
	const struct pps *p;
	const struct sps *q;
	u32 i, l, t;

	s->nal = nal & 31;
	s->ref_idc = nal >> 5 & 3;
	s->idr = s->nal == 5;
	s->first_mb = ue();
	t = ue() % 5;
	s->type = t == 3 ? 0 : t == 4 ? 2 : t;
	s->sp = t >= 3;
	t = ue();
	if (t > 255 || !pps[t].valid || !sps[pps[t].sps].valid || s->sp)
		return -1;
	s->pps = t;
	p = &pps[t];
	q = &sps[p->sps];
	s->frame_num = u(q->log2_frame_num);
	s->structure = FRAME;
	if (!q->frame_only && u(1))
		s->structure = u(1) ? BOTTOM : TOP;
	s->idr_id = s->idr ? ue() : 0;
	s->poc_lsb = 0;
	s->delta_bottom = s->delta_poc[0] = s->delta_poc[1] = 0;
	if (q->poc_type == 0) {
		s->poc_lsb = u(q->log2_poc_lsb);
		if (p->bottom_poc && s->structure == FRAME)
			s->delta_bottom = se();
	} else if (q->poc_type == 1 && !q->delta_poc_zero) {
		s->delta_poc[0] = se();
		if (p->bottom_poc && s->structure == FRAME)
			s->delta_poc[1] = se();
	}
	if (p->redundant && ue())
		return 1;			/* a redundant picture: leave it out */
	s->direct_spatial = s->type == 1 ? u(1) : 0;
	s->nref[0] = s->type == 2 ? 0 : p->refs[0];
	s->nref[1] = s->type == 1 ? p->refs[1] : 0;
	if (s->type != 2 && u(1)) {
		s->nref[0] = ue() + 1;
		if (s->type == 1)
			s->nref[1] = ue() + 1;
	}
	if (s->nref[0] > 32 || s->nref[1] > 32 || (s->type != 2 && !s->nref[0]) || (s->type == 1 && !s->nref[1]))
		return -1;			/* 0: was 256 */
	for (l = 0; l < 2; l++) {
		s->mod_n[l] = 0;
		if (s->type == 2 || (l && s->type != 1) || !u(1))
			continue;
		for (i = 0; i < 66; i++) {
			s->mod[l][i].op = ue();
			if (s->mod[l][i].op == 3)
				break;
			s->mod[l][i].v = ue();
		}
		s->mod_n[l] = i;
	}
	if ((p->weighted && s->type == 0) || (p->bipred == 1 && s->type == 1))
		weights(s, q->chroma_format != 0);
	s->mark_n = s->no_output = s->long_idr = s->adaptive = 0;
	if (s->ref_idc) {
		if (s->idr) {
			s->no_output = u(1);
			s->long_idr = u(1);
		} else if (u(1)) {
			s->adaptive = 1;
			for (i = 0; i < 66; i++) {
				u32 op = ue();

				if (!op)
					break;
				s->mark[i].op = op;
				s->mark[i].a = op == 5 ? 0 : ue();
				s->mark[i].b = op == 3 ? ue() : 0;
			}
			s->mark_n = i;
		}
	}
	s->cabac_init = p->cabac && s->type != 2 ? ue() : 0;
	s->qp = p->qp + se();
	s->deblock = 0;
	s->alpha = s->beta = 0;
	if (p->deblock) {
		s->deblock = ue();
		if (s->deblock != 1) {
			s->alpha = se();
			s->beta = se();
		}
	}
	return 0;
}
