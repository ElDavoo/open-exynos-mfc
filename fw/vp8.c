// SPDX-License-Identifier: MIT
/*
 * VP8 (RFC 6386). The headers are read with the hardware's arithmetic decoder,
 * which has the tables of probabilities as well: the saved ones lie in the work
 * memory, the hardware loads and stores them on command.
 */
#include "hw.h"

#define MAX_BUFS	32

/* ---- readers ---- */
#define RAW_BITS(n)	RD(0x3700 + 4 * (n))	/* the part of the header that is not coded */
#define BOOL_CMD	0x29f8			/* probability << 4 | number of bits */
#define BOOL_VALUE	0x2994
#define PROB_TABLE	0x29a0
#define PROB_INDEX	0x29a4
#define PROB_VALUE	0x29a8
enum { T_SEGMENT = 1, T_SKIP = 2, T_Y = 7, T_UV = 8, T_MV = 10, T_INTRA = 11, T_LAST = 12, T_GOLDEN = 13 };

static struct {
	u32 key, version, show, first, w, h;
	u32 color, clamp;
	u32 seg, seg_map, seg_data, seg_abs, seg_q[4], seg_lf[4], seg_p[3];
	u32 filter, level, sharp;
	u32 adj, ref_lf[4], mode_lf[4];
	u32 parts, qi, dq[5];
	u32 golden, alt, to_golden, to_alt, bias_golden, bias_alt, keep, last;
	u32 skip, p_skip, p_intra, p_last, p_golden;
} f;

static struct probs { u8 y[4], uv[3], mv[2][19]; } prob;
static u32 configured, conf_w, conf_h, w_mb, h_mb, started, used;
static u32 n_bufs, stride[2], scratch, luma[MAX_BUFS], chroma[MAX_BUFS];
static int ref[3];				/* last, golden, alternative: number of the buffer */
static int shown;

static u32 wait_for(u32 reg)
{
	u32 v, n = WAIT;

	do
		v = RD(reg);
	while (!v && --n);
	return v;
}
static u32 coded(u32 p, u32 n)
{
	WR(BOOL_CMD, p << 4 | n);
	return RD(BOOL_VALUE);
}
static u32 bits(u32 n) { return coded(128, n); }
static u32 with_sign(u32 n)			/* the value of a flagged field, 0 without */
{
	u32 v;

	if (!bits(1))
		return 0;
	v = bits(n);
	return bits(1) ? 0u - v : v;
}
/* the tables of the coefficients: 0 load, 1 store */
static void probabilities(u32 store)
{
	WR(0x296c, store);
	WR(0x2970, 1);
	wait_for(0x2974);
}

static void open_input(void)
{
	u32 a = RD(0xf5b0), size = RD(0xf5d0);

	stream_open_raw(a + RD(0xf5c0), a + RD(0xf5b4), size);
	WR(0x3600, 1);
	while (RD(0x3634))
		;
	WR(0x3624, 0);
	WR(0x3620, size);
	WR(0x3610, a + RD(0xf5c0));
	WR(0x3600, 2);
	while (RD(0x3634))
		;
	WR(0x3608, 0);
	WR(0x3608, 1);
	WR(0x3608, 2);
	wait_for(0x3668);
}

/* 9.1: 3 bytes, 10 with a key picture. 0 if it is one of VP8 */
static int frame_tag(void)
{
	u32 t = RAW_BITS(24), b0 = t >> 16;

	f.key = !(b0 & 1);
	f.version = b0 >> 1 & 7;
	f.show = b0 >> 4 & 1;
	f.first = b0 >> 5 | (t >> 8 & 255) << 3 | (t & 255) << 11;
	if (f.key) {
		u32 a = RAW_BITS(8), b = RAW_BITS(8), c = RAW_BITS(8);

		if (a != 0x9d || b != 1 || c != 0x2a)
			return -1;
		a = RAW_BITS(16);
		b = RAW_BITS(16);
		f.w = (a >> 8 | a << 8) & 0x3fff;
		f.h = (b >> 8 | b << 8) & 0x3fff;
		if (!f.w || !f.h)
			return -1;
	}
	return f.version > 3 ? -1 : 0;
}

struct layout { u32 seg, probs, filter, line, end; };
static struct layout work_layout(void)
{
	struct layout m;

	m.seg = 32 * w_mb + 32;				/* numbers of the segments, 128 bytes for each row */
	m.probs = m.seg + 128 * h_mb;
	m.filter = m.probs + 2048;
	m.line = m.filter + 32 * w_mb;
	m.end = (m.line + 512 * w_mb + 2048 + 255) & ~255u;
	return m;
}

static const struct probs initial = {
	{ 112, 86, 140, 37 }, { 162, 101, 204 },
	{ { 162, 128, 225, 146, 172, 147, 214, 39, 156, 128, 129, 132, 75, 145, 178, 206, 239, 254, 254 },
	  { 164, 128, 204, 170, 119, 235, 140, 230, 228, 128, 130, 130, 74, 148, 180, 203, 236, 254, 254 } }
};
static const u8 mv_update[2][19] = {
	{ 237, 246, 253, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 250, 250, 252, 254, 254 },
	{ 231, 243, 245, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 251, 251, 254, 254, 254 }
};
static void copy(void *to, const void *from, u32 n)
{
	volatile u8 *d = to;
	const u8 *s = from;

	while (n--)
		*d++ = *s++;
}

/* 9.2 to 9.11 */
static void frame_header(void)
{
	struct probs saved;
	u32 i, k;

	WR(0x2000, 0);
	WR(0x2004, CORE_VP8);
	WR(0x2960, scratch + work_layout().probs);
	WR(0x2964, 0);
	WR(0x2980, 1);
	if (f.key) {
		WR(0x2968, 1);				/* the initial values */
		copy(&prob, &initial, sizeof(prob));
		f.color = bits(1);
		f.clamp = bits(1);
		/* all that stays from picture to picture begins anew */
		f.seg = f.seg_abs = f.adj = f.bias_golden = f.bias_alt = 0;
		for (i = 0; i < 4; i++)
			f.seg_q[i] = f.seg_lf[i] = f.ref_lf[i] = f.mode_lf[i] = 0;
	} else {
		probabilities(0);
	}
	f.seg = bits(1);
	f.seg_map = f.seg_data = 0;
	if (f.seg) {
		f.seg_map = bits(1);
		f.seg_data = bits(1);
		if (f.seg_data) {
			f.seg_abs = bits(1);
			for (i = 0; i < 4; i++)
				f.seg_q[i] = with_sign(7);
			for (i = 0; i < 4; i++)
				f.seg_lf[i] = with_sign(6);
		}
		if (f.seg_map)
			for (i = 0; i < 3; i++) {
				f.seg_p[i] = bits(1) ? bits(8) : 255;
				WR(PROB_TABLE, T_SEGMENT);
				WR(PROB_INDEX, i);
				WR(PROB_VALUE, f.seg_p[i]);
			}
	}
	f.filter = bits(1);
	f.level = bits(6);
	f.sharp = bits(3);
	f.adj = bits(1);
	if (f.adj && bits(1)) {
		for (i = 0; i < 8; i++)
			if (bits(1)) {
				u32 v = bits(6);

				*(i < 4 ? &f.ref_lf[i] : &f.mode_lf[i - 4]) = bits(1) ? 0u - v : v;
			}
	}
	f.parts = bits(2);
	f.qi = bits(7);
	for (i = 0; i < 5; i++)
		f.dq[i] = with_sign(4);
	f.golden = f.alt = f.last = 1;
	f.to_golden = f.to_alt = 0;
	if (!f.key) {
		f.golden = bits(1);
		f.alt = bits(1);
		if (!f.golden)
			f.to_golden = bits(2);
		if (!f.alt)
			f.to_alt = bits(2);
		f.bias_golden = bits(1);
		f.bias_alt = bits(1);
	}
	f.keep = bits(1);
	copy(&saved, &prob, sizeof(prob));
	if (!f.keep)
		probabilities(1);			/* the changes are for this picture only */
	if (!f.key)
		f.last = bits(1);
	WR(0x2998, 1);					/* 13.4: the hardware reads the changes itself */
	wait_for(0x299c);
	f.skip = bits(1);
	f.p_skip = f.skip ? bits(8) : 0;
	WR(PROB_TABLE, T_SKIP);
	WR(PROB_VALUE, f.p_skip);
	if (!f.key) {
		f.p_intra = bits(8);
		f.p_last = bits(8);
		f.p_golden = bits(8);
		WR(PROB_TABLE, T_INTRA);
		WR(PROB_VALUE, f.p_intra);
		WR(PROB_TABLE, T_LAST);
		WR(PROB_VALUE, f.p_last);
		WR(PROB_TABLE, T_GOLDEN);
		WR(PROB_VALUE, f.p_golden);
		if (bits(1))
			for (i = 0; i < 4; i++)
				prob.y[i] = bits(8);
		if (bits(1))
			for (i = 0; i < 3; i++)
				prob.uv[i] = bits(8);
		for (k = 0; k < 2; k++)
			for (i = 0; i < 19; i++)
				if (coded(mv_update[k][i], 1)) {
					u32 v = bits(7);

					prob.mv[k][i] = v ? v << 1 : 1;
				}
		WR(PROB_TABLE, T_Y);
		for (i = 0; i < 4; i++) {
			WR(PROB_INDEX, i);
			WR(PROB_VALUE, prob.y[i]);
		}
		WR(PROB_TABLE, T_UV);
		for (i = 0; i < 3; i++) {
			WR(PROB_INDEX, i);
			WR(PROB_VALUE, prob.uv[i]);
		}
		WR(PROB_TABLE, T_MV);
		for (k = 0; k < 2; k++)
			for (i = 0; i < 19; i++) {
				WR(PROB_INDEX, k << 5 | i);
				WR(PROB_VALUE, prob.mv[k][i]);
			}
	}
	if (f.keep)
		probabilities(1);
	else
		copy(&prob, &saved, sizeof(prob));
}

static void picture_registers(int buf)
{
	struct layout m = work_layout();
	u32 i, small = w_mb * h_mb <= 1620;
	static const u16 same[] = { 0x1000, 0x2000, 0x8000, 0x9000, 0x6000 };

	for (i = 0; i < sizeof(same) / 2; i++) {
		WR(same[i], 0);
		WR(same[i] + 4, CORE_VP8);
		WR(same[i] + 8, f.version);
		WR(same[i] + 0xc, w_mb);
		WR(same[i] + 0x10, h_mb);
		WR(same[i] + 0x14, !f.key);
	}
	WR(0x20fc, small);
	WR(0x52cc, small);
	WR(0x5acc, small);
	WR(0x80fc, small);
	WR(0xb088, small);
	WR(0x6074, small);
	WR(0xb084, !small);
	WR(0x2020, scratch);
	WR(0x2024, 0);
	WR(0x2954, scratch + m.seg);
	WR(0x2958, 0);
	WR(0x2960, scratch + m.probs);
	WR(0x2964, 0);
	WR(0xb00c, w_mb);
	WR(0xb0a0, 16 * w_mb);
	WR(0xb0a4, 16 * h_mb);
	WR(0xb0a8, h_mb);
	WR(0xb01c, scratch + m.filter);
	WR(0xb020, 0);
	WR(0x9050, 0xffffffff);
	WR(0x9054, 0);
	WR(0x9030, 16 * w_mb);
	WR(0x9034, 16 * h_mb);
	WR(0x9038, 1);
	WR(0xa00c, 0);
	WR(0xa084, stride[0]);
	WR(0xa088, stride[1]);
	WR(0x6050, scratch + m.line);
	WR(0x6054, 0);
	WR(0x6028, 0);
	WR(0x602c, stride[0]);
	WR(0x6030, stride[1]);
	WR(0x6038, luma[buf]);
	WR(0x603c, chroma[buf]);
	WR(0x6044, 1);
	WR(0x6048, RD(0xf020) & 1);
	for (i = 0; i < 4; i++) {
		int b = i && !f.key ? ref[i - 1] : buf;

		WR(0xa100 + 4 * i, luma[b]);
		WR(0xa180 + 4 * i, chroma[b]);
	}
	WR(0x102c, 1);
}

static u32 pack(const u32 *v) { return (v[0] & 255) | (v[1] & 255) << 8 | (v[2] & 255) << 16 | v[3] << 24; }

/* the values of the header */
static void header_registers(void)
{
	u32 i;

	WR(0x2900, f.key);
	WR(0x2904, f.version);
	WR(0x2908, f.parts);
	WR(0x290c, f.seg_map);
	WR(0x2910, f.seg);
	WR(0x2914, f.seg_abs);
	WR(0x2918, f.skip);
	WR(0x2920, 0);				/* sign bias: last, golden, alternative */
	WR(0x2924, f.bias_golden);
	WR(0x2928, f.bias_alt);
	WR(0x292c, f.qi);
	for (i = 0; i < 5; i++)
		WR(0x2930 + 4 * i, f.dq[i]);
	for (i = 0; i < 4; i++)
		WR(0x2944 + 4 * i, f.seg_q[i]);
	WR(0x295c, f.key);
	WR(0x29fc, 0x800);

	WR(0x60a0, f.seg);
	WR(0x60a4, f.seg_abs);
	WR(0x60a8, f.filter);
	WR(0x60ac, f.level);
	WR(0x60b0, f.sharp);
	WR(0x60b4, f.adj);
	WR(0x60b8, pack(f.seg_lf));
	WR(0x60bc, pack(f.ref_lf));
	WR(0x60c0, pack(f.mode_lf));
}

#ifdef SIM
#include <stdio.h>
static void dump(void)
{
	u32 i;

	printf("H");
#define D(n) printf(" " #n "=%d", (int)f.n)
#define A(n, c) for (i = 0; i < c; i++) printf(" " #n "%u=%d", i, (int)f.n[i])
	D(key); D(version); D(show); D(first); D(color); D(clamp); D(seg); D(seg_map); D(seg_data); D(seg_abs); D(filter); D(level); D(sharp); D(adj);
	D(parts); D(qi); D(golden); D(alt); D(to_golden); D(to_alt); D(bias_golden); D(bias_alt); D(keep); D(last); D(skip); D(p_skip); D(p_intra); D(p_last); D(p_golden);
	A(seg_q, 4); A(seg_lf, 4); A(seg_p, 3); A(ref_lf, 4); A(mode_lf, 4); A(dq, 5);
	printf(" w_mb=%u h_mb=%u\n", w_mb, h_mb);
}
#endif

static int free_buf(void)
{
	u32 avail = RD(0xf5bc);
	int b;

	for (b = 0; b < (int)n_bufs; b++)
		if (avail >> b & 1 && !(used && (b == ref[0] || b == ref[1] || b == ref[2])))
			return b;
	return -1;
}

static void show(int buf, u32 decoded)
{
	/* the driver looks at the cropping with H.264 only: the size as it is shown */
	WR(0xf600, conf_w);
	WR(0xf604, conf_h);
	WR(0xf61c, 0);
	WR(0xf620, 0);
	if (buf >= 0) {
		WR(0xf60c, luma[buf]);
		WR(0xf610, chroma[buf]);
		WR(0xf618, f.key ? 1 : 2);
	}
	WR(0xf608, buf >= 0 ? (decoded ? 1 : 2) : decoded ? 0 : 3);
}

int vp8_open(void *memory)
{
	(void)memory;
	configured = 0;
	vp8_flush();
	return 0;
}
void vp8_flush(void) { shown = -1; }
void vp8_close(void) { configured = 0; }

static void set_size(void)
{
	conf_w = f.w;
	conf_h = f.h;
	w_mb = (f.w + 15) >> 4;
	h_mb = (f.h + 15) >> 4;
}

int vp8_header(void)
{
	core_reset();
	core_clear(CORE_VP8, 0);
	open_input();
	if (frame_tag() || !f.key)
		return ERR_NO_SEQ_HEADER;
	set_size();
	started = used = 0;
	show(-1, 1);
	WR(0xf664, 10);
	WR(0xf0f0, 5);				/* three references, the new one, the one shown */
	WR(0xf100, 0);
	WR(0xf0f4, 256 * w_mb * h_mb + 64);
	WR(0xf0f8, 128 * w_mb * h_mb + 64);
	WR(0xf104, 1);
	WR(0xf108, work_layout().end);
	return 0;
}

int vp8_buffers(void)
{
	u32 i;

	n_bufs = RD(0xf130);
	if (n_bufs > MAX_BUFS || n_bufs < 4)
		return ERR_UNSUPPORTED;
	stride[0] = RD(0xf138);
	stride[1] = RD(0xf13c);
	scratch = RD(0xf560);
	for (i = 0; i < n_bufs; i++) {
		luma[i] = RD(0xf160 + 4 * i);
		chroma[i] = RD(0xf260 + 4 * i);
	}
	configured = 1;
	return 0;
}

static int nothing(u32 status)
{
	show(-1, 0);
	WR(0xf608, status);
	WR(0xf644, 3);
	WR(0xf654, 0);
	WR(0xf664, 0);
	return 0;
}

/*
 * 9.5: with several partitions the rows of macroblocks take turns. The decoder
 * stops after each row, and the stream unit is switched to the next partition.
 */
#define ROW_DONE	0x1134
#define ROW_NEXT	0x1130
static u32 block_number(void)
{
	u32 at = RD(NEXT_BLOCK);

	return (at >> 16) * w_mb + (at & 0xffff);
}
/* waits for the end of a row, and notes from which block on there was no more data. 0 if the core got stuck */
static u32 end_of_data;
static int row_done(u32 reg, u32 mask, u32 end)
{
	u32 n = CORE_IDLE, was = ~0u, at, out = ~0u, total = w_mb * h_mb;

	while (!(RD(reg) & mask) && --n) {
		at = block_number();
		if (at != was)
			n = CORE_IDLE;
		was = at;
		if (out == ~0u && stream_pos() > end + 16)	/* it reads ahead, up to 7 bytes in videos without faults */
			out = at;
	}
	if (!n)
		out = at_most(out, block_number());
	if (out < total) {
		end_of_data = at_most(end_of_data, out);
		conceal_add(out, n && reg == ROW_DONE ? at_most(total, (divide(out, w_mb) + 1) * w_mb) : total);
	}
	return n != 0;
}
static int decode(u32 first, u32 size)
{
	static u32 state[8][STREAM_STATE];
	u32 n = 1u << f.parts, pos[9], row, i;

	conceal_none();
	end_of_data = ~0u;
	stream_raw(first, 0, n);
	pos[0] = first + 3 * (n - 1);
	for (i = 1; i < n; i++) {
		u32 a = u(8), b = u(8), c = u(8);

		pos[i] = pos[i - 1] + (a | b << 8 | c << 16);
	}
	pos[n] = size;
	for (i = 0; i <= n; i++)
		pos[i] = at_most(size, pos[i]);
	WR(0x2040, 0);
	WR(0x204c, 0);
	WR(ROW_DONE, 0);
	core_start();
	for (row = 0; n > 1 && row + 1 < h_mb; row++) {
		u32 a = row & (n - 1), b = (row + 1) & (n - 1);

		if (!row_done(ROW_DONE, ~0u, pos[a + 1]))
			return -1;
		stream_save(state[a]);
		if (row + 1 < n)
			stream_raw(pos[b], b, n);
		else
			stream_load_state(state[b]);
		WR(ROW_DONE, 0);
		WR(ROW_NEXT, 1);
	}
	if (!row_done(IRQ_STATUS, IRQ_CORE, pos[(n > 1 ? row & (n - 1) : 0) + 1]))
		return -1;
	return core_finish(0) || end_of_data != ~0u;
}

int vp8_frame(int last)
{
	u32 size = RD(0xf5d0);
	int buf, err;

	if (!configured)
		return ERR_NO_SEQ_HEADER;
	if (last || !size)
		return nothing(3);
	core_reset();
	core_clear(CORE_VP8, 0);
	open_input();
	if (frame_tag() || (!f.key && !started)) {
		nothing(3);
		return ERR_INCOMPLETE_FRAME;
	}
	if (f.key && (f.w != conf_w || f.h != conf_h))
		return nothing(f.w * f.h < conf_w * conf_h ? 0x20 : 0x10);
	if (f.key)
		used = 0;
	buf = free_buf();
	if (buf < 0) {
		nothing(3);
		return ERR_UNSUPPORTED;
	}
	frame_header();
	picture_registers(buf);
	header_registers();
#ifdef SIM
	dump();
#endif
	err = decode((f.key ? 10 : 3) + f.first, size) ? ERR_WARNING : 0;
	if ((f.key ? 10 : 3) + f.first > size)		/* not even the modes of the blocks are there */
		conceal_add(0, w_mb * h_mb);
	if (started) {
		struct planes p = { { luma[buf], chroma[buf] }, { luma[ref[0]], chroma[ref[0]] }, { stride[0], stride[1] }, h_mb * 16, 0 };

		conceal(&p, 16, w_mb, h_mb, 0);
	}
	started = 1;
	/* 9.7, in the order of the reference decoder */
	if (f.key) {
		ref[0] = ref[1] = ref[2] = buf;
	} else {
		if (f.to_alt)
			ref[2] = ref[(f.to_alt - 1) & 1];
		if (f.to_golden)
			ref[1] = f.to_golden == 1 ? ref[0] : ref[2];
		if (f.golden)
			ref[1] = buf;
		if (f.alt)
			ref[2] = buf;
		if (f.last)
			ref[0] = buf;
	}
	used = 1;
	show(f.show ? buf : -1, 1);
	WR(0xf644, 1);
	WR(0xf648, luma[buf]);
	WR(0xf64c, chroma[buf]);
	WR(0xf654, f.key ? 1 : 2);
	WR(0xf664, size);
	return err;
}
