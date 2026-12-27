// SPDX-License-Identifier: MIT
/*
 * MPEG-2 (ISO/IEC 13818-2, Main profile: 4:2:0, frame and field pictures) and MPEG-1
 * (ISO/IEC 11172-2). The decoder core takes one slice at a time and needs no work memory.
 */
#include "hw.h"

#define MAX_BUFS	32
#define PEEK(n)		RD(0x3300 + 4 * (n))	/* the next bits, without taking them */

enum { PIC_I, PIC_P, PIC_B };
enum { TOP = 1, BOTTOM, FRAME };

static struct {
	/* sequence */
	u32 w, h, mpeg1, progressive, low_delay, chroma;
	/* picture */
	u32 type, f_code[2][2], full[2], dc, structure, top_first, frame_pred, conceal, linear, vlc, alt_scan;
} f;

static u8 intra[64], inter[64];			/* row by row */
static u32 configured, conf_w, conf_h, w_mb, h_mb, valid, started;
static u32 n_bufs, stride[2], luma[MAX_BUFS], chroma[MAX_BUFS];
static int ref[2], held;			/* past and future reference; a picture that waits for its turn */
static int half;				/* the picture whose second field is to come */
static u8 held_type, half_type, half_structure;
static u32 expect;				/* the macroblock that has to come next */

static const u8 zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* ---- headers ---- */
static void matrix(u8 *to)
{
	u32 i;

	for (i = 0; i < 64; i++)
		to[zigzag[i]] = u(8);
}
/* 6.2.2.1, 6.3.11: with the matrices that hold without others */
static void sequence(void)
{
	static const u8 standard[64] = {
		8, 16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34, 34, 38, 22, 22, 26, 27, 29, 34, 37, 40,
		22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32, 35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
	};
	u32 i;

	f.w = u(12);
	f.h = u(12);
	u(8);					/* shape, rate */
	u(18);
	u(12);					/* marker, buffer, constrained */
	for (i = 0; i < 64; i++) {
		intra[i] = standard[i];
		inter[i] = 16;
	}
	if (u(1))
		matrix(intra);
	if (u(1))
		matrix(inter);
	f.mpeg1 = f.progressive = f.chroma = 1;	/* until an extension follows */
	f.low_delay = 0;
	valid = f.w && f.h;
}
static void extension(void)
{
	u32 i;

	switch (u(4)) {
	case 1:					/* sequence */
		u(8);
		f.mpeg1 = 0;
		f.progressive = u(1);
		f.chroma = u(2);
		f.w = (f.w & 0xfff) | u(2) << 12;
		f.h = (f.h & 0xfff) | u(2) << 12;
		u(13);
		u(8);
		f.low_delay = u(1);
		break;
	case 3:					/* matrices */
		if (u(1))
			matrix(intra);
		if (u(1))
			matrix(inter);
		break;
	case 8:					/* picture */
		for (i = 0; i < 4; i++)
			f.f_code[i >> 1][i & 1] = u(4);
		f.dc = u(2);
		f.structure = u(2);
		f.top_first = u(1);
		f.frame_pred = u(1);
		f.conceal = u(1);
		f.linear = u(1);
		f.vlc = u(1);
		f.alt_scan = u(1);
		break;
	}
}
static void picture(void)
{
	u32 i, k;

	u(10);
	f.type = u(3) - 1;
	u(16);
	f.dc = f.conceal = f.linear = f.vlc = f.alt_scan = f.top_first = 0;
	f.structure = FRAME;
	f.frame_pred = 1;
	for (i = 0; i < 2; i++) {
		k = i < f.type && f.type <= PIC_B;
		f.full[i] = k ? u(1) : 0;
		f.f_code[i][0] = f.f_code[i][1] = k ? u(3) : 0;
	}
}
/* reads up to the first slice of a picture: its code (1 to 0xaf), or -1 */
static int next_picture(void)
{
	int unit, seen = 0;

	while ((unit = stream_next_nal()) >= 0) {
		if (unit == 0xb3) {
			sequence();
		} else if (unit == 0xb5 && valid) {
			extension();
		} else if (!unit) {
			picture();
			seen = 1;
		} else if (unit <= 0xaf && seen && valid) {
			return unit;
		}
	}
	return -1;
}

/* ---- registers ---- */
static void picture_registers(int buf)
{
	static const u16 same[] = { 0x1000, 0x2000, 0x8000, 0x9000, 0x6000 };
	u32 i, field = f.structure != FRAME, bottom = f.structure == BOTTOM, small = w_mb * h_mb <= 1620;

	for (i = 0; i < sizeof(same) / 2; i++) {
		WR(same[i], 0);
		WR(same[i] + 4, CORE_MPEG2);
		WR(same[i] + 8, f.mpeg1);
		WR(same[i] + 0xc, w_mb);
		WR(same[i] + 0x10, h_mb >> field);
		WR(same[i] + 0x14, f.type);
		if (i != 4)
			WR(same[i] + 0x18, field);
	}
	WR(0x101c, bottom);
	WR(0x1020, 0);
	WR(0x10e0, 0);
	WR(0x20fc, small);
	WR(0x52cc, small);
	WR(0x5acc, small);
	WR(0x80fc, small);
	WR(0xb088, small);
	WR(0x6074, small);
	WR(0xb084, !small);

	WR(0x201c, bottom);
	WR(0x2050, f.type == PIC_I);
	WR(0x2700, f.frame_pred);
	WR(0x2704, f.conceal);
	WR(0x2708, f.vlc);
	WR(0x270c, f.top_first);
	WR(0x2710, f.full[1] << 1 | f.full[0]);
	WR(0x2714, f.f_code[1][1] << 12 | f.f_code[1][0] << 8 | f.f_code[0][1] << 4 | f.f_code[0][0]);

	WR(0x8050, f.alt_scan);
	WR(0x8054, f.dc);
	WR(0x8058, f.linear);
	for (i = 0; i < 64; i++) {
		WR(0x8100 + 4 * i, intra[i]);
		WR(0x8200 + 4 * i, inter[i]);
	}
	WR(0xb000, 0);
	WR(0xb004, CORE_MPEG2);

	WR(0x901c, bottom);
	WR(0x9030, 16 * w_mb);
	WR(0x9034, 16 * (h_mb >> field));
	WR(0x9038, 0);
	WR(0x903c, 0);
	WR(0x9040, 0);
	WR(0x9044, 1);
	WR(0x9048, 2);
	WR(0x904c, 3);
	WR(0x9050, 0xffffffff);
	WR(0x9054, 0);
	WR(0x9058, 1);

	WR(0xa000, 0);
	WR(0xa00c, 0);
	WR(0xa084, stride[0]);
	WR(0xa088, stride[1]);
	WR(0xa08c, 0);
	for (i = 0; i < 4; i++) {		/* top field: past, future; bottom field: past, future */
		int r = f.type == PIC_B ? ref[i & 1] : ref[1];

		/* the second field can refer to the first one of the same picture */
		if (f.type == PIC_P && half >= 0 && i >> 1 == (f.structure == TOP))
			r = buf;
		if (f.type == PIC_I || r < 0)
			r = buf;
		WR(0xa100 + 4 * i, luma[r]);
		WR(0xa180 + 4 * i, chroma[r]);
		WR(0xa200 + 4 * i, 0);
	}

	WR(0x6018, 0);
	WR(0x601c, field);
	WR(0x6020, bottom);
	WR(0x6098, 1);
	WR(0x605c, 0);
	WR(0x602c, stride[0]);
	WR(0x6030, stride[1]);
	WR(0x6034, 0);
	WR(0x6028, 0);
	WR(0x6038, luma[buf]);
	WR(0x603c, chroma[buf]);
	WR(0x6040, 0);
	WR(0x6044, 1);
	WR(0x6048, RD(0xf020) & 1);
	WR(0x6114, 0);
	WR(0x60d0, 0);
	WR(0x1024, 0);
	WR(0x1028, 0);
	WR(0x102c, 1);
}

/*
 * 6.3.17.1, table B.1: the first macroblock of a slice says in which column it is. The core
 * wants to be told; the bits stay in the stream. ~0: not readable this way
 */
static u32 column(void)
{
	u32 at = 0, v, n;

	for (n = 11; n <= 32; n += 11) {
		v = PEEK(n) & 0x7ff;
		if (v == 8) {			/* 33 more */
			at += 33;
			continue;
		}
		return v >= 1024 ? at : v >= 512 ? at + 4 - (v >> 8) : v >= 256 ? at + 6 - (v >> 7) : v >= 128 ? at + 8 - (v >> 6) :
			v >= 96 ? at + 14 - (v >> 4) : v >= 48 ? at + 20 - (v >> 3) : v >= 36 ? at + 38 - (v >> 1) : v >= 24 ? at + 56 - v : ~0u;
	}
	return ~0u;
}

/* 6.2.4: a slice, from behind its start code */
static int slice(u32 row)
{
	u32 quant, start, at, x;
	int r;

	if (f.h > 2800)
		row += u(3) * 128;
	quant = u(5);
	if (u(1)) {
		u(8);
		while (u(1) && more_data())
			u(8);
	}
	x = column();
	start = row * w_mb;
	if (x >= w_mb)
		x = expect >= start && expect < start + w_mb ? expect - start : 0;
	start += x;
	if (start >= w_mb * (h_mb >> (f.structure != FRAME)))
		return 0;
	conceal_add(expect, start);
	WR(0x1024, x);
	WR(0x1028, row);
	WR(0x2034, quant);
	WR(0x2040, 0);
	WR(0x204c, 0);
	r = core_run(0);
	at = RD(NEXT_BLOCK);
	at = (at >> 16) * w_mb + (at & 0xffff);
	if (r) {				/* nothing of it can be trusted */
		at = (row + 1) * w_mb;
		conceal_add(start, at);
	}
	expect = at;
	return r;
}

/* ---- commands of the driver ---- */
static int free_buf(void)
{
	u32 avail = RD(0xf5bc);
	int b;

	for (b = 0; b < (int)n_bufs; b++)
		if (avail >> b & 1 && b != ref[0] && b != ref[1] && b != held)
			return b;
	return -1;
}
static void show(int buf, u32 type, u32 decoded)
{
	WR(0xf600, conf_w);
	WR(0xf604, conf_h);
	WR(0xf61c, 0);
	WR(0xf620, 0);
	if (buf >= 0) {
		WR(0xf60c, luma[buf]);
		WR(0xf610, chroma[buf]);
		WR(0xf618, type + 1);
	}
	WR(0xf608, buf >= 0 ? (decoded ? 1 : 2) : decoded ? 0 : 3);
}
static int nothing(int buf, u32 type, u32 status)
{
	show(buf, type, 0);
	if (status)
		WR(0xf608, status);
	WR(0xf644, 3);
	WR(0xf654, 0);
	WR(0xf664, 0);
	return 0;
}
static void open_input(void)
{
	u32 a = RD(0xf5b0), off = RD(0xf5c0);

	stream_open_mpeg2(a + off, a + RD(0xf5b4), RD(0xf5d0) - off);
}

int mpeg2_open(void *memory)
{
	(void)memory;
	zero(&f, sizeof(f));
	configured = valid = 0;
	mpeg2_flush();
	return 0;
}
void mpeg2_flush(void)
{
	ref[0] = ref[1] = held = half = -1;
	started = 0;
}
void mpeg2_close(void) { configured = 0; }

int mpeg2_header(void)
{
	core_reset();
	core_clear(CORE_MPEG2, 0);
	open_input();
	next_picture();
	if (!valid)
		return ERR_NO_SEQ_HEADER;
	if (f.chroma != 1 || f.w > 4096 || f.h > 4096)
		return ERR_UNSUPPORTED;
	conf_w = f.w;
	conf_h = f.h;
	w_mb = (f.w + 15) >> 4;
	h_mb = f.progressive ? (f.h + 15) >> 4 : (f.h + 31) >> 5 << 1;
	mpeg2_flush();
	show(-1, 0, 1);
	WR(0xf664, 0);
	WR(0xf0f0, 5);
	WR(0xf100, 0);
	WR(0xf0f4, 256 * w_mb * h_mb + 64);
	WR(0xf0f8, 128 * w_mb * h_mb + 64);
	WR(0xf104, 1);
	WR(0xf108, 0);
	return 0;
}
int mpeg2_buffers(void)
{
	u32 i;

	n_bufs = RD(0xf130);
	if (n_bufs > MAX_BUFS || n_bufs < 2)
		return ERR_UNSUPPORTED;
	stride[0] = RD(0xf138);
	stride[1] = RD(0xf13c);
	for (i = 0; i < n_bufs; i++) {
		luma[i] = RD(0xf160 + 4 * i);
		chroma[i] = RD(0xf260 + 4 * i);
	}
	configured = 1;
	return 0;
}

static int decode(int buf, int unit)
{
	u32 field = f.structure != FRAME;
	int err = 0, from = f.type == PIC_B ? ref[0] : ref[1];

	conceal_none();
	expect = 0;
	picture_registers(buf);
	do {
		int r = slice(unit - 1);

		if (r)
			err = ERR_WARNING;
		if (r == CORE_STALL)
			break;
	} while ((unit = stream_next_nal()) > 0 && unit <= 0xaf);
	conceal_add(expect, w_mb * (h_mb >> field));
	if (from < 0)
		conceal_none();
	else {
		struct planes p = { { luma[buf], chroma[buf] }, { luma[from], chroma[from] }, { stride[0], stride[1] }, h_mb * 16, field ? f.structure : 0 };

		conceal(&p, 16, w_mb, h_mb >> field, 0);
	}
	return err ? -err : unit;
}

int mpeg2_frame(int last)
{
	u32 size = RD(0xf5d0) - RD(0xf5c0), pos;
	int buf, err = 0, unit, out, out_type, second, decoded_type;

	if (!configured)
		return ERR_NO_SEQ_HEADER;
	if (last || !RD(0xf5d0)) {
		out = held;
		held = half = -1;
		return nothing(out, held_type, 0);
	}
	core_reset();
	core_clear(CORE_MPEG2, 0);
	open_input();
	unit = next_picture();
	if (unit > 0 && (f.w != conf_w || f.h != conf_h))
		return nothing(-1, 0, f.w * f.h < conf_w * conf_h ? 0x20 : 0x10);
	second = half >= 0 && f.structure + half_structure == FRAME && (f.type == half_type || (half_type == PIC_I && f.type == PIC_P));
	if (!second)
		half = -1;
	if (unit < 0 || f.type > PIC_B || f.chroma != 1 || !f.structure ||
	    (f.type != PIC_I && !started) || (f.type == PIC_B && ref[0] < 0)) {
		/* nothing to show: no picture, or its references are not there */
		show(-1, 0, 1);
		WR(0xf644, 3);
		WR(0xf654, 0);
		WR(0xf664, size);
		return unit < 0 ? ERR_INCOMPLETE_FRAME : 0;
	}
	started = 1;
	out = -1;
	out_type = 0;
	decoded_type = f.type;
	buf = second ? half : free_buf();
	if (buf < 0) {
		nothing(-1, 0, 0);
		return ERR_UNSUPPORTED;
	}
	for (;;) {
		u32 type = second ? half_type : f.type;	/* of the first field */

		unit = decode(buf, unit);
		if (unit < -1) {
			err = -unit;
			unit = -1;
		}
		pos = size;
		if (f.structure == FRAME || second) {
			half = -1;
		} else {
			half = buf;
			half_type = f.type;
			half_structure = f.structure;
		}
		/* complete, or the first field: then the second one replaces nothing but its own lines */
		if (half < 0) {
			if (type == PIC_B) {
				out = buf;
				out_type = type;
			} else {
				ref[0] = ref[1];
				ref[1] = buf;
				out = f.low_delay ? buf : held;
				out_type = f.low_delay ? type : held_type;
				held = f.low_delay ? -1 : buf;
				held_type = type;
			}
			break;
		}
		/* the second field is usually in the same data */
		while (unit >= 0 && unit) {
			if (unit == 0xb3 || unit == 0xb8)
				break;
			unit = stream_next_nal();
		}
		if (unit)
			break;
		picture();
		while ((unit = stream_next_nal()) >= 0 && (!unit || unit > 0xaf))
			if (unit == 0xb5)
				extension();
		if (unit < 0 || f.structure + half_structure != FRAME)
			break;
		second = 1;
	}
	show(out, out_type, 1);
	WR(0xf644, 1);
	WR(0xf648, luma[buf]);
	WR(0xf64c, chroma[buf]);
	WR(0xf654, decoded_type + 1);
	WR(0xf664, pos);
	return err;
}
