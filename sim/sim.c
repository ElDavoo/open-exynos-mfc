// SPDX-License-Identifier: MIT
/*
 * Runs the firmware's H.264 code on the PC. The decoder is not simulated: a
 * slice is "decoded" at once. Every start of the decoder writes the state of
 * all registers to stdout, for compare.py.
 *
 * usage: sim STREAM.au [pictures]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../fw/h264.h"

static const struct { int (*open)(void *), (*header)(void), (*buffers)(void), (*frame)(int); } codecs[] = {
	{ h264_open, h264_header, h264_buffers, h264_frame }, { hevc_open, hevc_header, hevc_buffers, hevc_frame },
	{ vp8_open, vp8_header, vp8_buffers, vp8_frame }, { mpeg4_open, mpeg4_header, mpeg4_buffers, mpeg4_frame },
	{ h263_open, mpeg4_header, mpeg4_buffers, mpeg4_frame }, { mpeg2_open, mpeg2_header, mpeg2_buffers, mpeg2_frame },
	{ divx_open, mpeg4_header, mpeg4_buffers, mpeg4_frame },
}, *codec = codecs;

/* the arithmetic decoder of VP8, RFC 6386 section 7.3 */
static u32 bool_pos, bool_value, bool_range, bool_count, raw_bit;
static u32 bool_bit(u32 p)
{
	extern unsigned char *au;
	extern u32 au_len;
	u32 split = 1 + ((bool_range - 1) * p >> 8), v = bool_value >= split << 8;

	if (v) {
		bool_range -= split;
		bool_value -= split << 8;
	} else {
		bool_range = split;
	}
	while (bool_range < 128) {
		bool_value <<= 1;
		bool_range <<= 1;
		if (++bool_count == 8) {
			bool_count = 0;
			bool_value |= bool_pos < au_len ? au[bool_pos] : 0;
			bool_pos++;
		}
	}
	return v;
}

static u32 regs[0x10000 / 4];
static unsigned char *data;
unsigned char *au;
u32 au_len;
static u32 raw, bitpos, nbits, zeros, slices;
static unsigned char rbsp[1 << 22];
static u32 rbsp_len;

static u32 bit(void)
{
	u32 v = bitpos < nbits ? rbsp[bitpos >> 3] >> (7 - (bitpos & 7)) & 1 : 0;

	bitpos++;
	return v;
}

static u32 bits(u32 n)
{
	u32 v = 0;

	while (n--)
		v = v << 1 | bit();
	return v;
}

static u32 golomb(void)
{
	u32 n = 0;

	while (!bit() && n < 32)
		n++;
	return n >= 32 ? 0 : (1u << n) - 1 + bits(n);
}

static u32 next_code(u32 from)
{
	for (; from + 3 <= au_len; from++)
		if (!au[from] && !au[from + 1] && au[from + 2] == 1)
			return from;
	return au_len;
}

u32 sim_read(u32 reg)
{
	u32 v;

	if (reg > 0x3700 && reg <= 0x3780) {
		for (v = 0; reg > 0x3700; reg -= 4, raw_bit++)
			v = v << 1 | (raw_bit / 8 < au_len ? au[raw_bit / 8] >> (7 - raw_bit % 8) & 1 : 0);
		return v;
	}
	if (reg > 0x3300 && reg <= 0x3380) {
		u32 old = bitpos;

		v = bits((reg - 0x3300) / 4);
		bitpos = old;
		return v;
	}
	if (reg > 0x3200 && reg <= 0x3280)
		return bits((reg - 0x3200) / 4);
	switch (reg) {
	case 0x3500: return golomb();
	case 0x3504:
		v = golomb();
		return v & 1 ? (v + 1) / 2 : -(v / 2);
	case 0x302c: {
		u32 last = nbits;

		while (last && !(rbsp[(last - 1) >> 3] >> (7 - ((last - 1) & 7)) & 1))
			last--;
		return bitpos + 1 < last;
	}
	case 0x3050: return raw < au_len ? au[raw++] : 0;
	case 0x301c: return raw;
	case 0x3048: case 0x7018: return 0;
	case 0x3118: case 0x311c: case 0x3668: case 0x2974: case 0x299c: return 1;
	case 0x3638: return raw_bit;
	case 0x3110: return bitpos;
	case 0x10b4: return bitpos < nbits ? 0 : 0xffff0000;
	}
	return regs[reg / 4];
}

/* MPEG-4 and H.263: the decoder stops at the next packet or start code */
extern u32 sim_marker;
static void skip_packet(void)
{
	u32 n = sim_marker ? sim_marker : 17, i, k = 0;

	for (i = bitpos + 8; i + 24 < nbits; i++) {
		u32 b = rbsp[i >> 3] >> (7 - (i & 7)) & 1;

		if (b && k >= n - 1 && (!sim_marker || !((i - n + 1) & 7))) {
			bitpos = i - n + 1;
			return;
		}
		k = b ? 0 : k + 1;
	}
	bitpos = nbits;
}

void sim_note(const char *name, u32 n)
{
	extern u32 packets;

	if (getenv("NOTE"))
		printf("N %u %s %u %u\n", packets, name, raw * 8 + bitpos, n);
}
u32 packets;

static void unescape(void)
{
	u32 end = regs[0x3038 / 4] ? next_code(raw) : au_len, i;

	rbsp_len = zeros = 0;
	for (i = raw; i < end; i++) {
		if (zeros >= 2 && au[i] == 3 && regs[0x3038 / 4]) {
			zeros = 0;
			continue;
		}
		zeros = au[i] ? 0 : zeros + 1;
		rbsp[rbsp_len++] = au[i];
	}
	bitpos = 0;
	nbits = 8 * rbsp_len;
}

void sim_write(u32 reg, u32 val)
{
	u32 i;

	regs[reg / 4] = val;
	if (getenv("WRITES"))
		printf("W %x %x\n", reg, val);
	if (reg == 0x3040 && val == 8) {
		u32 c = next_code(raw);

		if (codec - codecs == 4)
			for (c = raw; c + 3 < au_len && (au[c] || au[c + 1] || au[c + 2] >> 2 != 0x20); c++)
				;

		regs[0x3140 / 4] = c < au_len ? 1 : 2;
		raw = c < au_len ? c : au_len;
	} else if (reg == 0x3044 && val == 2) {
		unescape();
	} else if (reg == 0x3010) {
		raw = 0;
	} else if (reg == 0x3608) {
		raw_bit = 0;
	} else if (reg == 0x2980) {
		bool_pos = raw_bit / 8;
		bool_value = au[bool_pos] << 8 | au[bool_pos + 1];
		bool_pos += 2;
		bool_range = 255;
		bool_count = 0;
	} else if (reg == 0x29f8) {
		u32 n = val & 15, r = 0;

		while (n--)
			r = r << 1 | bool_bit(val >> 4);
		regs[0x2994 / 4] = r;
	} else if (reg == 0x2998) {
#include "vp8prob.h"
		for (i = 0; i < 1056; i++)
			if (bool_bit(coeff_update[i]))
				for (int k = 0; k < 8; k++)
					bool_bit(128);
	} else if (reg == 0x301c) {
		raw = val;
	} else if (reg == 0x1030 && val == 1) {
		slices++;
		printf("S");
		for (i = 0x1000; i < 0xc000; i += 4)
			if (regs[i / 4])
				printf(" %x:%x", i, regs[i / 4]);
		printf("\n");
		regs[0x1038 / 4] = 1;
		regs[0x2c / 4] = 0x200;
		if (codec - codecs >= 3)
			skip_packet();
		raw = next_code(raw);
	}
}

/* Memory that the processor uses itself (H.263, annex F): the pictures, each of its own, and the work memory. Random contents, as nobody decodes here: that gives any vectors */
u32 sim_spacing = 0x100000;
void cache_also(const void *a, const void *b, const void *c) { (void)a; (void)b; (void)c; }
void cache_usual(void) { }
void *sim_memory(u32 address)
{
	static struct { u8 *p; u32 size; } m[33];
	u32 work = address >= 0x40000000, n = work ? 32 : (address - 0x2000000) / sim_spacing, at = work ? address - 0x40000000 : (address - 0x2000000) % sim_spacing;
	u32 size = work ? regs[0xf108 / 4] : regs[0xf138 / 4] * ((regs[0xf604 / 4] + 15) & ~15u), i;

	if (n > 32 || (!work && address < 0x2000000))
		abort();
	if (m[n].size != size) {
		free(m[n].p);
		m[n].p = malloc(size);
		m[n].size = size;
		for (i = 0; i < size; i++)
			m[n].p[i] = (i * 2654435761u >> 13) ^ (i >> 9);
	}
	return m[n].p + at;
}
int main(int c, char **v)
{
	FILE *f = fopen(v[1], "rb");
	u32 len, pos = 0, i, n = 0, max = c > 2 ? atoi(v[2]) : ~0u, st, shown = 0, nb;
	int r;

	fseek(f, 0, SEEK_END);
	len = ftell(f);
	rewind(f);
	data = malloc(len);
	if (fread(data, 1, len, f) != len)
		return 1;
	codec += getenv("HEVC") ? 1 : getenv("VP8") ? 2 : getenv("MPEG4") ? 3 : getenv("H263") ? 4 : 0;
	codec->open(malloc(1 << 20));
	memcpy(&au_len, data, 4);
	au = data + 4;
	regs[0xf5d0 / 4] = au_len;
	r = codec->header();
	nb = regs[0xf0f0 / 4] + 2;
	fprintf(stderr, "header %d: %ux%u, %u buffers, %u vectors, scratch %#x\n", r, regs[0xf600 / 4], regs[0xf604 / 4],
		regs[0xf0f0 / 4], regs[0xf100 / 4], regs[0xf108 / 4]);
	regs[0xf130 / 4] = nb;
	regs[0xf134 / 4] = regs[0xf100 / 4];
	regs[0xf138 / 4] = regs[0xf13c / 4] = regs[0xf600 / 4];
	regs[0xf560 / 4] = 0x40000000;
	for (i = 0; i < 32; i++) {
		regs[0xf160 / 4 + i] = 0x2000000 + i * 0x100000;
		regs[0xf260 / 4 + i] = 0x2080000 + i * 0x100000;
		regs[0xf460 / 4 + i] = 0x1900000 + i * 0x10000;
	}
	if (getenv("DUMP"))		/* the parameter sets in use */
		for (i = 0; i < 256; i++)
			if (pps[i].valid) {
				struct pps *p = &pps[i];
				struct sps *q = &sps[p->sps];

				fprintf(stderr, "DUMP profile %d constraints %d level %d poc %d refs %d frame_only %d mbaff %d direct8 %d cabac %d bottom_poc %d nref0 %d nref1 %d wp %d bipred %d deblock %d ci %d red %d t8 %d qp %d gaps %d log2fn %d log2poc %d w %d h %d reorder %d nreorder %d buffering %d initqp %d crop %d %d %d %d ppsid %d spsid %d nonref %d cycle %d\n",
	q->profile, q->constraints, q->level, q->poc_type, q->num_refs, q->frame_only, q->mbaff, q->direct8, p->cabac, p->bottom_poc, p->refs[0], p->refs[1], p->weighted, p->bipred, p->deblock, p->constrained,
	p->redundant, p->t8x8, p->cb_qp, q->gaps, q->log2_frame_num, q->log2_poc_lsb, q->mb_w, q->mb_h, q->has_reorder, q->reorder, q->buffering, p->qp, q->crop[0], q->crop[1], q->crop[2], q->crop[3], i, p->sps, q->poc_non_ref, q->poc_cycle);
			}
	r = codec->buffers();
	if (r)
		return 1;
	for (;;) {
		int last = pos + 4 > len || n >= max;
		u32 from = pos;

		if (!last) {
			memcpy(&au_len, data + pos, 4);
			au = data + pos + 4;
			pos += 4 + au_len;
			n++;
		}
		packets = n;
		regs[0xf5d0 / 4] = last ? 0 : au_len;
		regs[0xf5bc / 4] = ((1u << nb) - 1) & ~shown;
		shown = 0;
		r = codec->frame(last);
		st = regs[0xf608 / 4];
		printf("D status %u decoded %x shown %x error %d\n", st, st < 2 ? regs[0xf648 / 4] : 0,
		       st == 1 || st == 2 ? regs[0xf60c / 4] : 0, r);
		if (st == 1 || st == 2)
			shown = 1u << (regs[0xf60c / 4] - 0x2000000) / 0x100000;
		if (last && st == 3)
			break;
		if (!last && st == 2) {
			pos = from;
			n--;
		}
	}
	fprintf(stderr, "%u slices\n", slices);
	return 0;
}
