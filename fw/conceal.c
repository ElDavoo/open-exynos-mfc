/* SPDX-License-Identifier: MIT */
/*
 * What did not arrive, or could not be decoded, is copied from another picture. The core
 * has no part in it: the pictures lie in memory line by line, and the codec has a unit
 * that copies memory. It is done when the picture is complete, as the filters of the core
 * still write the last lines of the blocks above.
 */
#include "hw.h"

void copy_memory(u32 to, u32 from, u32 n)
{
	u32 k;

	for (k = WAIT; RD(0x7018) && --k;)
		;
	WR(0x2f04, 1);
	WR(0x2f20, 0);
	WR(0x2f2c, 0);
	WR(0x2f1c, from);
	WR(0x2f28, to);
	WR(0x2f14, (n + 15) & ~15u);
	WR(0x2f00, 1);
	for (k = WAIT; !(RD(0x2f08) & 1) && --k;)
		;
	WR(0x2f08, 0);
}

static struct { u32 from, to; } gap[16];	/* units (blocks in the order of decoding) */
static u32 gaps;

void conceal_none(void) { gaps = 0; }
void conceal_add(u32 from, u32 to)
{
	if (from >= to)
		return;
	if (gaps && from <= gap[gaps - 1].to && to >= gap[gaps - 1].from) {
		if (to > gap[gaps - 1].to)
			gap[gaps - 1].to = to;
		if (from < gap[gaps - 1].from)
			gap[gaps - 1].from = from;
	} else if (gaps < sizeof(gap) / sizeof(*gap)) {
		gap[gaps].from = from;
		gap[gaps++].to = to;
	}
}
/* size: of a block; at: the place of a block in the picture, row << 16 | column, 0 for the usual order */
void conceal(const struct planes *p, u32 size, u32 w, u32 h, u32 (*at)(u32))
{
	u32 i, n, x, y, k, line, total = w * h;

	if (p->to[0] == p->from[0])
		gaps = 0;
	for (i = 0; i < gaps; i++)
		for (n = gap[i].from; n < gap[i].to && n < total; n += x) {
			u32 where, row = divide(n, w);

			where = at ? at(n) : row << 16 | (n - row * w);
			y = (where >> 16) * size;
			k = where & 0xffff;
			x = at ? 1 : at_most(gap[i].to - n, w - k);
			for (line = 0; line < 2; line++) {
				/* a field has every second line */
				u32 rows = size >> line, step = p->stride[line] << !!p->field, m;
				u32 first = step * (y >> line) + k * size + (p->field == 2 ? p->stride[line] : 0);

				if (x == w && !p->field) {			/* whole rows in one piece */
					rows = at_most(rows, (p->height >> line) - (y >> line));
					copy_memory(p->to[line] + first, p->from[line] + first, rows * p->stride[line]);
				} else {
					for (m = 0; m < rows && (y >> line) + m < p->height >> line >> !!p->field; m++, first += step)
						copy_memory(p->to[line] + first, p->from[line] + first, at_most(x * size, p->stride[line] - k * size));
				}
			}
		}
	gaps = 0;
}
