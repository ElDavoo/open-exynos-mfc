// SPDX-License-Identifier: MIT
/*
 * The encoders, common part: what the driver asks for, the reference pictures,
 * the registers that all formats share, the bit writer, the start of the core and
 * the results. The core does all the work on macroblocks: motion search, choice of
 * the modes, transform, entropy coding, reconstruction and deblocking.
 */
#include "enc.h"

/* the driver's registers */
#define E_WIDTH			0xf778
#define E_HEIGHT		0xf77c
#define E_CROP			0xf780
#define E_OPTIONS		0xf784
#define E_PROFILE		0xf788
#define E_FIXED_QP		0xf794
#define E_RC_CONFIG		0xf798
#define E_QP_BOUND		0xf79c
#define E_PADDING		0xf7ac
#define E_RANGE_X		0xf7b4
#define E_RANGE_Y		0xf7b8
#define E_STORES		0xf890
#define E_SCRATCH_SIZE		0xf894
#define E_LUMA			0xf8c0
#define E_CHROMA		0xf904
#define E_MOTION		0xf948
#define E_SCRATCH		0xf98c
#define E_SOURCE		0xf9e0
#define E_STRIDE		0xf9ec
#define E_STREAM		0xf9f8
#define E_STREAM_SIZE		0xf9fc
#define E_CHANGES		0xfa04
#define E_GOP			0xfa0c
#define E_SLICE_MODE		0xfa10
#define E_SLICE_MBS		0xfa14
#define E_SLICE_BITS		0xfa18
#define E_INSERT		0xfa1c
#define E_DONE_SOURCE		0xfa70
#define E_SIZE			0xfa80
#define E_TYPE			0xfa84
#define E_COUNT			0xfa88
#define E_WRITTEN		0xfa90
#define E_DONE_LUMA		0xfa9c
#define E_DONE_CHROMA		0xfaa0
#define E_QP			0xfaec		/* for tests */
#define PIXEL_FORMAT		0xf020
/* E_TYPE */
enum { TYPE_I = 1, TYPE_P = 2, TYPE_SKIPPED = 4, TYPE_NONE = 7 };

struct enc e;
const struct format *f;

/* ---- the bit writer ---- */
#define WRITER		0x3044		/* 1: reset, 4: start, 0, 8: finish */
#define WRITER_READY	0x311c
#define WRITTEN_BITS	0x3110		/* of this unit */
#define EXTRA_BYTES	0x3024		/* emulation prevention, of all units */

int until(u32 reg, u32 mask, u32 val)
{
	u32 n = 4000000;

	while ((RD(reg) & mask) != val && --n)
		;
	return n ? 0 : ERR_TIMEOUT;
}
void unit_begin(void)
{
	WR(WRITER, 1);
	WR(WRITER, 4);
	WR(WRITER, 0);
	until(WRITER_READY, 1, 1);
}
void nal_begin(void)
{
	WR(0x3054, 0);			/* bytes as they are */
	WR(0x3054, 0);
	WR(0x3054, 0);
	WR(0x3054, 1);
	unit_begin();
}
void nal_end(void)
{
	u32 n;

	put(1, 1);
	n = -RD(WRITTEN_BITS) & 7;
	if (n)
		put(n, 0);
	nal_data();
}
void nal_data(void)
{
	until(WRITER_READY, 1, 1);
	WR(WRITER, 8);
}

/*
 * If the buffer is full the core waits for another one, and nothing but a new one gets
 * it going again. So let it write from the beginning once more: the picture is coded
 * again later, with a coarser quantiser. It writes up to MARGIN bytes behind the end.
 */
#define MARGIN		512
static struct { u32 start, size; } out[2];	/* the second one: modes of VP8 */
static u32 overflow;
static void buffer(u32 k)
{
	u32 reg = 0x3000 + (k ? 0x610 : 0), half = out[k].start + out[k].size / 2;

	WR(reg, out[k].start);
	WR(reg + 4, half);
	WR(reg + 8, half);
	WR(reg + 12, out[k].start + out[k].size);
	WR(k ? 0x3660 : 0x3144, 0);
}
static void set(u32 k, u32 start, u32 size)
{
	out[k].start = start;
	out[k].size = (size > 2 * MARGIN ? size - MARGIN : MARGIN) & ~255u;
	buffer(k);
}
static void drain(void)
{
	u32 k;

	for (k = 0; k < 2; k++)
		if (RD(k ? 0x3660 : 0x3144) & 2) {
			overflow = 1;
			buffer(k);
		}
}
/* the unit for the modes of VP8 */
void enc_out_modes(u32 start, u32 size)
{
	WR(0x3600, 1);
	WR(0x3600, 4);
	WR(0x3608, 1);
	WR(0x3608, 4);
	set(1, start, size);
}
void enc_out(u32 start, u32 size, u32 escaped)
{
	overflow = 0;
	WR(0x3124, 0);
	until(0x304c, ~0u, 0);
	WR(0x3048, 1);
	WR(0x3060, 0);
	WR(0x306c, 0x10);
	WR(0x3068, 0);
	WR(0x3064, 0);
	WR(0x3034, 3);
	WR(0x303c, 1);
	WR(0x3038, escaped);
	set(0, start, size);
	WR(0x3048, 4);
	WR(0x3040, 1);
	WR(0x3040, 4);
	until(0x3118, 1, 1);
}
int enc_flush(void)
{
	int r;

	WR(0x3040, 0x10);
	r = enc_wait(0x3140, 4, 4);
	WR(0x3140, 0);
	return r;
}

void enc_copy(u32 to, u32 from, u32 n)
{
	until(0x7018, ~0u, 0);
	WR(0x2f04, 1);
	WR(0x2f20, 0);
	WR(0x2f2c, 0);
	WR(0x2f1c, from);
	WR(0x2f28, to);
	WR(0x2f14, (n + 15) & ~15u);
	WR(0x2f00, 1);
	until(0x2f08, 1, 1);
	WR(0x2f08, 0);
}

/* ---- the core ---- */
#ifdef LAB
/* experiments: pairs of register and value from the host; 0x15300: a factor for that table, 256 is 1 */
static void experiment(void)
{
	u32 i, k, reg, val;

	for (i = 0; i < 16; i++) {
		reg = RD(0xf160 + 8 * i);
		val = RD(0xf164 + 8 * i);
		if (reg >= 0x10000)
			for (k = 0; k < 52; k++)
				WR((reg & 0xffff) + 4 * k, (RD((reg & 0xffff) + 4 * k) * val + 128) >> 8);
		else if (reg)
			WR(reg, val);
	}
}
#else
static void experiment(void) { }
#endif

void enc_start(void)
{
	experiment();
	WR(0x3090, 1);
	WR(0x0030, 0xa00);
	WR(0x0030, 0);
	WR(0x1038, 0);
	WR(0x1030, 1);
}
/* waits for a register while the core writes its stream */
int enc_wait(u32 reg, u32 mask, u32 val)
{
	u32 n = 10000000;

	while ((RD(reg) & mask) != val && --n)
		drain();
	return !n ? ERR_TIMEOUT : overflow ? ENC_FULL : 0;
}
int enc_finish(void)
{
	int r = enc_wait(0x1038, 1, 1);

	WR(0x0030, 0xa00);		/* interrupts: 0x200 done, 0x800 buffer full */
	WR(0x0030, 0);
	WR(0x1038, 0);
	if (r == ERR_TIMEOUT)
		return r;
	r = enc_wait(0x7018, ~0u, 0);
	nal_data();
	return r;
}
int enc_run(void)
{
	enc_start();
	return enc_finish();
}

void enc_table(const u32 *t)
{
	for (; *t; t++)
		WR(*t >> 16, *t & 0xffff);
}
static void all(const u16 *reg, u32 n, u32 val)
{
	while (n--)
		WR(*reg++, val);
}
#define ALL(list, val)	all(list, sizeof(list) / 2, val)

/* most blocks want the same numbers. unit: macroblock or coding tree block */
static const u16 unit_w_regs[] = { 0x100c, 0x200c, 0x500c, 0x520c, 0x540c, 0x560c, 0x600c, 0x800c, 0x900c, 0xb00c, 0xc00c, 0xe02c };
static const u16 unit_h_regs[] = { 0x1010, 0x2010, 0x5010, 0x5210, 0x5410, 0x5610, 0x6010, 0x8010, 0x9010, 0xb0a8, 0xc208, 0xe030 };
static const u16 mb_w_regs[] = { 0x5018, 0x5224, 0x5620 };
static const u16 mb_h_regs[] = { 0x501c, 0x5228, 0x5624 };
static const u16 width_regs[] = { 0x5218, 0x5418, 0x5618, 0x5818, 0x5a18, 0x9030, 0xb0a0, 0xc200 };
static const u16 height_regs[] = { 0x521c, 0x541c, 0x561c, 0x581c, 0x5a1c, 0x9034, 0xb0a4, 0xc204 };
static const u16 type_regs[] = {
	0x1014, 0x2014, 0x5014, 0x5214, 0x5420, 0x5614, 0x5814, 0x5a14, 0x6014, 0x8014, 0x9014, 0xb010, 0xc010, 0xe000,
};
static const u16 zero_regs[] = {	/* fields, B pictures, tiled pictures and what is not known */
	0x1018, 0x101c, 0x1020, 0x10c0, 0x10c4, 0x10e0, 0x2018, 0x201c, 0x2024, 0x5050, 0x5054, 0x5064, 0x5070, 0x507c, 0x522c, 0x5230,
	0x5250, 0x5258, 0x5260, 0x5264, 0x5284, 0x52a4, 0x52d0, 0x52d4, 0x5430, 0x5450, 0x5468, 0x5628, 0x562c, 0x5654, 0x582c, 0x5830,
	0x5a24, 0x5a28, 0x5a50, 0x5a58, 0x5a64, 0x5a98, 0x5aa4, 0x5aa8, 0x5ab0, 0x5ab4, 0x5ab8, 0x5abc, 0x5ad0, 0x6018, 0x601c, 0x6020,
	0x6048, 0x6054, 0x605c, 0x6068, 0x8018, 0x9018, 0x901c, 0x9054, 0xb014, 0xb110, 0xb114, 0xb11c, 0xc024, 0xc030, 0xc038,
	0xc040, 0xc20c, 0xc22c, 0xc280, 0xc28c, 0xc290, 0xe01c, 0xe044, 0xe048, 0xe08c, 0xe090,
};

/*
 * Temporal layers. The pattern has 2^(layers - 1) pictures. The one at position 0 is
 * in the lowest layer and refers to the one before it at 0. The picture at 0b10110
 * refers to 0b10100, that one to 0b10000 and so on: the highest layer has every
 * second picture, the next one every second of the others. No picture refers to one
 * of a higher layer, so layers can be left out from above.
 */
int enc_needed(const struct store *s, u32 p)
{

	if (s->position == NOWHERE)
		return 0;
	if (!s->position)
		return 1;
	for (; p && p < 1u << (e.layers - 1); p++)
		if (s->position == (p & (p - 1)))
			return 1;
	return 0;
}
static void layer(void)
{
	u32 n = 1u << (e.layers - 1), i;

	e.position = e.type == PIC_I ? 0 : (e.position + 1) & (n - 1);
	for (e.layer = 0, i = n; e.position && i > (e.position & -e.position); i >>= 1)
		e.layer++;
	e.keep = !e.position || e.layer < e.layers - 1;
	e.ref = 0;
	for (i = 0; i < e.stores; i++)
		if (e.s[i].position == (e.position & (e.position - 1)))
			e.ref = &e.s[i];
	for (i = 0; i < e.stores - 1 && enc_needed(&e.s[i], e.position); i++)
		;
	e.cur = &e.s[i];
}

/* motion vectors of the reference picture serve as candidates, scaled to the distance in time */
static u32 scale(void)
{
	return e.type == PIC_P && e.ref->distance ? divide(256 * (e.coded - e.ref->number), e.ref->distance) : 0;
}

/*
 * Memory for the motion search, one for each reconstructed picture: 4 bits (H.264) or
 * 1 bit (MPEG-4) for a macroblock, motion vectors (8 bytes a macroblock, with a border
 * of 3), and a small copy of the picture, in columns of 128 pixels.
 */
void enc_motion(u32 flags)
{
	e.flags = flags;
	e.small = flags + (((e.mbw + 3) * (e.mbh + 3) * 8 + 31) & ~31u);
	e.column = 64 * e.mbh;
}

void enc_common(u32 unit_w, u32 unit_h)
{
	u32 w = 16 * e.mbw, h = 16 * e.mbh, wide = e.mbw * e.mbh > 1620, i, n = scale();
	const struct store *ref = e.ref ? e.ref : e.cur;
	u32 line = (w + 63) & ~63u;

	core_reset();
	core_clear(f->core, 1);
	/* lines of macroblocks: in the core for small pictures, in the work memory for large ones */
	WR(0x20fc, !wide);
	WR(0x52cc, !wide);
	WR(0x5acc, !wide);
	WR(0x80fc, !wide);
	WR(0xb088, !wide);
	WR(0x6074, !wide);
	WR(0xb084, wide);

	ALL(zero_regs, 0);
	ALL(unit_w_regs, unit_w);
	ALL(unit_h_regs, unit_h);
	ALL(mb_w_regs, e.mbw);
	ALL(mb_h_regs, e.mbh);
	ALL(width_regs, w);
	ALL(height_regs, h);
	ALL(type_regs, e.type);

	/* the source; deblocking (0xb100) reads its colours itself */
	WR(0x5058, e.cr_first);
	WR(0xb100, e.cr_first);
	WR(0x505c, e.w);
	WR(0x5060, e.h);
	WR(0xb104, e.w);
	WR(0xb108, e.h);
	WR(0x5068, e.source[0]);
	WR(0x506c, e.source[1]);
	WR(0xb10c, e.source[1]);
	WR(0x5074, e.stride[0]);
	WR(0x5078, e.stride[1]);
	WR(0xb118, e.stride[1]);
	WR(0x5080, e.pad >> 31);		/* a colour for what is outside of the picture */
	WR(0x5084, e.pad & 0xff);
	WR(0x5088, e.pad >> 8 & 0xff);
	WR(0x508c, e.pad >> 16 & 0xff);
	WR(0xb120, e.pad >> 31);
	WR(0xb124, e.pad >> 8 & 0xff);
	WR(0xb128, e.pad >> 16 & 0xff);

	/* motion search */
	WR(0x5294, e.range_x);
	WR(0x5298, e.range_y);
	WR(0x525c, !!n);			/* the reference has motion vectors */
	WR(0x5a5c, !!n);
	WR(0x5aac, e.type == PIC_P && !n);
	WR(0x5274, n << 13 | n);
	WR(0x5278, n << 13 | n);
	WR(0x527c, 1);
	WR(0x5280, ref->motion + e.flags);
	WR(0x5a94, e.cur->motion + e.flags);
	WR(0x529c, ref->motion + e.small);
	WR(0x52a0, ref->motion + e.small);
	WR(0x6064, e.cur->motion + e.small);
	WR(0x52a8, e.column);
	WR(0x606c, e.column);

	/* references and the reconstruction */
	WR(0x9040, ref - e.s);
	WR(0x9044, ref - e.s);
	WR(0xa100, ref->luma);
	WR(0xa104, ref->luma);
	for (i = 0; i < 17; i++)
		WR(0xa180 + 4 * i, e.s[i < e.stores ? i : 0].chroma);
	WR(0x545c, 1);
	WR(0x5454, 0);
	WR(0x5458, 0);
	WR(0xa084, line);
	WR(0xa088, line);
	WR(0x6038, e.cur->luma);
	WR(0x603c, e.cur->chroma);
	WR(0x602c, line);
	WR(0x6030, line);
	WR(0x6044, 1);
	WR(0x6060, 1);
}

/*
 * All slices of a picture: with n units each, or (n = 0) with a limited number of bytes.
 * The core has a mode for the second: when the bits written pass a threshold it ends the
 * slice, but the motion search is about 20 macroblocks ahead by then, and these still go
 * into the slice. So the threshold is lower by as much as the slices before went over it.
 * If one is too large all the same, it is divided, and the picture is coded once more.
 * The other slices come out as before, as they do not need each other. (The core cannot go
 * back to a slice in the middle of a picture: it hangs.)
 */
#define MAX_SLICES	2048			/* the driver's smallest limit is 1900 bytes */
static u16 ends[2][MAX_SLICES] __attribute__((section(".work")));
static u32 divided(u16 *list, u32 k, u32 at, u32 end, u32 parts)
{
	u32 n = divide(end - at, parts);

	for (n = n ? n : 1; at + n < end && k < MAX_SLICES - 2; at += n)
		list[k++] = at + n;
	list[k++] = end;
	return k;
}
int enc_slices(u32 across, u32 total, u32 n, void (*begin)(void), void (*header)(u32 at))
{
	u32 limit = n ? 0 : e.slice_bits & ~7u, tries = 0, wrong, at, k, next, end, row, size, extra, mark = 0;
	int r;

	do {
		begin();
		WR(0x1040, limit && !tries ? 2 : n < total);	/* who ends a slice: 1 we do, 2 the number of bits */
		WR(0x1050, 0x100);
		WR(0x102c, 1);
		for (at = k = next = wrong = extra = 0; at < total; at = end) {
			end = tries ? ends[tries & 1][k++] : n && at + n < total ? at + n : total;
			if (limit && !tries) {
				if (next >= MAX_SLICES - 2)
					WR(0x1040, 0);
				e.over = e.over ? e.over : limit / 2;
				mark = e.over + e.over / 8 < limit - 256 ? limit - e.over - e.over / 8 : 256;
			}
			WR(0x1048, limit ? mark : 0x100);
			row = divide(at, across);
			WR(0x2034, e.q);
			WR(0x1028, row);
			WR(0x1024, at - row * across);
			WR(0x1044, end - 1);
			header(at);
			r = enc_run();
			if (r)
				return r;
			if (!limit)
				continue;
			size = RD(WRITTEN_BITS) + 8 * (5 + RD(EXTRA_BYTES) - extra);
			extra = RD(EXTRA_BYTES);
			if (!tries) {
				row = RD(0x10b4);		/* where the next one begins */
				row = (row >> 16) * across + (row & 0xffff);
				if (row > at && row < end) {
					end = row;
					e.over -= e.over / 16;
					if (size > mark && size - mark > e.over)
						e.over = size - mark;
				}
			}
			if (size > limit && end - at > 1 && next < MAX_SLICES - 2)
				wrong = 1;
			next = divided(ends[~tries & 1], next, at, end, size > limit ? divide(size, limit - limit / 8) + 1 : 1);
		}
	} while (wrong && ++tries < 8);
	r = enc_flush();
	e.bits = 8 * RD(0x301c);
	return r;
}

/* ---- commands ---- */
static void settings(void)
{
	u32 v;

	e.options = RD(E_OPTIONS);
	e.profile = RD(E_PROFILE);
	e.w = RD(E_WIDTH) & 0x3ffe;
	e.h = RD(E_HEIGHT) & 0x3ffe;
	e.mbw = (e.w + 15) >> 4;
	e.mbh = (e.h + 15) >> 4;
	e.crop = RD(E_CROP) & 0xfff0fff0;
	e.cr_first = RD(PIXEL_FORMAT) & 1;
	e.pad = RD(E_PADDING);
	e.stride[0] = RD(E_STRIDE) & 0xffff;
	e.stride[1] = RD(E_STRIDE + 4) & 0xffff;
	e.gop = RD(E_GOP) & 0xffff;
	v = RD(E_RANGE_X) & 0x3fff;
	e.range_x = v > 64 ? 64 : v < 16 ? 16 : v;
	v = RD(E_RANGE_Y) & 0x3fff;
	e.range_y = v > 48 ? 48 : v < 16 ? 16 : v;
	v = RD(E_FIXED_QP);
	e.qp[PIC_I] = v & 0xff;
	e.qp[PIC_P] = v >> 8 & 0xff;
	v = RD(E_RC_CONFIG);
	/*
	 * For VP8 the Linux driver loses this bit when it sets the picture rate: it writes the
	 * rate where the bit should be. But without rate control the bit rate is always 1.
	 */
	e.rate_on = v >> 9 & 1 || (e.codec == ENC_VP8 && RD(0xfa24) > 1);
	e.rate_mbs = v >> 8 & 1;
	v = RD(E_QP_BOUND);
	e.qp_min = v & 0xff;
	e.qp_max = v >> 8 & 0xff;
	e.layers = 1;
	e.layer_qp[0] = NOT_CODED;
}
/* for the formats that have temporal layers. qp: each has its own */
void enc_layers(u32 qp)
{
	u32 v = RD(0xfbac) & 7, i;

	e.layers = v ? v : 1;
	for (i = 0; qp && i < LAYERS; i++)
		e.layer_qp[i] = RD(0xfbb0 + 4 * i) & 0xff;
}

static void result(u32 size, u32 type)
{
	WR(E_SIZE, size);
	WR(E_WRITTEN, size);
	WR(E_TYPE, type);
	WR(E_COUNT, e.count);
}

int enc_open(void *memory)
{
	(void)memory;
	e.codec = RD(0xf00c);
	switch (e.codec) {
	case ENC_H264: case ENC_HEVC: case ENC_VP8: case ENC_MPEG4: case ENC_H263: break;
	default: return ERR_UNSUPPORTED;
	}
	return 0;
}

static const struct format *format(void)
{
	switch (e.codec) {
	case ENC_H264: return &enc_h264;
	case ENC_HEVC: return &enc_hevc;
	case ENC_VP8: return &enc_vp8;
	case ENC_MPEG4: case ENC_H263: return &enc_mpeg4;
	}
	return 0;
}

int enc_header(void)
{
	u32 scratch;
	int r;

	f = format();
	settings();
	if (e.w < 32 || e.h < 32 || e.mbw * e.mbh > 8704 || (RD(PIXEL_FORMAT) & 0xf) > 1)
		return ERR_UNSUPPORTED;
	e.stream = RD(E_STREAM);
	e.stream_size = RD(E_STREAM_SIZE);
	e.own_motion = 0;
	e.stores = f->sizes(&scratch);
	rate_open();
	core_reset();
	core_clear(f->core, 1);
	enc_out(e.stream, e.stream_size, e.codec == ENC_H264 || e.codec == ENC_HEVC);
	f->headers();
	r = enc_flush();
	if (r)
		return r;
	result(RD(0x301c), TYPE_NONE);
	WR(E_STORES, e.stores);
	WR(E_SCRATCH_SIZE, scratch);
	return 0;
}

int enc_buffers(void)
{
	u32 i;

	f = format();
	for (i = 0; i < e.stores; i++) {
		e.s[i].luma = RD(E_LUMA + 4 * i);
		e.s[i].chroma = RD(E_CHROMA + 4 * i);
		e.s[i].motion = e.own_motion ? RD(E_SCRATCH) + e.own_motion + i * e.motion_size : RD(E_MOTION + 4 * i);
	}
	e.scratch = RD(E_SCRATCH);
	for (i = 0; i < STORES; i++)
		e.s[i].position = NOWHERE;
	e.count = e.coded = e.position = 0;
	return 0;
}

static void changes(void)
{
	u32 c = RD(E_CHANGES);

	if (c & 1)
		e.gop = RD(E_GOP) & 0xffff;
	if (c & 6)
		rate_change();
	e.slice_mode = RD(E_SLICE_MODE);
	e.slice_mbs = RD(E_SLICE_MBS);
	e.slice_bits = RD(E_SLICE_BITS);
}

/* a picture from the driver; without one: nothing is waiting, the end */
int enc_frame(int last)
{
	u32 source = RD(E_SOURCE), chroma = RD(E_SOURCE + 4), insert = RD(E_INSERT) & 3, n;
	int r = 0, again;

	f = format();
	changes();
	e.stream = RD(E_STREAM);
	e.stream_size = RD(E_STREAM_SIZE);
	for (n = 0; n < 3; n++)
		WR(E_DONE_SOURCE + 4 * n, 0);
	if (!source) {
		result(0, TYPE_NONE);
		return last ? ANSWER(R2H_COMPLETE_SEQ) : 0;
	}
	e.source[0] = source + (e.crop & 0xffff) * e.stride[0] + (e.crop >> 16);
	e.source[1] = chroma + (e.crop & 0xffff) / 2 * e.stride[1] + (e.crop >> 16);

	/* what kind of picture */
	e.forced = insert == 1 || e.wanted;
	e.type = !e.coded || e.forced || (e.gop && e.since_key >= e.gop) ? PIC_I : PIC_P;
	n = e.position;
	layer();

	e.q = insert == 2 ? NOT_CODED : rate_before();
	while (e.q != NOT_CODED) {
		r = f->picture();
		again = rate_after(r);
		if (again == LEAVE_OUT) {
			e.q = NOT_CODED;
			r = 0;
		}
		if (!again)
			break;
	}
	if (r)
		return r;
	if (e.q != NOT_CODED) {
		e.cur->number = e.coded;
		e.cur->distance = e.type == PIC_P ? e.coded - e.ref->number : 0;
		if (!e.position)		/* the pattern begins again: the others are no longer needed */
			for (n = 0; n < e.stores; n++)
				e.s[n].position = NOWHERE;
		e.cur->position = e.keep ? e.position : NOWHERE;
		result(e.bits >> 3, e.type == PIC_I ? TYPE_I : TYPE_P);
		WR(E_QP, e.q);
		WR(E_DONE_LUMA, e.cur->luma);
		WR(E_DONE_CHROMA, e.cur->chroma);
		f->done();
		e.coded++;
		e.wanted = 0;
		if (e.type == PIC_I)
			e.since_key = 0;
	} else {				/* as if it had not been there */
		e.position = n;
		e.wanted = e.forced;
		result(0, TYPE_SKIPPED);
	}
	WR(E_DONE_SOURCE, source);
	WR(E_DONE_SOURCE + 4, chroma);
	if (f->tick)
		f->tick();
	e.count++;
	e.since_key++;
	return 0;
}
void enc_flush_all(void) { }
void enc_close(void) { }
