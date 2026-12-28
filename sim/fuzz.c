// SPDX-License-Identifier: MIT
/*
 * Fuzzing (libFuzzer): damaged and random videos against the firmware's decoders on a PC, with address and undefined behaviour checks. The hardware is the simulation of sim.c.
 * Input: the codec (0 H.264, 1 HEVC, 2 VP8, 3 MPEG-4, 4 H.263, 5 MPEG-2, 6 DivX 3.11), then units of 2 bytes length and contents, as one V4L2 buffer each. usage: sim/fuzz.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define main sim_main
#define printf(...) ((void)0)
#include "sim.c"
#undef main
#undef printf
extern unsigned char __start_fwdata[], __stop_fwdata[], __start_fwbss[], __stop_fwbss[];
__attribute__((no_sanitize("address"))) static void fresh(void)		/* the firmware's memory as after loading */
{
	static u32 *first;
	volatile u32 *d = (u32 *)__start_fwdata, *b = (u32 *)__start_fwbss;
	size_t nd = (__stop_fwdata - __start_fwdata) / 4, nb = (__stop_fwbss - __start_fwbss) / 4;

	if (!first) {
		first = malloc(nd * 4 + 4);
		for (size_t i = 0; i < nd; i++)
			first[i] = d[i];
	}
	for (size_t i = 0; i < nd; i++)
		d[i] = first[i];
	for (size_t i = 0; i < nb; i++)
		b[i] = 0;
	memset(regs, 0, sizeof(regs));
	raw = bitpos = nbits = zeros = slices = rbsp_len = raw_bit = bool_pos = bool_value = bool_range = bool_count = packets = 0;
}
static size_t unit(const unsigned char *d, size_t n)			/* the next one into memory of its own */
{
	size_t k;

	if (n < 2)
		return 0;
	k = d[0] | d[1] << 8;
	if (k > n - 2)
		k = n - 2;
	free(data);
	data = calloc(1, k + 16);
	memcpy(data, d + 2, k);
	au = data;
	au_len = k;
	raw = 0;
	return k + 2;
}
int LLVMFuzzerTestOneInput(const unsigned char *d, size_t n)
{
	static unsigned char *context;
	u32 nb, i, shown = 0, st, repeats = 0;
	size_t k, first;

	if (n < 8)
		return 0;
	fresh();
	codec = codecs + d[0] % 7;
	d++; n--;
	if (!context)
		context = malloc(1 << 20);
	memset(context, 0, 1 << 20);
	codec->open(context);
	first = unit(d, n);
	regs[0xf5d0 / 4] = au_len;
	regs[0xf0bc / 4] = 176;
	regs[0xf0c0 / 4] = 144;
	if (codec->header())
		return 0;
	nb = regs[0xf0f0 / 4] + 2;
	if (nb > 32)
		nb = 32;
	regs[0xf130 / 4] = nb;
	regs[0xf134 / 4] = regs[0xf100 / 4];
	regs[0xf138 / 4] = regs[0xf13c / 4] = regs[0xf600 / 4];
	regs[0xf560 / 4] = 0x40000000;
	sim_spacing = 0x400000;
	for (i = 0; i < 32; i++) {
		regs[0xf160 / 4 + i] = 0x2000000 + i * 0x400000;
		regs[0xf260 / 4 + i] = 0x2200000 + i * 0x400000;
		regs[0xf460 / 4 + i] = 0x1900000 + i * 0x10000;
	}
	if (codec->buffers())
		return 0;
	(void)first;							/* the first unit comes again as a picture, as from the driver */
	for (int last = 0; !last || repeats < 40;) {
		k = last ? 0 : unit(d, n);
		if (!k)
			last = 1;
		packets++;
		raw = 0;
		regs[0xf5d0 / 4] = last ? 0 : au_len;
		regs[0xf5bc / 4] = (nb == 32 ? ~0u : (1u << nb) - 1) & ~shown;
		shown = 0;
		codec->frame(last);
		st = regs[0xf608 / 4];
		if (st == 1 || st == 2) {
			i = (regs[0xf60c / 4] - 0x2000000) / 0x400000;
			if (i >= nb)					/* shows a buffer that it never got */
				abort();
			shown = 1u << i;
		}
		if (last && (st == 3 || ++repeats >= 40))
			break;
		if (!last && st == 2 && repeats++ < 40)			/* only showed an old one: the same data again */
			continue;
		d += k; n -= k;
	}
	return 0;
}
