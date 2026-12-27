// SPDX-License-Identifier: MIT
/*
 * Decodes through the Linux driver itself, for the formats that Android does not use (MPEG-2, MPEG-1).
 *
 * usage: v4l2dec mpeg2|mpeg1|avc|hevc|vp8|mpeg4|h263 IN.au OUT.nv12
 *   IN.au: for each picture its length (32 bits, little endian) and its data, as for mfctool
 * writes the visible part of every picture in the order of display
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
#include <time.h>
#include <unistd.h>

#define BITS	V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE
#define PICS	V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
static const struct { const char *name; unsigned fourcc; } codecs[] = {
	{ "mpeg2", V4L2_PIX_FMT_MPEG2 }, { "mpeg1", V4L2_PIX_FMT_MPEG1 }, { "avc", V4L2_PIX_FMT_H264 }, { "hevc", V4L2_PIX_FMT_HEVC },
	{ "vp8", V4L2_PIX_FMT_VP8 }, { "mpeg4", V4L2_PIX_FMT_MPEG4 }, { "h263", V4L2_PIX_FMT_H263 },
};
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
static int buffers(unsigned type, unsigned n)
{
	struct v4l2_requestbuffers r = { .count = n, .type = type, .memory = V4L2_MEMORY_MMAP };
	unsigned k = type == BITS, i, j;

	if (call(VIDIOC_REQBUFS, &r, "REQBUFS") < 0)
		return -1;
	count[k] = r.count > 32 ? 32 : r.count;
	for (i = 0; i < count[k]; i++) {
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
static int queue(unsigned type, unsigned i, unsigned used)
{
	struct v4l2_plane p[2] = { 0 };
	unsigned k = type == BITS, j;
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i, .length = planes[k], .m.planes = p };

	for (j = 0; j < planes[k]; j++)
		p[j].length = mem[k][i].len[j];
	p[0].bytesused = used;
	return call(VIDIOC_QBUF, &b, "QBUF");
}
/* the next picture of the file into bitstream buffer i; 0 at the end */
static unsigned next(FILE *f, unsigned i)
{
	unsigned n;

	if (fread(&n, 4, 1, f) != 1 || n > mem[1][i].len[0] || fread(mem[1][i].p[0], 1, n, f) != n)
		return 0;
	return n;
}

int main(int c, char **v)
{
	struct v4l2_format f = { .type = BITS };
	struct v4l2_selection s = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE };
	struct v4l2_control need = { .id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE };
	unsigned i, y, n, fourcc = 0, pictures = 0, fed = 0, stride, w, h, on = PICS, bits = BITS;
	int ended = 0;
	FILE *in, *out;

	for (i = 0; c == 4 && i < sizeof(codecs) / sizeof(*codecs); i++)
		if (!strcmp(v[1], codecs[i].name))
			fourcc = codecs[i].fourcc;
	if (!fourcc || !(in = fopen(v[2], "rb")) || !(out = fopen(v[3], "wb")))
		return fprintf(stderr, "usage: v4l2dec CODEC IN.au OUT.nv12\n"), 2;
	for (i = 0; i < 16; i++) {
		struct v4l2_capability cap;
		char name[32];

		snprintf(name, sizeof(name), "/dev/video%u", i);
		fd = open(name, O_RDWR | O_NONBLOCK);
		if (fd >= 0 && !ioctl(fd, VIDIOC_QUERYCAP, &cap) && strstr((char *)cap.driver, "mfc") && strstr((char *)cap.card, "dec"))
			break;
		if (fd >= 0)
			close(fd);
	}
	if (i == 16)
		return fprintf(stderr, "no decoder\n"), 1;
	f.fmt.pix_mp.pixelformat = fourcc;
	f.fmt.pix_mp.num_planes = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = 2 << 20;
	planes[1] = 1;
	if (call(VIDIOC_S_FMT, &f, "S_FMT bits") < 0 || buffers(BITS, 4) < 0)
		return 1;
	/*
	 * The headers of the first picture; the driver finds the size there. For
	 * MPEG-1 and MPEG-2 they go alone (up to the group or picture start code):
	 * the driver never decodes the buffer that it took them from
	 */
	n = next(in, 0);
	if (fourcc == V4L2_PIX_FMT_MPEG2 || fourcc == V4L2_PIX_FMT_MPEG1) {
		const unsigned char *b = mem[1][0].p[0];

		for (i = 0; i + 4 <= n && (b[i] || b[i + 1] || b[i + 2] != 1 || (b[i + 3] && b[i + 3] != 0xb8)); i++)
			;
		n = i;
		rewind(in);
	}
	if (!n || queue(BITS, 0, n) < 0 || call(VIDIOC_STREAMON, &bits, "STREAMON bits") < 0)
		return 1;
	fed = fourcc != V4L2_PIX_FMT_MPEG2 && fourcc != V4L2_PIX_FMT_MPEG1;
	memset(&f, 0, sizeof(f));
	f.type = PICS;
	if (call(VIDIOC_G_FMT, &f, "G_FMT") < 0)
		return 1;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12M;
	if (call(VIDIOC_S_FMT, &f, "S_FMT") < 0 || call(VIDIOC_G_FMT, &f, "G_FMT") < 0)
		return 1;
	planes[0] = f.fmt.pix_mp.num_planes;
	stride = f.fmt.pix_mp.plane_fmt[0].bytesperline;
	w = f.fmt.pix_mp.width;
	h = f.fmt.pix_mp.height;
	if (!call(VIDIOC_G_SELECTION, &s, "G_SELECTION")) {
		w = s.r.width;
		h = s.r.height;
	}
	call(VIDIOC_G_CTRL, &need, "MIN_BUFFERS");
	if (buffers(PICS, need.value + 4) < 0)
		return 1;
	for (i = 0; i < count[0]; i++)
		queue(PICS, i, 0);
	if (call(VIDIOC_STREAMON, &on, "STREAMON") < 0)
		return 1;
	for (i = 1; i < count[1] && (n = next(in, i)); i++, fed++)
		queue(BITS, i, n);
	while (!ended) {
		struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT | POLLERR };
		struct v4l2_plane pl[2];
		struct v4l2_buffer b = { .type = BITS, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl };

		if (poll(&p, 1, 3000) <= 0) {
			fprintf(stderr, "no progress for 3 s\n");
			break;
		}
		if (!call(VIDIOC_DQBUF, &b, NULL)) {
			if (in && (n = next(in, b.index))) {
				queue(BITS, b.index, n);
				fed++;
			} else if (in) {
				struct v4l2_decoder_cmd stop = { .cmd = V4L2_DEC_CMD_STOP };

				fclose(in);
				in = NULL;
				call(VIDIOC_DECODER_CMD, &stop, "stop");
			}
		}
		b = (struct v4l2_buffer){ .type = PICS, .memory = V4L2_MEMORY_MMAP, .length = planes[0], .m.planes = pl };
		if (call(VIDIOC_DQBUF, &b, NULL) < 0) {
			if (errno == EPIPE)
				break;
			usleep(500);
			continue;
		}
		if (getenv("NOTES"))
			fprintf(stderr, "out %u: %u bytes, flags %x\n", b.index, pl[0].bytesused, b.flags);
		if (pl[0].bytesused) {
			for (y = 0; y < h; y++)
				fwrite((char *)mem[0][b.index].p[0] + y * stride, 1, w, out);
			for (y = 0; y < h / 2; y++)
				fwrite((char *)mem[0][b.index].p[1] + y * stride, 1, w, out);
			pictures++;
		}
		if (b.flags & V4L2_BUF_FLAG_LAST || !pl[0].bytesused)
			ended = 1;
		else
			queue(PICS, b.index, 0);
	}
	fclose(out);
	printf("%ux%u, %u pictures in, %u out%s\n", w, h, fed, pictures, ended ? "" : ", end not seen");
	return 0;
}
