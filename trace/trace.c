// SPDX-License-Identifier: MIT
/*
 * Records the register accesses of a firmware for the codec's ARM946E-S. The
 * protection unit denies them, the abort handler carries them out and logs them:
 *   log[0] = number of records, records of 4 words from log[4]:
 *   pc, address | write << 31 | size code << 28, value, repeat count
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define LOG	((volatile u32 *)0x03000000)
#define LOG_MAX	((0x01000000 / 16) - 2)

static inline void perms(u32 v) { asm volatile("mcr p15, 0, %0, c5, c0, 2" :: "r"(v)); }

static void put(u32 pc, u32 addr, u32 write, u32 size, u32 val)
{
	u32 n = LOG[0], a = (addr & 0x0fffffff) | write << 31 | size << 28;
	volatile u32 *l = LOG + 4 * n;

	/* n is the last record, the first one is 1 */
	if (n && l[0] == pc && l[1] == a && l[2] == val) {
		l[3]++;
		return;
	}
	if (n >= LOG_MAX)
		return;
	l += 4;
	l[0] = pc;
	l[1] = a;
	l[2] = val;
	l[3] = 1;
	LOG[0] = n + 1;
}

static void __attribute__((noreturn)) stop(u32 pc, u32 insn, u32 addr)
{
	put(pc, addr, 1, 7, insn);
	LOG[1] = 0xdead0000;
	for (;;)
		;
}

static u32 shifted(const u32 *r, u32 insn, u32 pc)
{
	u32 v = r[insn & 15], n = insn >> 7 & 31;

	if ((insn & 15) == 15)
		v = pc + 8;
	switch (insn >> 5 & 3) {
	case 0: return v << n;
	case 1: return n ? v >> n : 0;
	case 2: return (u32)((int)v >> (n ? n : 31));
	}
	return n ? v >> n | v << (32 - n) : v;
}

void trace_abort(u32 *r)
{
	u32 pc = r[15], insn = *(u32 *)pc, rn = insn >> 16 & 15, rd = insn >> 12 & 15;
	u32 load = insn >> 20 & 1, base = r[rn], off, addr, up = insn >> 23 & 1, pre = insn >> 24 & 1;
	u32 wb = insn >> 21 & 1, v;

	/* region 6: the log, not cached; full access to everything for now */
	asm volatile("mcr p15, 0, %0, c6, c6, 0" :: "r"(0x0300002f));
	perms(0x33000003);

	if ((insn & 0x0c000000) == 0x04000000) {			/* word and byte */
		off = insn & 0x02000000 ? shifted(r, insn, pc) : insn & 0xfff;
		addr = pre ? (up ? base + off : base - off) : base;
		if (addr >> 28 != 0xc)
			stop(pc, insn, addr);
		if (load) {
			v = insn & 0x00400000 ? *(volatile u8 *)addr : *(volatile u32 *)addr;
#ifdef VERSION			/* let the firmware believe that this is another chip */
			if (addr == 0xc0001ccc)
				v = VERSION;
#endif
			r[rd] = v;
		} else {
			v = rd == 15 ? pc + 12 : r[rd];
			if (insn & 0x00400000)
				*(volatile u8 *)addr = v;
			else
				*(volatile u32 *)addr = v;
		}
		put(pc, addr, !load, insn & 0x00400000 ? 1 : 0, v);
		if (!pre || wb)
			if (!load || rn != rd)
				r[rn] = up ? base + off : base - off;
	} else if ((insn & 0x0e000090) == 0x00000090 && insn & 0x60) {	/* halfword, signed, double */
		u32 sh = insn >> 5 & 3;

		off = insn & 0x00400000 ? (insn >> 4 & 0xf0) | (insn & 15) : r[insn & 15];
		addr = pre ? (up ? base + off : base - off) : base;
		if (addr >> 28 != 0xc)
			stop(pc, insn, addr);
		if (!load && sh >= 2) {					/* two words */
			u32 store = sh == 3;

			for (u32 i = 0; i < 2; i++) {
				if (store)
					*(volatile u32 *)(addr + 4 * i) = r[rd + i];
				else
					r[rd + i] = *(volatile u32 *)(addr + 4 * i);
				put(pc, addr + 4 * i, store, 0, r[rd + i]);
			}
		} else if (load) {
			v = sh == 1 ? *(volatile u16 *)addr :
			    sh == 2 ? (u32)(int)*(volatile signed char *)addr : (u32)(int)*(volatile short *)addr;
			r[rd] = v;
			put(pc, addr, 0, 2, v);
		} else {
			*(volatile u16 *)addr = r[rd];
			put(pc, addr, 1, 2, r[rd] & 0xffff);
		}
		if (!pre || wb)
			r[rn] = up ? base + off : base - off;
	} else if ((insn & 0x0e000000) == 0x08000000) {			/* several registers */
		u32 n = 0, i, a;

		for (i = 0; i < 16; i++)
			n += insn >> i & 1;
		a = up ? base + (pre ? 4 : 0) : base - 4 * n + (pre ? 0 : 4);
		if (a >> 28 != 0xc || insn & 0x00408000)
			stop(pc, insn, a);
		for (i = 0; i < 15; i++) {
			if (!(insn >> i & 1))
				continue;
			if (load)
				r[i] = *(volatile u32 *)a;
			else
				*(volatile u32 *)a = r[i];
			put(pc, a, !load, 0, r[i]);
			a += 4;
		}
		if (wb && !(load && insn >> rn & 1))
			r[rn] = up ? base + 4 * n : base - 4 * n;
	} else {
		stop(pc, insn, 0);
	}
	perms(0x03000003);
}
