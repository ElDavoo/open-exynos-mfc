// SPDX-License-Identifier: MIT
/*
 * Encodes pictures through Android's MediaCodec: the whole path with the codec service, the
 * Linux driver and the firmware. Several videos at the same time are possible.
 *
 * usage: ndkenc COMPONENT WxH IN.nv12 OUT.es [name=value...] [-- COMPONENT ...]
 *   frames=30 fps=30 rate=1000000 mode=1 (0 constant quality, 1 variable, 2 constant bit rate)
 *   gop=-1 (seconds between key pictures, -1: only the first) key=N (ask for one at picture N)
 *   at=N newrate=R (another bit rate from picture N on) flush=N (after picture N) again=1 (all
 *   a second time after stop) pace=1 (in real time) layers=N profile= level= prepend=1
 * writes OUT.es (the stream) and OUT.es.log (one line per output buffer: bytes, flags, time)
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct job { char **v; int n, pictures, err; long bytes; double ms; const char *why; pthread_t t; };

static int opt(struct job *j, const char *name, int def)
{
	size_t l = strlen(name);
	int i;

	for (i = 4; i < j->n; i++)
		if (!strncmp(j->v[i], name, l) && j->v[i][l] == '=')
			return atoi(j->v[i] + l + 1);
	return def;
}
static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static void set(AMediaCodec *c, const char *key, int val)
{
	AMediaFormat *f = AMediaFormat_new();

	AMediaFormat_setInt32(f, key, val);
	AMediaCodec_setParameters(c, f);
	AMediaFormat_delete(f);
}

static const char *encode(struct job *j, const uint8_t *in, size_t len, int w, int h, FILE *es, FILE *log)
{
	static const struct { const char *part, *mime; } mimes[] = {
		{ "avc", "video/avc" }, { "hevc", "video/hevc" }, { "vp8", "video/x-vnd.on2.vp8" }, { "mpeg4", "video/mp4v-es" }, { "h263", "video/3gpp" },
	};
	int frames = opt(j, "frames", 30), fps = opt(j, "fps", 30), n = 0, i, y, done = 0, idle = 0, flush = opt(j, "flush", -1);
	int32_t stride = w, slice = h, color = 0;
	size_t size = w * h * 3 / 2, cap;
	double start;
	char schema[40];
	AMediaFormat *f = AMediaFormat_new(), *g;
	AMediaCodec *c = AMediaCodec_createCodecByName(j->v[0]);

	if (!c)
		return "no such codec";
	for (i = 0; i < 5; i++)
		if (strstr(j->v[0], mimes[i].part))
			AMediaFormat_setString(f, "mime", mimes[i].mime);
	AMediaFormat_setInt32(f, "width", w);
	AMediaFormat_setInt32(f, "height", h);
	AMediaFormat_setInt32(f, "color-format", 21);
	AMediaFormat_setInt32(f, "bitrate", opt(j, "rate", 1000000));
	AMediaFormat_setInt32(f, "bitrate-mode", opt(j, "mode", 1));
	AMediaFormat_setInt32(f, "frame-rate", fps);
	AMediaFormat_setInt32(f, "i-frame-interval", opt(j, "gop", -1));
	if (opt(j, "profile", 0))
		AMediaFormat_setInt32(f, "profile", opt(j, "profile", 0));
	if (opt(j, "level", 0))
		AMediaFormat_setInt32(f, "level", opt(j, "level", 0));
	if (opt(j, "prepend", 0))
		AMediaFormat_setInt32(f, "prepend-sps-pps-to-idr-frames", 1);
	if (opt(j, "layers", 0)) {
		snprintf(schema, sizeof(schema), "android.generic.%d", opt(j, "layers", 0));
		AMediaFormat_setString(f, "ts-schema", schema);
	}
	if (AMediaCodec_configure(c, f, NULL, NULL, AMEDIACODEC_CONFIGURE_FLAG_ENCODE))
		return "not configured";
	g = AMediaCodec_getInputFormat(c);
	AMediaFormat_getInt32(g, "stride", &stride);
	AMediaFormat_getInt32(g, "slice-height", &slice);
	AMediaFormat_getInt32(g, "color-format", &color);
	fprintf(log, "input %s\n", AMediaFormat_toString(g));
	AMediaFormat_delete(g);
	if (AMediaCodec_start(c))
		return "does not start";
	start = now();
	while (idle < 150) {
		AMediaCodecBufferInfo b;
		ssize_t k;

		if (!done && (!opt(j, "pace", 0) || now() - start > n * 1e3 / fps) && (k = AMediaCodec_dequeueInputBuffer(c, 1000)) >= 0) {
			uint8_t *p = AMediaCodec_getInputBuffer(c, k, &cap);
			const uint8_t *q = in + n % (len / size) * size;

			if (n == frames) {
				AMediaCodec_queueInputBuffer(c, k, 0, 0, n * 1000000ll / fps, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
				done = 1;
			} else {
				for (y = 0; y < h; y++)
					memcpy(p + y * stride, q + y * w, w);
				for (y = 0; y < h / 2; y++)
					memcpy(p + (slice + y) * stride, q + (h + y) * w, w);
				if (n && n == opt(j, "key", -1))
					set(c, "request-sync", 0);
				if (n && n == opt(j, "at", -1))
					set(c, "video-bitrate", opt(j, "newrate", 1000000));
				/* the last row can be without its padding */
				AMediaCodec_queueInputBuffer(c, k, 0, (size_t)stride * slice * 3 / 2 < cap ? (size_t)stride * slice * 3 / 2 : cap, n * 1000000ll / fps, 0);
				n++;
			}
		}
		k = AMediaCodec_dequeueOutputBuffer(c, &b, 10000);
		if (k >= 0) {
			uint8_t *p = AMediaCodec_getOutputBuffer(c, k, &cap);

			idle = 0;
			if (b.size && p) {
				fwrite(p + b.offset, 1, b.size, es);
				fprintf(log, "%d %d %lld\n", b.size, b.flags, (long long)b.presentationTimeUs);
				if (!(b.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG))
					j->pictures++;
				j->bytes += b.size;
			}
			AMediaCodec_releaseOutputBuffer(c, k, false);
			if (b.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)
				break;
			if (flush >= 0 && j->pictures > flush) {
				AMediaCodec_flush(c);
				fprintf(log, "flush %d\n", n);
				flush = -1;
			}
		} else if (k == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
			g = AMediaCodec_getOutputFormat(c);
			fprintf(log, "output %s\n", AMediaFormat_toString(g));
			AMediaFormat_delete(g);
		} else {
			idle++;
		}
	}
	j->ms += now() - start;
	AMediaCodec_stop(c);
	AMediaCodec_delete(c);
	AMediaFormat_delete(f);
	return idle < 150 ? NULL : "no more output";
}
static void *work(void *arg)
{
	struct job *j = arg;
	struct stat st;
	char name[512];
	int w = 0, h = 0, fd = open(j->v[2], O_RDONLY), i;
	const uint8_t *in;
	FILE *es = fopen(j->v[3], "wb"), *log;

	snprintf(name, sizeof(name), "%s.log", j->v[3]);
	log = fopen(name, "w");
	sscanf(j->v[1], "%dx%d", &w, &h);
	if (fd < 0 || !es || !log || fstat(fd, &st) || st.st_size < w * h * 3 / 2 || !w) {
		j->why = "files or size";
		return NULL;
	}
	in = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
	for (i = 0; i <= opt(j, "again", 0) && !j->why; i++)
		j->why = encode(j, in, st.st_size, w, h, es, log);
	fclose(es);
	fclose(log);
	return NULL;
}

int main(int c, char **v)
{
	static struct job j[16];
	int n = 0, i, bad = 0;

	for (i = 1; i < c && n < 16; i++) {
		j[n].v = v + i;
		while (i < c && strcmp(v[i], "--"))
			i++;
		j[n].n = v + i - j[n].v;
		if (j[n++].n < 4)
			return printf("usage: see the source\n"), 1;
	}
	{
		void *b = dlopen("libbinder_ndk.so", RTLD_NOW);
		void (*start)(void) = b ? (void (*)(void))dlsym(b, "ABinderProcess_startThreadPool") : NULL;

		if (start)
			start();
	}
	for (i = 0; i < n; i++)
		pthread_create(&j[i].t, NULL, work, &j[i]);
	for (i = 0; i < n; i++) {
		pthread_join(j[i].t, NULL);
		printf("%s: %d pictures, %ld bytes, %.1f per second%s%s\n", j[i].v[3], j[i].pictures, j[i].bytes, j[i].pictures * 1e3 / (j[i].ms + 1e-9), j[i].why ? ", FAILED: " : "", j[i].why ? j[i].why : "");
		bad |= !!j[i].why;
	}
	return bad;
}
