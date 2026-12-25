// SPDX-License-Identifier: MIT
/*
 * Runs the encoders on the PC, without a core: every register write is recorded in
 * the format of trace/, so that trace/ecmp.py can compare it with a recording of
 * the original. Reads of the results come from that recording, if there is one.
 *
 * usage: enc OUTPUT.bin RECORDING.bin   - the driver's registers are taken from the recording as well
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../fw/enc.h"

static u32 regs[0x10000 / 4];
static struct { u32 pc, a, v, n; } *in, *out;
static u32 n_in, n_out, at, memory[1 << 15];

static void note(u32 reg, u32 val, u32 write)
{
	n_out++;
	out[n_out].a = reg | write << 31;
	out[n_out].v = val;
	out[n_out].n = 1;
}
/* what the core answered in the recording, in the same picture */
static u32 recorded(u32 reg, u32 def)
{
	static u32 from[0x10000 / 4];
	u32 i;

	for (i = from[reg / 4] > at ? from[reg / 4] : at; i <= n_in; i++) {
		if ((in[i].a & 0xfffff) == 0x1100 && !(in[i].a >> 31) && i > at)
			break;
		if ((in[i].a & 0x800fffff) == reg) {
			from[reg / 4] = i + 1;
			return in[i].v;
		}
	}
	return def;
}
u32 sim_read(u32 reg)
{
	u32 v = regs[reg / 4];

	switch (reg) {
	case 0x3118: case 0x311c: case 0x1038: case 0x1134: case 0x2974: case 0x29c8: case 0x29e4: case 0x2f08: v = 1; break;
	case 0x3140: case 0x3664: v = 4; break;
	case 0x3144: case 0x7018: case 0x304c: v = 0; break;
	case 0x002c: v = 0x200; break;
	case 0x29d4: case 0x3110: case 0x3638: case 0x301c: case 0x3014: case 0x2060: case 0x2064: case 0x2068: case 0x206c: case 0x2070: case 0xe018:
		v = recorded(reg, 0);
		break;
	case 0x10b4: v = recorded(reg, regs[0x1010 / 4] << 16); break;
	}
	note(reg, v, 0);
	return v;
}
void sim_write(u32 reg, u32 val)
{
	regs[reg / 4] = val;
	note(reg, val, 1);
}

int main(int c, char **v)
{
	FILE *f = fopen(v[2], "rb");
	u32 i, r = 0, cmd = 0, n = 0, max = c > 3 ? atoi(v[3]) : ~0u;

	in = calloc(1 << 20, 16);
	out = calloc(1 << 22, 16);
	n_in = fread(in, 16, 1 << 20, f) - 1;
	fclose(f);
	for (i = 1; i <= n_in; i++) {
		u32 a = in[i].a & 0xfffff, k;

		if (a != 0x1100 || in[i].a >> 31)
			continue;
		cmd = in[i].v;
		at = i;
		note(0x1100, cmd, 0);
		for (k = i + 1; k <= n_in && !((in[k].a & 0x800fffff) == 0x80001100); k++)
			if (!(in[k].a >> 31) && (in[k].a & 0xfffff) >= 0xf000)
				regs[(in[k].a & 0xffff) / 4] = in[k].v;
		switch (cmd) {
		case 2: r = enc_open(memory); break;
		case 3: r = enc_header(); break;
		case 4: r = enc_buffers(); break;
		case 5: case 9: r = enc_frame(cmd == 9); n++; break;
		}
		note(0x1104, cmd == 5 ? 13 : cmd, 1);
		if (r && !(r & 0x10000))
			fprintf(stderr, "command %u: error %#x\n", cmd, r);
		if (n >= max)
			break;
	}
	out[0].pc = n_out;
	out[0].a = 0;
	f = fopen(v[1], "wb");
	fwrite(out, 16, n_out + 1, f);
	fclose(f);
	return 0;
}
