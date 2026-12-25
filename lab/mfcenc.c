// SPDX-License-Identifier: MIT
/*
 * Encodes raw pictures with a firmware through /dev/mfclab, with the commands
 * and registers of the Linux driver (s5p_mfc_opr_v6.c, regs-mfc-v*.h).
 *
 * usage: mfcenc FIRMWARE CODEC WIDTHxHEIGHT INPUT.nv12 OUTPUT [name=value...]
 *   CODEC: 20 H.264, 23 MPEG-4, 24 H.263, 25 VP8, 26 HEVC
 *   names: gop, b, qp, pqp, bqp, rc (1: the frame, 2: with the macroblocks), rate, fps, min, max, react, profile, level, slices (mode),
 *          mbs, bytes, refresh, room (bytes of the stream buffer), opt, copt (options of the format), frames, key (picture that is forced to be a key), 0xADDR=value,
 *          @PICTURE:0xADDR=value (written before this picture)
 *   program=FILE trace=FILE: the recorder, as in mfctool
 * writes OUTPUT and OUTPUT.log: one line per picture: size, type, address of the source, checksum of the reconstruction (sums=1)
 */
#include <arm_acle.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define BUF_SIZE	0x8000000u
#define DEV_CTX		0x100000u
#define INST_CTX	0x200000u
#define STREAM		0x400000u
#define STREAM_SIZE	0x300000u
#define BEHIND		4096		/* bytes behind the stream buffer that are watched */
static uint32_t room = STREAM_SIZE;	/* of the stream buffer, as the driver gives it */
#define SOURCE		0x700000u	/* four pictures of the input */
#define BANK		0x4000000u	/* reconstruction, motion, work memory */
#define EXTRA		0x2f00000u
#define TRACE		0x3000000u
#define TRACE_SIZE	0x1000000u

static int fd;
static volatile uint32_t *regs;
static uint8_t *buf;
static uint32_t base;
#define R(a) regs[(a) / 4]

static uint32_t align(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

static int wait_irq(int ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	uint32_t cmd;

	return poll(&p, 1, ms) <= 0 || read(fd, &cmd, sizeof(cmd)) != sizeof(cmd) ? -1 : (int)cmd;
}
static int command(uint32_t cmd)
{
	R(0x1104) = 0;
	R(0x1100) = cmd;
	R(0x0044) = 1;
	return wait_irq(2000);
}
static uint8_t *load(const char *name, size_t *len)
{
	FILE *f = fopen(name, "rb");
	uint8_t *d;

	if (!f) {
		perror(name);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	*len = ftell(f);
	rewind(f);
	d = malloc(*len + 1);
	*len = fread(d, 1, *len, f);
	fclose(f);
	return d;
}

/* long videos do not fit into the memory as a whole */
static uint8_t *map(const char *name, size_t *len)
{
	int f = open(name, O_RDONLY);
	uint8_t *d;

	*len = f < 0 ? 0 : lseek(f, 0, SEEK_END);
	d = *len ? mmap(NULL, *len, PROT_READ, MAP_PRIVATE, f, 0) : MAP_FAILED;
	if (d == MAP_FAILED) {
		perror(name);
		exit(1);
	}
	return d;
}

static int argc_;
static char **argv_;
static const char *text(const char *name)
{
	size_t n = strlen(name);

	for (int i = 6; i < argc_; i++)
		if (!strncmp(argv_[i], name, n) && argv_[i][n] == '=')
			return argv_[i] + n + 1;
	return NULL;
}
static uint32_t opt(const char *name, uint32_t def)
{
	const char *v = text(name);

	return v ? strtoul(v, NULL, 0) : def;
}

/* as zlib.crc32(). The luma of a reconstruction lies in tiles of 64 x 32 pixels, chroma in lines */
__attribute__((target("crc"))) static uint32_t sum(const uint8_t *p, uint32_t w, uint32_t h, uint32_t stride, int tiles)
{
	uint32_t s = ~0u, x;

	for (uint32_t y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			s = __crc32b(s, tiles ? p[y / 32 * 32 * stride + x / 64 * 2048 + y % 32 * 64 + x % 64] : p[y * stride + x]);
	return ~s;
}

int main(int c, char **v)
{
	uint32_t codec, w, h, mw, mh, lw, lh, stride, luma, chroma, n_dpb, scratch, rl, rc, me, at, inst, frames, n, max, o, rcm, qp, r = 0, dy[8], dc[8];
	size_t fw_len, in_len, x_len;
	uint8_t *fw, *in, *x;
	int ret = 1, last = 0;
	double spent = 0;
	char name[512];
	FILE *out, *log;

	if (c < 6)
		return 2;
	argc_ = c;
	argv_ = v;
	codec = atoi(v[2]);
	sscanf(v[3], "%ux%u", &w, &h);
	fw = load(v[1], &fw_len);
	in = map(v[4], &in_len);
	out = fopen(v[5], "wb");
	snprintf(name, sizeof(name), "%s.log", v[5]);
	log = fopen(name, "w");
	fd = open("/dev/mfclab", O_RDWR);
	if (fd < 0 || ioctl(fd, _IOR('M', 0, uint32_t), &base)) {
		perror("/dev/mfclab");
		return 1;
	}
	buf = mmap(NULL, BUF_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	regs = mmap(NULL, 0x10000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, BUF_SIZE);
	if (buf == MAP_FAILED || regs == MAP_FAILED)
		return 1;

	R(0) = 0;
	memset(buf, 0, STREAM);
	memset(buf + TRACE, 0, TRACE_SIZE);
	memcpy(buf, fw, fw_len);
	if (text("program")) {
		x = load(text("program"), &x_len);
		memcpy(buf + EXTRA, x, x_len);
	}
	R(0x1104) = 0;
	R(0x1100) = 0;
	for (n = 0; n < 1024; n++)
		R(0xf000 + 4 * n) = 0;
	R(0x1070) = 0x1fff;
	R(0x1070) = 0;
	R(0x0054) = base;
	__sync_synchronize();
	R(0) = 1;
	R(0x7120) = 0;
	if (wait_irq(1000) != 12) {
		fprintf(stderr, "the firmware did not start\n");
		return 1;
	}
	R(0xf014) = base + DEV_CTX;
	R(0xf018) = 30 * 1024;
	if (command(1) != 1)
		goto fail;
	R(0xf00c) = codec;
	R(0xf014) = base + INST_CTX;
	R(0xf018) = codec == 20 ? 100 * 1024 : codec == 26 ? 30 * 1024 : 15 * 1024;
	R(0xf0b0) = 0;
	if (command(2) != 2)
		goto fail;
	inst = R(0xf070);

	/* s5p_mfc_set_enc_params() */
	mw = (w + 15) / 16, mh = (h + 15) / 16, lw = (w + 31) / 32, lh = (h + 31) / 32;
	stride = align(w, 16);
	luma = align(mw * mh * 256, 256) + 256;
	chroma = align(mw * mh * 128, 256) + 128;
	rcm = opt("rc", 0);
	room = opt("room", STREAM_SIZE - BEHIND) & ~7u;
	qp = opt("qp", 26);
	R(0xf770) = w;
	R(0xf774) = h;
	R(0xf778) = w;
	R(0xf77c) = h;
	R(0xf780) = 0;
	R(0xfa0c) = opt("gop", 12) | opt("b", 0) << 16;
	r = opt("slices", 0);
	o = 1 << 8 | (r ? 1 << 3 : 0) | (opt("refresh", 0) ? 1 << 4 : 0) | opt("seq", 0) << 2 | opt("skip", 0);
	R(0xf784) = opt("opt", o);
	R(0xfa10) = r;
	R(0xfa14) = opt("mbs", 0);
	R(0xfa18) = opt("bytes", 0) * 8;
	R(0xfa08) = opt("refresh", 0);
	R(0xf020) = 0;
	R(0xf7ac) = 0;
	R(0xf798) = (rcm ? 1 << 9 : 0) | (rcm > 1 ? 1 << 8 : 0) | qp;
	R(0xfa24) = rcm ? opt("rate", 1000000) : 1;
	if (rcm)
		R(0xf7a4) = opt("react", 2);
	R(0xf7b4) = opt("mvh", 32);
	R(0xf7b8) = opt("mvv", 32);
	R(0xf794) = rcm ? 0 : opt("bqp", qp + 2) << 16 | opt("pqp", qp) << 8 | qp;
	if (rcm)
		R(0xfa20) = opt("fps", 25) << 16 | 1;
	r = codec == 20 ? 51 : codec == 26 ? 51 : codec == 25 ? 63 : 31;
	R(0xf79c) = opt("max", r) << 8 | opt("min", codec >= 25 || codec == 20 ? 0 : 1);
	R(0xf7a8) = 0;
	switch (codec) {
	case 20:
		R(0xf788) = opt("level", 40) << 8 | opt("profile", 2);	/* 0 Main, 1 High, 2 Baseline, 3 constrained: see the driver */
		R(0xfb54) = opt("copt", 0);
		break;
	case 23:
		R(0xf788) = opt("level", 5) << 8 | opt("profile", 0);
		break;
	case 24:
		R(0xf788) = 1 << 4;
		break;
	case 25:
		R(0xf788) = opt("profile", 0);
		R(0xfdb0) = opt("copt", 1 << 12);
		break;
	case 26:
		R(0xf788) = opt("level", 93) | 0;
		R(0xf788) = opt("tier", 0) << 16 | opt("level", 93) << 8 | opt("profile", 0);
		R(0xfdd4) = opt("copt", 0);
		break;
	}
	R(0xf9ec) = stride;
	R(0xf9f0) = stride;
	for (n = 6; n < (uint32_t)c; n++)
		if (!strncmp(v[n], "0x", 2) && strchr(v[n], '='))
			R(strtoul(v[n], NULL, 16)) = strtoul(strchr(v[n], '=') + 1, NULL, 0);
	R(0xf9f8) = base + STREAM;
	R(0xf9fc) = room;
	R(0xf008) = inst;
	if ((r = command(3)) != 3)
		goto fail;
	n = R(0xfa80);
	fprintf(log, "header %u bytes, %u pictures, scratch %#x\n", n, R(0xf890), R(0xf894));
	fwrite(buf + STREAM, 1, n, out);

	/* s5p_mfc_alloc_codec_buffers_v6() */
	n_dpb = R(0xf890);
	scratch = align(R(0xf894), 256);
	if (codec == 26) {
		rl = align(lw * 32, 64) * align(lh * 32, 32) + 64;
		rc = align(lw * 32, 64) * lh * 16 + 64;
		me = align((lw + 3) * (lh + 3) * 32 + (lh * 128 + 1280) * ((lw + 3) / 4), 16);
	} else {
		rl = align(mw * 16, 64) * align(mh * 16, 32) + 64;
		rc = align(mw * 16, 64) * mh * 8 + 64;
		me = (mw + 3) * (mh + 3) * 8 + (mh * 64 + 1280) * ((mw + 7) / 8);
		me = align(me + (codec == 20 ? (mw * mh + 63) / 64 * 32 : codec == 25 ? 0 : (mw * mh + 127) / 128 * 16), 16);
	}
	at = BANK;
	if (!n_dpb || n_dpb > 8 || BANK + n_dpb * (rl + rc + me) + scratch > BUF_SIZE) {
		fprintf(stderr, "%u pictures\n", n_dpb);
		goto end;
	}
	memset(buf + BANK, 0xa5, n_dpb * (rl + rc + me) + scratch + 0x1000);
	for (n = 0; n < n_dpb; n++, at += rl)
		R(0xf8c0 + 4 * n) = base + (dy[n] = at);
	for (n = 0; n < n_dpb; n++, at += rc)
		R(0xf904 + 4 * n) = base + (dc[n] = at);
	for (n = 0; n < n_dpb; n++, at += me)
		R(0xf948 + 4 * n) = base + at;
	R(0xf98c) = base + at;
	R(0xf990) = scratch;
	at += scratch;
	R(0xf994) = base + at;
	R(0xf998) = base + at;
	R(0xf008) = inst;
	if ((r = command(4)) != 4)
		goto fail;

	frames = in_len / (w * h * 3 / 2);
	max = opt("frames", frames);
	for (n = 0;; n++) {
		uint32_t s = SOURCE + (n & 3) * align(luma + chroma, 4096), size;
		struct timespec a, b;

		last = n >= max;
		if (!last) {
			const uint8_t *p = in + (size_t)(n % frames) * (w * h * 3 / 2);

			for (uint32_t y = 0; y < h + h / 2; y++)
				memcpy(buf + s + (y < h ? 0 : luma) + (y < h ? y : y - h) * stride, p + y * w, w);
			R(0xf9e0) = base + s;
			R(0xf9e4) = base + s + luma;
			R(0xf9e8) = 0;
		} else {			/* only fetch what is waiting */
			R(0xf9e0) = R(0xf9e4) = R(0xf9e8) = 0;
		}
		R(0xf9f8) = base + STREAM;
		R(0xf9fc) = room;
		memset(buf + STREAM + room, 0x5a, BEHIND);	/* nothing may be written there */
		R(0xfa1c) = opt("key", ~0u) == n;
		if (rcm)
			R(0xfa20) = opt("fps", 25) << 16 | 1;
		R(0xfa10) = opt("slices", 0);
		R(0xf008) = inst;
		R(0xfa04) = 0;
		for (o = 6; o < (uint32_t)c; o++) {	/* @PICTURE:0xADDR=value: only now */
			char *e;

			if (v[o][0] == '@' && strtoul(v[o] + 1, &e, 0) == n && *e == ':' && strchr(e, '='))
				R(strtoul(e + 1, NULL, 16)) = strtoul(strchr(e, '=') + 1, NULL, 0);
		}
		__sync_synchronize();
		clock_gettime(CLOCK_MONOTONIC, &a);
		r = command(last || (opt("eos", 0) && n + 1 == max) ? 9 : 5);	/* eos: the last picture comes with the command for the end */
		clock_gettime(CLOCK_MONOTONIC, &b);
		spent += (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
		while (r == 15) {		/* one slice: go on with another buffer */
			size = R(0xfa80);
			fprintf(log, "%u: a slice, %u bytes, type %u, source %#x\n", n, size, R(0xfa84), R(0xfa70));
			fwrite(buf + STREAM, 1, size, out);
			memset(buf + STREAM, 0x55, size);
			__sync_synchronize();
			r = command(5);
		}
		for (o = BEHIND; o && *(uint64_t *)(buf + STREAM + room + o - 8) == 0x5a5a5a5a5a5a5a5aull; o -= 8)
			;
		if (o)
			fprintf(stderr, "BEHIND the stream buffer: picture %u, %u bytes\n", n, o);
		if (r != 13 && r != 9 && !(last && r == 14))
			goto fail;
		size = R(0xfa80);
		fwrite(buf + STREAM, 1, size, out);
		fprintf(log, "%u: answer %u, %u bytes, type %u, count %u, source %#x", n, r, size, R(0xfa84), R(0xfa88), R(0xfa70) - base);
		for (uint32_t k = 0; k < n_dpb && opt("sums", 0) && size; k++)
			if (R(0xfa9c) - base == dy[k])
				fprintf(log, ", %08x/%08x", sum(buf + dy[k], w, h, align(codec == 26 ? lw * 32 : mw * 16, 64), 1), sum(buf + dc[k], w, h / 2, align(codec == 26 ? lw * 32 : mw * 16, 64), 0));
		if (R(0xfaec))
			fprintf(log, ", q %u", R(0xfaec));
		fprintf(log, "\n");
		if (text("recon") && size) {	/* the reconstruction as it lies in the memory */
			FILE *g = fopen(text("recon"), "wb");

			fwrite(buf + R(0xfa9c) - base, 1, rl, g);
			fwrite(buf + R(0xfaa0) - base, 1, rc, g);
			fclose(g);
		}
		if (last && !size)
			break;
		if (n > max + 8)
			break;
	}
	fprintf(stderr, "%u pictures, %ld bytes, %.2f ms each\n", max, ftell(out), spent / (n + 1));
	ret = 0;
	goto end;
fail:
	fprintf(stderr, "command failed: answer %d, error %#x, state %#x, debug %#x %#x\n", (int)r, R(0xf074), R(0x7124), R(0x0050), R(0x004c));
end:
	fclose(out);
	fclose(log);
	if (text("trace")) {
		FILE *t = fopen(text("trace"), "wb");

		n = *(uint32_t *)(buf + TRACE);
		fwrite(buf + TRACE, 1, text("program") && n < TRACE_SIZE / 16 - 1 ? 16 * (n + 1) : TRACE_SIZE, t);
		fclose(t);
	}
	return ret;
}
