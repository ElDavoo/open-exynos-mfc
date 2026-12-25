// SPDX-License-Identifier: MIT
/*
 * Encodes through the Linux driver itself, for the controls that Android does not use.
 *
 * usage: v4l2enc avc|hevc|vp8|mpeg4|h263 WxH IN.nv12 OUT.es [name=value...]
 *   frames=30 fps=30 key=N (ask for a key picture at N) leave=N (do not code picture N)
 *   at=N newrate=R (another bit rate from picture N on) stop=N (drain after N, then go on),
 *   and the controls below. All controls are set in the order of the command line.
 * writes OUT.es and OUT.es.log (one line per buffer: bytes, flags (1 key, 2 headers), time)
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define C(name, id) { #name, V4L2_CID_MPEG_ ## id }
static const struct { const char *name; unsigned id; } controls[] = {
	C(gop, VIDEO_GOP_SIZE), C(rc, VIDEO_FRAME_RC_ENABLE), C(mbrc, VIDEO_MB_RC_ENABLE), C(rate, VIDEO_BITRATE), C(react, MFC51_VIDEO_RC_REACTION_COEFF),
	C(joined, VIDEO_HEADER_MODE), C(repeat, VIDEO_PREPEND_SPSPPS_TO_IDR), C(slices, VIDEO_MULTI_SLICE_MODE), C(mbs, VIDEO_MULTI_SLICE_MAX_MB),
	C(bytes, VIDEO_MULTI_SLICE_MAX_BYTES), C(refresh, VIDEO_CYCLIC_INTRA_REFRESH_MB), C(pad, MFC51_VIDEO_PADDING), C(padyuv, MFC51_VIDEO_PADDING_YUV),
	C(skip, MFC51_VIDEO_FRAME_SKIP_MODE), C(vbv, VIDEO_VBV_SIZE), C(cpb, VIDEO_H264_CPB_SIZE), C(mvh, VIDEO_MV_H_SEARCH_RANGE), C(mvv, VIDEO_MV_V_SEARCH_RANGE),
	C(b, VIDEO_B_FRAMES), C(hprofile, VIDEO_H264_PROFILE), C(hlevel, VIDEO_H264_LEVEL), C(mlevel, VIDEO_MPEG4_LEVEL), C(mprofile, VIDEO_MPEG4_PROFILE),
	C(lf, VIDEO_H264_LOOP_FILTER_MODE), C(alpha, VIDEO_H264_LOOP_FILTER_ALPHA), C(beta, VIDEO_H264_LOOP_FILTER_BETA), C(cabac, VIDEO_H264_ENTROPY_MODE),
	C(t8x8, VIDEO_H264_8X8_TRANSFORM), C(hqi, VIDEO_H264_I_FRAME_QP), C(hqp, VIDEO_H264_P_FRAME_QP), C(hmin, VIDEO_H264_MIN_QP), C(hmax, VIDEO_H264_MAX_QP),
	C(sar, VIDEO_H264_VUI_SAR_ENABLE), C(saridc, VIDEO_H264_VUI_SAR_IDC), C(sarw, VIDEO_H264_VUI_EXT_SAR_WIDTH), C(sarh, VIDEO_H264_VUI_EXT_SAR_HEIGHT),
	C(closed, VIDEO_GOP_CLOSURE), C(iperiod, VIDEO_H264_I_PERIOD), C(mqi, VIDEO_MPEG4_I_FRAME_QP), C(mqp, VIDEO_MPEG4_P_FRAME_QP), C(mmin, VIDEO_MPEG4_MIN_QP),
	C(mmax, VIDEO_MPEG4_MAX_QP), C(xqi, VIDEO_H263_I_FRAME_QP), C(xqp, VIDEO_H263_P_FRAME_QP), C(xmin, VIDEO_H263_MIN_QP), C(xmax, VIDEO_H263_MAX_QP),
	C(vqi, VIDEO_VPX_I_FRAME_QP), C(vqp, VIDEO_VPX_P_FRAME_QP), C(vmin, VIDEO_VPX_MIN_QP), C(vmax, VIDEO_VPX_MAX_QP), C(parts, VIDEO_VPX_NUM_PARTITIONS),
	C(no4x4, VIDEO_VPX_IMD_DISABLE_4X4), C(vprofile, VIDEO_VP8_PROFILE), C(refs, VIDEO_REF_NUMBER_FOR_PFRAMES), C(eqi, VIDEO_HEVC_I_FRAME_QP),
	C(eqp, VIDEO_HEVC_P_FRAME_QP), C(emin, VIDEO_HEVC_MIN_QP), C(emax, VIDEO_HEVC_MAX_QP), C(eprofile, VIDEO_HEVC_PROFILE), C(elevel, VIDEO_HEVC_LEVEL),
	C(tier, VIDEO_HEVC_TIER), C(efps, VIDEO_HEVC_FRAME_RATE_RESOLUTION), C(etype, VIDEO_HEVC_REFRESH_TYPE), C(eperiod, VIDEO_HEVC_REFRESH_PERIOD),
	C(constrained, VIDEO_HEVC_CONST_INTRA_PRED), C(lossless, VIDEO_HEVC_LOSSLESS_CU), C(wavefront, VIDEO_HEVC_WAVEFRONT), C(elf, VIDEO_HEVC_LOOP_FILTER_MODE),
	C(ebeta, VIDEO_HEVC_LF_BETA_OFFSET_DIV2), C(etc, VIDEO_HEVC_LF_TC_OFFSET_DIV2), C(strong, VIDEO_HEVC_STRONG_SMOOTHING), C(tmv, VIDEO_HEVC_TMV_PREDICTION),
	C(merge, VIDEO_HEVC_MAX_NUM_MERGE_MV_MINUS1), C(htype, VIDEO_HEVC_HIER_CODING_TYPE), C(layers, VIDEO_HEVC_HIER_CODING_LAYER), C(hierqp, VIDEO_HEVC_HIER_QP),
	C(l0, VIDEO_HEVC_HIER_CODING_L0_QP), C(l1, VIDEO_HEVC_HIER_CODING_L1_QP), C(l2, VIDEO_HEVC_HIER_CODING_L2_QP),
	C(r0, VIDEO_HEVC_HIER_CODING_L0_BR), C(r1, VIDEO_HEVC_HIER_CODING_L1_BR), C(r2, VIDEO_HEVC_HIER_CODING_L2_BR),
};
static const struct { const char *name; unsigned fourcc; } codecs[] = {
	{ "avc", V4L2_PIX_FMT_H264 }, { "hevc", V4L2_PIX_FMT_HEVC }, { "vp8", V4L2_PIX_FMT_VP8 }, { "mpeg4", V4L2_PIX_FMT_MPEG4 }, { "h263", V4L2_PIX_FMT_H263 },
};
#define IN	V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE
#define OUT	V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
#define N	8

static int fd;
static struct { void *p[2]; unsigned len[2]; } mem[2][32];
static unsigned count[2], planes[2];

static int call(unsigned long req, void *arg, const char *name)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	if (r < 0 && name)
		fprintf(stderr, "%s: %s\n", name, strerror(errno));
	return r;
}
static int control(unsigned id, int val, const char *name)
{
	struct v4l2_ext_control c = { .id = id, .value = val };
	struct v4l2_ext_controls s = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };

	return call(VIDIOC_S_EXT_CTRLS, &s, name);
}
static int buffers(unsigned type, unsigned n)
{
	struct v4l2_requestbuffers r = { .count = n, .type = type, .memory = V4L2_MEMORY_MMAP };
	unsigned k = type == IN, i, j;

	if (call(VIDIOC_REQBUFS, &r, "REQBUFS") < 0)
		return -1;
	count[k] = r.count;
	for (i = 0; i < r.count; i++) {
		struct v4l2_plane p[2] = { 0 };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i, .length = planes[k], .m.planes = p };

		if (call(VIDIOC_QUERYBUF, &b, "QUERYBUF") < 0)
			return -1;
		for (j = 0; j < planes[k]; j++) {
			mem[k][i].len[j] = p[j].length;
			mem[k][i].p[j] = mmap(NULL, p[j].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, p[j].m.mem_offset);
			if (mem[k][i].p[j] == MAP_FAILED)
				return perror("mmap"), -1;
		}
	}
	return 0;
}
static int queue(unsigned type, unsigned i, const unsigned *used, long long us)
{
	struct v4l2_plane p[2] = { 0 };
	unsigned k = type == IN, j;
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i, .length = planes[k], .m.planes = p };

	for (j = 0; j < planes[k]; j++) {
		p[j].length = mem[k][i].len[j];
		p[j].bytesused = used ? used[j] : 0;
	}
	b.timestamp.tv_sec = us / 1000000;
	b.timestamp.tv_usec = us % 1000000;
	return call(VIDIOC_QBUF, &b, "QBUF");
}
static int opt(int c, char **v, const char *name, int def)
{
	int i;

	for (i = 5; i < c; i++)
		if (!strncmp(v[i], name, strlen(name)) && v[i][strlen(name)] == '=')
			def = atoi(v[i] + strlen(name) + 1);
	return def;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int c, char **v)
{
	unsigned w = 0, h = 0, i, k, n = 0, done = 0, frames, fps, fourcc = 0, stop;
	struct v4l2_format f = { .type = OUT };
	struct v4l2_streamparm parm = { .type = IN };
	int type, idle = 0, bad = 0, stopped = 0;
	char name[300];
	const unsigned char *in;
	size_t size;
	struct stat st;
	FILE *es, *log;
	double start, last;
	int src;

	if (c < 5 || sscanf(v[2], "%ux%u", &w, &h) != 2)
		return fprintf(stderr, "usage: see the source\n"), 1;
	for (i = 0; i < 5; i++)
		if (!strcmp(v[1], codecs[i].name))
			fourcc = codecs[i].fourcc;
	for (i = 0; i < 64; i++) {
		struct v4l2_capability cap;

		snprintf(name, sizeof(name), "/dev/video%u", i);
		fd = open(name, O_RDWR | O_NONBLOCK);
		if (fd >= 0 && !ioctl(fd, VIDIOC_QUERYCAP, &cap) && strstr((char *)cap.card, "mfc-enc"))
			break;
		if (fd >= 0)
			close(fd);
	}
	src = open(v[3], O_RDONLY);
	size = w * h * 3 / 2;
	if (i == 64 || src < 0 || fstat(src, &st) || (size_t)st.st_size < size)
		return fprintf(stderr, "no encoder, or no input\n"), 1;
	in = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, src, 0);
	es = fopen(v[4], "wb");
	snprintf(name, sizeof(name), "%s.log", v[4]);
	log = fopen(name, "w");
	if (!es || !log)
		return perror(v[4]), 1;
	frames = opt(c, v, "frames", 30);
	fps = opt(c, v, "fps", 30);
	stop = opt(c, v, "stop", -1);

	f.fmt.pix_mp.width = w;
	f.fmt.pix_mp.height = h;
	f.fmt.pix_mp.pixelformat = fourcc;
	f.fmt.pix_mp.num_planes = planes[0] = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = opt(c, v, "room", w * h * 3 / 2 < 0x40000 ? 0x40000 : w * h * 3 / 2);
	if (call(VIDIOC_S_FMT, &f, "S_FMT stream") < 0)
		return 1;
	f.type = IN;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12M;
	f.fmt.pix_mp.num_planes = planes[1] = 2;
	f.fmt.pix_mp.field = V4L2_FIELD_NONE;
	memset(f.fmt.pix_mp.plane_fmt, 0, sizeof(f.fmt.pix_mp.plane_fmt));
	if (call(VIDIOC_S_FMT, &f, "S_FMT pictures") < 0)
		return 1;
	parm.parm.output.timeperframe.numerator = 1;
	parm.parm.output.timeperframe.denominator = fps;
	call(VIDIOC_S_PARM, &parm, "S_PARM");
	for (i = 5; i < (unsigned)c; i++) {
		const char *q = strchr(v[i], '=');

		for (k = 0; q && k < sizeof(controls) / sizeof(controls[0]); k++)
			if (strlen(controls[k].name) == (size_t)(q - v[i]) && !strncmp(v[i], controls[k].name, q - v[i]))
				bad |= control(controls[k].id, atoi(q + 1), v[i]) < 0;
	}
	if (buffers(OUT, N) || buffers(IN, N))
		return 1;
	for (i = 0; i < count[0]; i++)
		if (queue(OUT, i, NULL, 0) < 0)
			return 1;
	type = OUT;
	call(VIDIOC_STREAMON, &type, "STREAMON stream");
	type = IN;
	call(VIDIOC_STREAMON, &type, "STREAMON pictures");
	start = last = now();
	for (i = 0; idle < 40;) {
		struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };
		struct v4l2_plane q[2] = { 0 };
		struct v4l2_buffer b = { .type = IN, .memory = V4L2_MEMORY_MMAP, .length = 2, .m.planes = q };
		unsigned stride = f.fmt.pix_mp.plane_fmt[0].bytesperline, y, free;

		/* feed: first the buffers that are new, then the ones that come back */
		free = i < count[1] ? i : ~0u;
		if (free == ~0u && n < frames && !stopped && !call(VIDIOC_DQBUF, &b, NULL))
			free = b.index;
		if (free != ~0u && n < frames && !stopped) {
			const unsigned char *a = in + n % (st.st_size / size) * size;
			unsigned used[2] = { mem[1][free].len[0], mem[1][free].len[1] };

			for (y = 0; y < h; y++)
				memcpy((char *)mem[1][free].p[0] + y * stride, a + y * w, w);
			for (y = 0; y < h / 2; y++)
				memcpy((char *)mem[1][free].p[1] + y * stride, a + (h + y) * w, w);
			if ((int)n == opt(c, v, "key", -1))
				control(V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, 1, "key");
			if ((int)n == opt(c, v, "leave", -1))
				control(V4L2_CID_MPEG_MFC51_VIDEO_FORCE_FRAME_TYPE, V4L2_MPEG_MFC51_VIDEO_FORCE_FRAME_TYPE_NOT_CODED, "leave");
			if ((int)n == opt(c, v, "at", -1))
				control(V4L2_CID_MPEG_VIDEO_BITRATE, opt(c, v, "newrate", 1000000), "newrate");
			if (queue(IN, free, used, n * 1000000ll / fps) < 0)
				bad = 1;
			n++;
			i += i < count[1];
			if (n == frames || n == stop) {
				struct v4l2_encoder_cmd e = { .cmd = V4L2_ENC_CMD_STOP };

				call(VIDIOC_ENCODER_CMD, &e, "STOP");
				stopped = 1;
			}
			continue;
		}
		if (poll(&p, 1, 50) <= 0) {
			idle++;
			continue;
		}
		b.type = OUT;
		b.length = 1;
		if (!call(VIDIOC_DQBUF, &b, NULL)) {
			unsigned used = q[0].bytesused, flags = b.flags;

			idle = 0;
			last = now();
			if (used) {
				fwrite(mem[0][b.index].p[0], 1, used, es);
				fprintf(log, "%u %u %lld\n", used, (flags & V4L2_BUF_FLAG_KEYFRAME ? 1 : 0) | (!done && opt(c, v, "joined", 0) == 0 && !(flags & (V4L2_BUF_FLAG_KEYFRAME | V4L2_BUF_FLAG_PFRAME)) ? 2 : 0),
					b.timestamp.tv_sec * 1000000ll + b.timestamp.tv_usec);
				done++;
			}
			if (flags & V4L2_BUF_FLAG_ERROR)
				fprintf(stderr, "buffer %u: error\n", done), bad = 1;
			if (flags & V4L2_BUF_FLAG_LAST) {
				struct v4l2_encoder_cmd e = { .cmd = V4L2_ENC_CMD_START };

				if (n == frames)
					break;
				queue(OUT, b.index, NULL, 0);
				call(VIDIOC_ENCODER_CMD, &e, "START");
				stopped = 0;
				stop = -1;
				continue;
			}
			queue(OUT, b.index, NULL, 0);
		} else {
			usleep(500);		/* poll() also returns for the pictures */
			if (now() - last > 3000)
				break;
		}
	}
	i = idle >= 40 || now() - last > 3000;
	printf("%s: %u buffers, %.1f per second%s\n", v[4], done, done * 1e3 / (last - start + 1e-9), i ? ", FAILED: no more output" : bad ? ", FAILED: see above" : "");
	fclose(es);
	fclose(log);
	return i || bad;
}
