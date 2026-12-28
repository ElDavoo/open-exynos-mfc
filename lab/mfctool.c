// SPDX-License-Identifier: MIT
/*
 * mfctool: runs a firmware on the Exynos 7870 video codec through mfclab and
 * decodes a stream with the command sequence of the Linux driver
 *
 * usage: mfctool FIRMWARE CODEC STREAM OUTPUT [-x PROGRAM] [-t TRACE] [-n FRAMES] [-m] [-v]
 *   STREAM: access units, each with a 32 bit little endian length in front
 *   OUTPUT: NV12 pictures in display order, without padding; with -m an MD5 sum for each
 *   TRACE:  copy of the last 16 MiB of the shared buffer, for the firmware's log
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define BUF_SIZE	0x8000000u
#define LAB_BASE	_IOR('M', 0, uint32_t)
/* the shared buffer */
#define FW_SIZE		0x100000u
#define DEV_CTX		0x100000u
#define INST_CTX	0x200000u
#define INST_CTX_SIZE	0x200000u
#define CPB		0x400000u
#define CPB_SIZE	0x300000u
#define SCRATCH		0x700000u
#define SCRATCH_MAX	0x200000u
#define MV		0x900000u
#define DPB		0x1000000u
#define EXTRA		0x2f00000u	/* second program, linked to this address */
#define TRACE		0x3000000u
#define TRACE_SIZE	0x1000000u

static volatile uint32_t *regs;
static uint8_t *buf;
static uint32_t base;
static int fd, verbose, sums;

#define R(off) regs[(off) / 4]

/* to the kernel log as well, which survives a crash */
#define LOG(...) do { fprintf(stderr, __VA_ARGS__); if (kmsg >= 0) dprintf(kmsg, "mfctool: " __VA_ARGS__); } while (0)
static int kmsg = -1;

static void die(const char *what)
{
	fprintf(stderr, "%s: %s\n", what, strerror(errno));
	exit(1);
}

static void *load(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	void *p;

	if (!f)
		die(path);
	fseek(f, 0, SEEK_END);
	*len = ftell(f);
	rewind(f);
	p = calloc(1, *len + 8192 + 512);
	if (!p || fread(p, 1, *len, f) != *len)
		die(path);
	fclose(f);
	return p;
}

static int wait_irq(int ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	uint32_t cmd;

	if (poll(&p, 1, ms) <= 0 || read(fd, &cmd, sizeof(cmd)) != sizeof(cmd))
		return -1;
	if (verbose)
		LOG("<- %u error %#x\n", cmd, R(0xf074));
	return cmd;
}

static double spent, longest;
static uint32_t runs;
static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static int command(uint32_t cmd)
{
	double t = now();
	int r;

	if (verbose)
		LOG("-> %u\n", cmd);
	if (verbose)
		LOG("state %#x cmd %u\n", R(0x7124), R(0x1100));
	R(0x1104) = 0;
	R(0x1100) = cmd;
	R(0x0044) = 1;
	r = wait_irq(2000);
	if (cmd == 5) {
		t = now() - t;
		spent += t;
		longest = t > longest ? t : longest;
		runs++;
	}
	return r;
}

static void stream(const uint8_t *data, uint32_t len)
{
	memcpy(buf + CPB, data, len);
	if (getenv("BEHIND_DATA"))			/* old data behind the new, as in a buffer used again: here the next picture */
		memcpy(buf + CPB + len, data + len + 4, 8192);
	else
		memset(buf + CPB + len, 0, 512);
	__sync_synchronize();
	R(0xf5d0) = len;
	R(0xf5b0) = base + CPB;
	R(0xf5b4) = CPB_SIZE;
	R(0xf5c0) = 0;
}

/* RFC 1321, one picture at a time */
struct md5 { uint32_t h[4]; uint64_t n; uint8_t b[64]; };

static void md5_block(uint32_t *h, const uint8_t *p)
{
	static const uint8_t s[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
	static uint32_t k[64], ready;
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], w[16];

	if (!ready) {
		for (int i = 0; i < 64; i++)
			k[i] = (uint32_t)(int64_t)__builtin_floor(__builtin_fabs(__builtin_sin(i + 1)) * 4294967296.0);
		ready = 1;
	}
	memcpy(w, p, 64);
	for (int i = 0; i < 64; i++) {
		uint32_t f, g, t;

		switch (i >> 4) {
		case 0: f = (b & c) | (~b & d); g = i; break;
		case 1: f = (d & b) | (~d & c); g = (5 * i + 1) & 15; break;
		case 2: f = b ^ c ^ d; g = (3 * i + 5) & 15; break;
		default: f = c ^ (b | ~d); g = (7 * i) & 15;
		}
		t = a + f + k[i] + w[g];
		a = d;
		d = c;
		c = b;
		b += t << s[(i >> 4) * 4 + (i & 3)] | t >> (32 - s[(i >> 4) * 4 + (i & 3)]);
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
}

static void md5_add(struct md5 *m, const uint8_t *p, size_t n)
{
	while (n) {
		size_t at = m->n & 63, k = 64 - at < n ? 64 - at : n;

		memcpy(m->b + at, p, k);
		m->n += k;
		p += k;
		n -= k;
		if (!(m->n & 63))
			md5_block(m->h, m->b);
	}
}

static void md5_end(struct md5 *m, FILE *out)
{
	uint64_t bits = m->n * 8;
	uint8_t pad = 0x80;

	md5_add(m, &pad, 1);
	for (pad = 0; (m->n & 63) != 56;)
		md5_add(m, &pad, 1);
	md5_add(m, (uint8_t *)&bits, 8);
	for (int i = 0; i < 16; i++)
		fprintf(out, "%02x", ((uint8_t *)m->h)[i]);
	fprintf(out, "\n");
}

static uint32_t align(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

/*
 * The driver gives exactly the memory that the firmware asked for, and an access
 * behind it is a fatal fault. Here there is room: mark it, and look at it later.
 */
#define BEHIND	0xa5
static void room(uint32_t from, uint32_t to, int check, const char *name)
{
	uint32_t i;

	if (to > from + 0x10000)
		to = from + 0x10000;
	if (!check) {
		memset(buf + from, BEHIND, to - from);
		return;
	}
	for (i = from; i < to; i++)
		if (buf[i] != BEHIND) {
			fprintf(stderr, "BEHIND the %s: written at %#x of %#x\n", name, i - from, to - from);
			return;
		}
}

int main(int argc, char **argv)
{
	uint32_t w, h, shown = 0, stride, luma, chroma, mv_size, scratch, n_dpb, n_mv, inst, a, frames = 0, max = ~0u;
	const char *trace = NULL, *extra = NULL;
	size_t fw_len, s_len, pos = 0;
	uint8_t *fw, *s;
	FILE *out;
	int commands = 0, r, opt, codec, done = 0, changing = 0, slept = 0;
	uint32_t offset = 0;

	while ((opt = getopt(argc, argv, "t:n:x:vm")) != -1)
		switch (opt) {
		case 't': trace = optarg; break;
		case 'm': sums = 1; break;
		case 'x': extra = optarg; break;
		case 'n': max = atoi(optarg); break;
		case 'v': verbose = 1; kmsg = open("/dev/kmsg", O_WRONLY); break;
		default: return 2;
		}
	if (argc - optind != 4)
		return 2;
	argv += optind;
	fw = load(argv[0], &fw_len);
	codec = atoi(argv[1]);
	s = load(argv[2], &s_len);
	out = fopen(argv[3], "wb");
	if (!out)
		die(argv[3]);

	fd = open("/dev/mfclab", O_RDWR);
	if (fd < 0 || ioctl(fd, LAB_BASE, &base))
		die("/dev/mfclab");
	buf = mmap(NULL, BUF_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	regs = mmap(NULL, 0x10000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, BUF_SIZE);
	if (buf == MAP_FAILED || regs == MAP_FAILED)
		die("mmap");

	/* reset and start, as s5p_mfc_init_hw() */
	R(0x0000) = 0;
	memset(buf, 0, CPB);
	memset(buf + TRACE, 0, TRACE_SIZE);
	if (getenv("FILL"))		/* what the work memory contains before */
		memset(buf + SCRATCH, strtoul(getenv("FILL"), NULL, 0), SCRATCH_MAX);
	if (getenv("FILL"))
		memset(buf + MV, strtoul(getenv("FILL"), NULL, 0), 0x700000);
	memset(buf + DPB, 0, (extra || trace ? EXTRA : BUF_SIZE) - DPB);	/* no pictures of the last run, that would hide faults */
	memcpy(buf, fw, fw_len);
	if (extra) {
		size_t n;
		uint8_t *x = load(extra, &n);

		memcpy(buf + EXTRA, x, n);
	}
	R(0x1104) = 0;
	R(0x1100) = 0;
	for (int i = 0; i < 1024; i++)
		R(0xf000 + 4 * i) = 0;
	R(0x1070) = 0x1fff;
	R(0x1070) = 0;
	R(0x0054) = base;
	__sync_synchronize();
	R(0x0000) = 1;
	R(0x7120) = 0;
	if (wait_irq(1000) != 12) {
		fprintf(stderr, "the firmware did not start\n");
		goto end;
	}
	R(0xf014) = base + DEV_CTX;
	R(0xf018) = 30 * 1024;
	if (command(1) != 1)
		goto fail;
	fprintf(stderr, "firmware %06x\n", R(0xf000));

	R(0xf00c) = codec;
	R(0xf014) = base + INST_CTX;
	R(0xf018) = codec && codec != 17 ? 20 * 1024 : INST_CTX_SIZE;
	R(0xf0b0) = 0;
	if (command(2) != 2)
		goto fail;
	inst = R(0xf070);

restart:
	/* the first access unit holds the parameter sets */
	memcpy(&a, s + pos, 4);
	stream(s + pos + 4, a);
	R(0xf0b4) = 1u << 15 | 4 << 8;
	R(0xf0c8) = 0x8020000;
	R(0xf154) = 0;
	R(0xf020) = 0;		/* NV12 */
	R(0xf0c4) = 0;
	if (getenv("SIZE_HINT")) {	/* for streams without their size, WxH */
		char *p;

		R(0xf0bc) = strtoul(getenv("SIZE_HINT"), &p, 10);
		R(0xf0c0) = strtoul(p + 1, NULL, 10);
	}
	R(0xf008) = inst;
	if (command(3) != 3)
		goto fail;
	w = R(0xf600), h = R(0xf604);
	n_dpb = R(0xf0f0), n_mv = R(0xf100), scratch = align(R(0xf108), 256);
	fprintf(stderr, "%ux%u, %u pictures, %u vector buffers, scratch %#x, luma %#x chroma %#x\n", w, h, n_dpb, n_mv,
		scratch, R(0xf0f4), R(0xf0f8));
	if (!w || !h || w > 8192 || h > 8704)
		goto end;

	stride = align(w, 16);
	a = align(h, 64);
	luma = align(align(stride, 16) * align(a, 16), 256) + 64;
	chroma = align(align(stride, 16) * align(a / 2, 16), 256) + 64;
	mv_size = codec == 17 ? align(w, 64) / 64 * (align(h, 64) / 64) * 256 + 512 : align(w, 16) / 16 * (align(h, 32) / 16) * 64 + 512;
	n_dpb += 2;

	if (scratch > (codec == 8 ? DPB - SCRATCH : SCRATCH_MAX) || MV + n_mv * mv_size > DPB ||
	    DPB + n_dpb * (align(luma, 4096) + align(chroma, 4096)) > (extra || trace ? EXTRA : BUF_SIZE)) {
		fprintf(stderr, "the pictures do not fit\n");
		goto end;
	}
	R(0xf130) = n_dpb;
	R(0xf144) = luma;
	R(0xf148) = chroma;
	R(0xf138) = stride;
	R(0xf13c) = stride;
	R(0xf560) = base + SCRATCH;
	R(0xf564) = scratch;
	R(0xf150) = mv_size;
	R(0xf134) = n_mv;
	for (uint32_t i = 0; i < n_dpb; i++) {
		uint32_t p = DPB + i * (align(luma, 4096) + align(chroma, 4096));

		R(0xf160 + 4 * i) = base + p;
		R(0xf260 + 4 * i) = base + p + align(luma, 4096);
	}
	for (uint32_t i = 0; i < n_mv; i++)
		R(0xf460 + 4 * i) = base + MV + i * mv_size;
#define ROOM(check) do { \
		room(SCRATCH + scratch, scratch > SCRATCH_MAX ? SCRATCH + scratch : SCRATCH + SCRATCH_MAX, check, "work memory"); \
		room(MV + n_mv * mv_size, DPB, check, "motion vectors"); \
		for (uint32_t i = 0; i < n_dpb; i++) { \
			uint32_t p = DPB + i * (align(luma, 4096) + align(chroma, 4096)); \
			room(p + luma, p + align(luma, 4096), check, "luma"); \
			room(p + align(luma, 4096) + chroma, p + align(luma, 4096) + align(chroma, 4096), check, "chroma"); \
		} \
	} while (0)
	ROOM(0);
	R(0xf008) = inst;
	if (command(4) != 4)
		goto fail;

	while (!done && frames < max) {
		uint32_t st, size = 0;
		int last = pos + 4 > s_len || changing;
		size_t from = pos;

		if (!last) {
			memcpy(&a, s + pos, 4);
			stream(s + pos + 4, a);
			size = a;
			pos += 4 + a;
		} else {
			R(0xf5d0) = 0;
		}
		/* what the driver does on sleep: the processor starts anew, only the memory stays */
		if (getenv("SLEEP") && frames && !((frames + 1) % atoi(getenv("SLEEP"))) && !slept) {
			uint32_t keep[4] = { R(0xf5d0), R(0xf5b0), R(0xf5b4), R(0xf5c0) };

			slept = 1;
			if (command(7) != 7)
				goto fail;
			/* there the power goes off: here nothing may be left on the bus */
			R(0x7110) = 1;
			for (uint32_t i = 0; i < 1000000 && !(R(0x7110) & 2); i++)
				;
			R(0x0000) = 0;
			R(0x1104) = 0;
			R(0x1100) = 0;
			for (uint32_t i = 0; i < 1024; i++)
				R(0xf000 + 4 * i) = 0;
			R(0x1070) = 0x1fff;
			R(0x1070) = 0;
			R(0x0054) = base;
			__sync_synchronize();
			R(0x0000) = 1;
			R(0x7120) = 0;
			if (wait_irq(1000) != 12 || command(8) != 8) {
				fprintf(stderr, "it does not wake up\n");
				goto fail;
			}
			R(0xf5d0) = keep[0], R(0xf5b0) = keep[1], R(0xf5b4) = keep[2], R(0xf5c0) = keep[3];
		} else {
			slept = 0;
		}
		R(0xf5bc) = ((1u << n_dpb) - 1) & ~shown;	/* the driver keeps the last one for the display */
		shown = 0;
		R(0xf5c4) = 0;
		R(0xf5c0) = offset;
		/* for a test firmware built with -DLAB: registers it writes before each start of the core, "2674=1,2678=0" */
		R(0xf7f8) = 0;
		if (getenv("POKE")) {
			char *p = getenv("POKE");

			for (a = 0; *p && a < 32; a++) {
				R(0xf700 + 8 * a) = strtoul(p, &p, 16);
				R(0xf704 + 8 * a) = strtoul(p + 1, &p, 16);
				if (*p)
					p++;
			}
			R(0xf7f8) = a;
		}
		R(0xf008) = inst;
		r = command(last ? 9 : 5);
		if (r < 0)
			goto fail;
		st = R(0xf608);
		if (st >> 4 & 3) {
			ROOM(1);
			/* another size: fetch the remaining pictures, then begin again */
			changing = 1;
			pos = from;
			continue;
		}
		if (verbose)
			LOG("display %#x at %#x type %u, decoded %#x at %#x type %u, used %u\n", st, R(0xf60c),
				R(0xf618), R(0xf644), R(0xf648), R(0xf654), R(0xf664));
		if (getenv("DUMPAT") && !last && ++commands == atoi(getenv("DUMPAT")))	/* DUMPLIST=1014,a100: these registers after a picture */
			for (char *p = getenv("DUMPLIST"); p && *p; p += *p == ',')
				a = strtoul(p, &p, 16), fprintf(stderr, "R %x %x\n", a, R(a));
		if (getenv("NOTES"))		/* what a test firmware left in unused registers: their number, then pairs */
			for (a = 0, fprintf(stderr, "notes"); a <= R(0xf800) && a < 120 && (a < R(0xf800) || (fputc('\n', stderr), 0)); a++)
				fprintf(stderr, " %x:%x", R(0xf804 + 8 * a), R(0xf808 + 8 * a));
		R(0xf800) = 0;
		if ((st & 7) == 1 || (st & 7) == 2) {
			uint32_t y = R(0xf60c) - base, c = R(0xf610) - base;

			uint32_t c1 = R(0xf61c), c2 = R(0xf620);	/* right:left, bottom:top */
			uint32_t left = c1 & 0xffff, top = c2 & 0xffff;
			uint32_t cw = w - left - (c1 >> 16), ch = h - top - (c2 >> 16);

			shown = 1u << (y - DPB) / (align(luma, 4096) + align(chroma, 4096));
			if (y < BUF_SIZE && c < BUF_SIZE) {
				__sync_synchronize();
				struct md5 m = { { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 }, 0, { 0 } };

				for (uint32_t i = 0; i < ch + (ch + 1) / 2; i++) {
					uint8_t *l = i < ch ? buf + y + (top + i) * stride + left :
							      buf + c + (top / 2 + i - ch) * stride + left;

					if (sums)
						md5_add(&m, l, i < ch ? cw : (cw + 1) & ~1u);
					else
						fwrite(l, 1, i < ch ? cw : (cw + 1) & ~1u, out);
				}
				if (sums)
					md5_end(&m, out);
			}
			frames++;
		}
		if (!last && (st & 7) == 2) {
			pos = from;		/* only shown, not decoded: once more */
		} else if (!last && (codec == 3 || codec == 8)) {
			/* like the driver: a second picture in the same buffer */
			offset += R(0xf664);
			if (offset + 4 < size)
				pos = from;
			else
				offset = 0;
		}
		if (last && ((st & 7) == 3 || r == 9 || (st & 7) == 0))
			done = 1;
		if (done && changing) {
			done = changing = 0;
			shown = 0;
			goto restart;
		}
	}
	if (getenv("DUMPREGS"))		/* the state of the decoder core after the last picture */
		for (a = 0x1000; a < 0xb100; a += 4)
			if ((a >> 12) != 3 && (a >> 12) != 7 && (a < 0x3000 || a >= 0x5000))
				fprintf(stderr, "R %x %x\n", a, R(a));
	if (getenv("DUMPMEM")) {	/* the work memory */
		FILE *m = fopen(getenv("DUMPMEM"), "wb");

		fwrite(buf + SCRATCH, 1, SCRATCH_MAX, m);
		fclose(m);
	}
	ROOM(1);
	if (getenv("TIME"))
		fprintf(stderr, "TIME %.2f ms per command, longest %.2f, %u commands\n", spent / runs, longest, runs);
	fprintf(stderr, "%u pictures\n", frames);
	goto end;
fail:
	fprintf(stderr, "stopped after %u pictures\n", frames);
	fprintf(stderr, "command failed, error %#x, state %#x, debug %#x %#x\n", R(0xf074), R(0x7124), R(0x0050), R(0x004c));
end:
	fclose(out);
	if (trace) {
		FILE *t = fopen(trace, "wb");

		if (t) {
			uint32_t n = *(uint32_t *)(buf + TRACE);	/* the recorder's count of 16 byte entries */

			fwrite(buf + TRACE, 1, extra && n < TRACE_SIZE / 16 - 1 ? 16 * (n + 1) : TRACE_SIZE, t);
			fclose(t);
		}
	}
	return !frames;
}
