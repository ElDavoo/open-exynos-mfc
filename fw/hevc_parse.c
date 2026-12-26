// SPDX-License-Identifier: MIT
/* The headers of HEVC: ITU-T H.265 clause 7.3 */
#include "hevc.h"

struct hsps *hsps;
struct hpps *hpps;

static void copy(void *d, const void *s, u32 n)
{
	volatile u8 *p = d;
	const u8 *q = s;

	while (n--)
		*p++ = *q++;
}
static void skip(u32 n)
{
	for (; n > 32; n -= 32)
		u(32);
	if (n)
		u(n);
}
static u32 log2up(u32 v)			/* Ceil(Log2(v)) */
{
	u32 n = 0;

	while (1u << n < v)
		n++;
	return n;
}

static void profile(u32 layers)
{
	u8 p[8], l[8];
	u32 i;

	skip(88);
	u(8);
	for (i = 0; i + 1 < layers; i++) {
		p[i] = u(1);
		l[i] = u(1);
	}
	if (layers > 1)
		for (i = layers - 1; i < 8; i++)
			u(2);
	for (i = 0; i + 1 < layers; i++) {
		if (p[i])
			skip(88);
		if (l[i])
			u(8);
	}
}

/* 7.3.7 and 7.4.8 */
static int ref_set(struct rps *r, const struct rps *all, u32 idx, u32 n)
{
	struct rps o;
	u32 i, k;

	zero(&o, sizeof(o));
	if (idx && u(1)) {
		u32 back = idx == n ? ue() + 1 : 1, sign, total;
		const struct rps *q;
		s32 delta;
		u8 used[HEVC_REFS + 1], use[HEVC_REFS + 1];

		if (back > idx)
			return -1;
		q = &all[idx - back];
		sign = u(1);
		delta = ue() + 1;
		if (sign)
			delta = -delta;
		total = q->neg + q->pos;
		for (i = 0; i <= total; i++) {
			used[i] = u(1);
			use[i] = 1;
			if (!used[i])
				use[i] = u(1);
		}
		k = 0;
		for (i = q->pos; i-- > 0;) {
			s32 d = q->delta[q->neg + i] + delta;

			if (d < 0 && use[q->neg + i] && k < HEVC_REFS) {
				o.delta[k] = d;
				o.used[k++] = used[q->neg + i];
			}
		}
		if (delta < 0 && use[total] && k < HEVC_REFS) {
			o.delta[k] = delta;
			o.used[k++] = used[total];
		}
		for (i = 0; i < q->neg; i++) {
			s32 d = q->delta[i] + delta;

			if (d < 0 && use[i] && k < HEVC_REFS) {
				o.delta[k] = d;
				o.used[k++] = used[i];
			}
		}
		o.neg = k;
		for (i = q->neg; i-- > 0;) {
			s32 d = q->delta[i] + delta;

			if (d > 0 && use[i] && k < HEVC_REFS) {
				o.delta[k] = d;
				o.used[k++] = used[i];
			}
		}
		if (delta > 0 && use[total] && k < HEVC_REFS) {
			o.delta[k] = delta;
			o.used[k++] = used[total];
		}
		for (i = 0; i < q->pos; i++) {
			s32 d = q->delta[q->neg + i] + delta;

			if (d > 0 && use[q->neg + i] && k < HEVC_REFS) {
				o.delta[k] = d;
				o.used[k++] = used[q->neg + i];
			}
		}
		o.pos = k - o.neg;
	} else {
		u32 a = ue(), b = ue();
		s32 d = 0;

		if (a > HEVC_REFS || b > HEVC_REFS - a)
			return -1;
		o.neg = a;
		o.pos = b;
		for (i = 0; i < a; i++) {
			d -= ue() + 1;
			o.delta[i] = d;
			o.used[i] = u(1);
		}
		for (d = 0; i < a + b; i++) {
			d += ue() + 1;
			o.delta[i] = d;
			o.used[i] = u(1);
		}
	}
	copy(r, &o, sizeof(o));
	return 0;
}

/* table 7-6, in the order of the scan */
static const u8 intra8[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18, 17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21, 24, 22, 22, 24,
	24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31, 29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115
};
static const u8 inter8[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20, 24, 24, 24, 24,
	24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28, 28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91
};
static u8 *list_of(struct lists *l, u32 size, u32 m)
{
	return size == 0 ? l->l4[m] : size == 1 ? l->l8[m] : size == 2 ? l->l16[m] : l->l32[m];
}
static void default_list(struct lists *l, u32 size, u32 m)
{
	u8 *d = list_of(l, size, m);
	u32 i;

	for (i = 0; i < (size ? 64 : 16); i++)
		((volatile u8 *)d)[i] = !size ? 16 : (size == 3 ? m : m >= 3) ? inter8[i] : intra8[i];
	if (size == 2)
		l->dc16[m] = 16;
	if (size == 3)
		l->dc32[m] = 16;
}
static void default_lists(struct lists *l)
{
	u32 s, m;

	for (s = 0; s < 4; s++)
		for (m = 0; m < (s == 3 ? 2 : 6); m++)
			default_list(l, s, m);
}
static void scaling_lists(struct lists *l)
{
	u32 s, m, i;

	for (s = 0; s < 4; s++)
		for (m = 0; m < (s == 3 ? 2 : 6); m++) {
			u8 *d = list_of(l, s, m);

			if (!u(1)) {
				u32 back = ue();

				if (!back || back > m) {
					default_list(l, s, m);
				} else {
					copy(d, list_of(l, s, m - back), s ? 64 : 16);
					if (s == 2)
						l->dc16[m] = l->dc16[m - back];
					if (s == 3)
						l->dc32[m] = l->dc32[m - back];
				}
			} else {
				s32 v = 8;

				if (s > 1) {
					v = se() + 8;
					if (s == 2)
						l->dc16[m] = v;
					else
						l->dc32[m] = v;
				}
				for (i = 0; i < (s ? 64 : 16); i++) {
					v = (v + se() + 256) & 255;
					d[i] = v;
				}
			}
		}
}

int hevc_sps(void)
{
	static struct hsps n;
	u32 layers, id, i, all, sx, sy;

	zero(&n, sizeof(n));
	u(4);
	layers = u(3) + 1;
	u(1);
	profile(layers);
	id = ue();
	if (id > 15)
		return -1;
	n.chroma = ue();
	if (n.chroma == 3)
		u(1);
	n.w = ue();
	n.h = ue();
	sx = n.chroma == 1 || n.chroma == 2 ? 2 : 1;
	sy = n.chroma == 1 ? 2 : 1;
	if (u(1)) {
		n.crop[0] = sx * ue();
		n.crop[1] = sx * ue();
		n.crop[2] = sy * ue();
		n.crop[3] = sy * ue();
	}
	n.depth_y = 8 + ue();
	n.depth_c = 8 + ue();
	n.log2_poc_lsb = 4 + ue();
	all = u(1);
	for (i = all ? 0 : layers - 1; i < layers; i++) {
		n.dpb = ue() + 1;
		n.reorder = ue();
		n.latency = ue();
	}
	n.min_cb = 3 + ue();
	n.ctb = n.min_cb + ue();
	n.min_tb = 2 + ue();
	n.max_tb = n.min_tb + ue();
	n.depth_inter = ue();
	n.depth_intra = ue();
	n.scaling = u(1);
	if (n.scaling) {
		default_lists(&n.lists);
		n.scaling_data = u(1);
		if (n.scaling_data)
			scaling_lists(&n.lists);
	}
	n.amp = u(1);
	n.sao = u(1);
	n.pcm = u(1);
	if (n.pcm) {
		n.pcm_y = u(4) + 1;
		n.pcm_c = u(4) + 1;
		n.pcm_min = 3 + ue();
		n.pcm_max = n.pcm_min + ue();
		n.pcm_no_filter = u(1);
	}
	n.n_rps = ue();
	if (n.n_rps > 64)
		return -1;
	for (i = 0; i < n.n_rps; i++)
		if (ref_set(&n.rps[i], n.rps, i, n.n_rps))
			return -1;
	n.long_term = u(1);
	if (n.long_term) {
		n.n_lt = ue();
		if (n.n_lt > 32)
			return -1;
		for (i = 0; i < n.n_lt; i++) {
			n.lt_poc[i] = u(n.log2_poc_lsb);
			n.lt_used[i] = u(1);
		}
	}
	n.tmvp = u(1);
	n.strong = u(1);
	/* 7.4.3.2.1 and A.4: anything else is damaged, and further on it would be used for shifts and addresses */
	if (n.log2_poc_lsb > 16 || n.ctb < 4 || n.ctb > 6 || n.min_cb > n.ctb || n.max_tb > 5 || n.min_tb > n.max_tb || n.dpb > 16 ||
	    !n.w || !n.h || n.w > 16888 || n.h > 16888 || (u32)n.w * n.h > 35651584 || n.crop[0] >= n.w || n.crop[1] >= n.w - n.crop[0] ||
	    n.crop[2] >= n.h || n.crop[3] >= n.h - n.crop[2])
		return -1;
	n.valid = 1;
	copy(&hsps[id], &n, sizeof(n));
	return id;
}

int hevc_pps(void)
{
	static struct hpps n;
	u32 id, i;

	zero(&n, sizeof(n));
	id = ue();
	if (id > 63)
		return -1;
	n.sps = ue();
	if (n.sps > 15)
		return -1;
	n.dependent = u(1);
	n.output_flag = u(1);
	n.extra_bits = u(3);
	n.sign_hiding = u(1);
	n.cabac_init = u(1);
	n.nref[0] = ue() + 1;
	n.nref[1] = ue() + 1;
	n.qp = 26 + se();
	n.constrained = u(1);
	n.tskip = u(1);
	n.cu_qp_delta = u(1);
	if (n.cu_qp_delta)
		n.qp_delta_depth = ue();
	n.cb = se();
	n.cr = se();
	n.slice_chroma = u(1);
	n.weighted = u(1);
	n.bipred = u(1);
	n.bypass = u(1);
	n.tiles = u(1);
	n.wpp = u(1);
	n.cols = n.rows = 1;
	n.uniform = n.across_tiles = 1;
	if (n.tiles) {
		n.cols = ue() + 1;
		n.rows = ue() + 1;
		if (n.cols > 20 || n.rows > 22)
			return -1;
		n.uniform = u(1);
		if (!n.uniform) {
			for (i = 0; i + 1 < n.cols; i++)
				n.col[i] = ue() + 1;
			for (i = 0; i + 1 < n.rows; i++)
				n.row[i] = ue() + 1;
		}
		n.across_tiles = u(1);
	}
	n.across_slices = u(1);
	n.db_control = u(1);
	if (n.db_control) {
		n.db_override = u(1);
		n.db_off = u(1);
		if (!n.db_off) {
			n.beta = 2 * se();
			n.tc = 2 * se();
		}
	}
	n.scaling_data = u(1);
	if (n.scaling_data) {
		default_lists(&n.lists);
		scaling_lists(&n.lists);
	}
	n.mod_present = u(1);
	n.par_merge = ue() + 2;
	n.extension = u(1);
	n.valid = 1;
	copy(&hpps[id], &n, sizeof(n));
	return id;
}

/* 7.3.6.3 */
static void weights(struct hslice *s, const struct hsps *q)
{
	u32 l, i, c;

	s->wlog2[0] = at_most(7, ue());			/* more is not allowed */
	if (q->chroma)
		s->wlog2[1] = at_most(7, (u32)(s->wlog2[0] + se()));
	for (l = 0; l < (s->type ? 1 : 2); l++) {
		u8 y[16], uv[16];

		for (i = 0; i < s->nref[l]; i++)
			y[i] = u(1);
		for (i = 0; i < s->nref[l]; i++)
			uv[i] = q->chroma ? u(1) : 0;
		for (i = 0; i < s->nref[l]; i++) {
			s->w[l][i][0].w = 1 << s->wlog2[0];
			s->w[l][i][0].o = 0;
			if (y[i]) {
				s->w[l][i][0].w += se();
				s->w[l][i][0].o = se();
			}
			for (c = 1; c < 3; c++) {
				s->w[l][i][c].w = 1 << s->wlog2[1];
				s->w[l][i][c].o = 0;
				if (uv[i]) {
					s32 d, o;

					s->w[l][i][c].w += se();
					d = se();
					o = 128 + d - (128 * s->w[l][i][c].w >> s->wlog2[1]);
					s->w[l][i][c].o = o < -128 ? -128 : o > 127 ? 127 : o;
				}
			}
		}
	}
}

/* Without dependent slices everything is read anew; a dependent one keeps the values of the slice before */
int hevc_slice(struct hslice *s, u32 nal, u32 tid)
{
	const struct hpps *p;
	const struct hsps *q;
	u32 first = u(1), no_out = 0, id, dep = 0, addr = 0, i;

	if (IRAP(nal))
		no_out = u(1);
	id = ue();
	if (id > 63 || !hpps[id].valid || !hsps[hpps[id].sps].valid)
		return -1;
	p = &hpps[id];
	q = &hsps[p->sps];
	if (!first) {
		u32 c = (1u << q->ctb) - 1, w = (q->w + c) >> q->ctb, h = (q->h + c) >> q->ctb;

		if (p->dependent)
			dep = u(1);
		i = log2up(w * h);
		addr = i ? u(i) : 0;
		if (addr >= w * h)
			return -1;
	}
	if (dep && !s->whole)
		return -1;
	if (!dep)
		zero(s, sizeof(*s));
	s->whole = 0;
	s->first = first;
	s->no_output = no_out;
	s->pps = id;
	s->dependent = dep;
	s->addr = addr;
	s->nal = nal;
	s->tid = tid;
	if (!dep) {
		skip(p->extra_bits);
		s->type = ue();
		s->output = p->output_flag ? u(1) : 1;
		if (!IDR(nal)) {
			s->poc_lsb = u(q->log2_poc_lsb);
			if (!u(1)) {
				if (ref_set(&s->st, q->rps, q->n_rps, q->n_rps))
					return -1;
			} else {
				i = q->n_rps > 1 ? log2up(q->n_rps) : 0;
				s->idx = i ? u(i) : 0;
				copy(&s->st, &q->rps[s->idx], sizeof(s->st));
			}
			if (q->long_term) {
				u32 a = q->n_lt ? ue() : 0, b = ue(), delta = 0;

				if (a + b > 32)
					return -1;
				s->n_lt = a + b;
				for (i = 0; i < a + b; i++) {
					if (i < a) {
						u32 k = q->n_lt > 1 ? u(log2up(q->n_lt)) : 0;

						s->lt_poc[i] = q->lt_poc[k];
						s->lt_used[i] = q->lt_used[k];
					} else {
						s->lt_poc[i] = u(q->log2_poc_lsb);
						s->lt_used[i] = u(1);
					}
					s->lt_msb[i] = u(1);
					if (i == a)
						delta = 0;
					if (s->lt_msb[i])
						delta += ue();
					s->lt_delta[i] = delta;
				}
			}
			if (q->tmvp)
				s->tmvp = u(1);
		}
		for (i = 0; i < (u32)s->st.neg + s->st.pos; i++)
			s->total += s->st.used[i];
		for (i = 0; i < s->n_lt; i++)
			s->total += s->lt_used[i];
		if (q->sao) {
			s->sao_y = u(1);
			if (q->chroma)
				s->sao_c = u(1);
		}
		s->col_l0 = 1;
		if (s->type != 2) {
			s->nref[0] = p->nref[0];
			s->nref[1] = s->type == 0 ? p->nref[1] : 0;
			if (u(1)) {
				s->nref[0] = ue() + 1;
				if (s->type == 0)
					s->nref[1] = ue() + 1;
			}
			if (s->nref[0] > 16 || s->nref[1] > 16 || !s->nref[0] || (s->type == 0 && !s->nref[1]))
				return -1;		/* 0: was 256 */
			if (p->mod_present && s->total > 1) {
				u32 l, n = log2up(s->total);

				for (l = 0; l < (s->type == 0 ? 2 : 1); l++) {
					s->mod[l] = u(1);
					for (i = 0; s->mod[l] && i < s->nref[l]; i++)
						s->mod_e[l][i] = u(n);
				}
			}
			if (s->type == 0)
				s->mvd_zero = u(1);
			if (p->cabac_init)
				s->cabac_init = u(1);
			if (s->tmvp) {
				if (s->type == 0)
					s->col_l0 = u(1);
				if (s->nref[!s->col_l0] > 1)
					s->col_ref = ue();
				if (s->col_ref >= s->nref[!s->col_l0])
					return -1;
			}
			if ((p->weighted && s->type == 1) || (p->bipred && s->type == 0))
				weights(s, q);
			s->merge = 5 - ue();
		}
		s->qp = p->qp + se();
		if (p->slice_chroma) {
			s->cb = se();
			s->cr = se();
		}
		if (p->db_override)
			s->db_override = u(1);
		s->db_off = p->db_off;
		s->beta = p->beta;
		s->tc = p->tc;
		if (s->db_override) {
			s->db_off = u(1);
			if (!s->db_off) {
				s->beta = 2 * se();
				s->tc = 2 * se();
			}
		}
		s->across = p->across_slices;
		if (p->across_slices && (s->sao_y || s->sao_c || !s->db_off))
			s->across = u(1);
	}
	s->entries = 0;
	if (p->tiles || p->wpp) {
		s->entries = ue();
		if (s->entries) {
			u32 n = ue();

			/* 7.4.7.1: at most one for each tile and row of blocks, 1 to 32 bits */
			if (s->entries > 22 * 270 || n > 31)
				return -1;
			for (i = 0; i < s->entries; i++)
				u(n + 1);
		}
	}
	if (p->extension) {
		u32 n = ue();

		if (n > 256)
			return -1;
		for (i = 0; i < n; i++)
			u(8);
	}
	/* byte_alignment(): the decoder goes on at the next whole byte, so the 1 has to be taken */
	u(1);
	s->whole = 1;
	return 0;
}
