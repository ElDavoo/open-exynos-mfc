// SPDX-License-Identifier: MIT
/*
 * Decodes videos through Android's MediaCodec and prints a checksum for each
 * picture, for the test of the whole path: extractor, codec service, Linux
 * driver, firmware. Several files are decoded at the same time.
 *
 * usage: ndkdec [-s] [-l N] COMPONENT FILE... [-- COMPONENT FILE...]
 *   -s: seek once in the middle, -l N: N times from the beginning again after the end
 * writes FILE.sums: one line per picture
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct job { const char *component, *file; int pictures, err; double ms; pthread_t t; };
static int seek, loops;

static uint64_t sum(uint64_t h, const uint8_t *p, size_t n)
{
	while (n--)
		h = (h ^ *p++) * 0x100000001b3ull;
	return h;
}

static void *decode(void *arg)
{
	struct job *j = arg;
	int fd = open(j->file, O_RDONLY), in_done = 0, idle = 0, sought = !seek, again;
	char name[512];
	struct stat st;
	struct timespec a, b;
	AMediaExtractor *x = AMediaExtractor_new();
	AMediaFormat *f = NULL;
	AMediaCodec *c;
	FILE *o;
	int32_t w = 0, h = 0, stride = 0, slice = 0, l = 0, r = -1, t = 0, bot = -1;

	fstat(fd, &st);
	j->err = 1;
	if (AMediaExtractor_setDataSourceFd(x, fd, 0, st.st_size) || !AMediaExtractor_getTrackCount(x)) {
		printf("%s: cannot be opened\n", j->file);
		return NULL;
	}
	f = AMediaExtractor_getTrackFormat(x, 0);
	AMediaExtractor_selectTrack(x, 0);
	c = AMediaCodec_createCodecByName(j->component);
	if (!c) {
		printf("%s: no %s\n", j->file, j->component);
		return NULL;
	}
	AMediaFormat_setInt32(f, "color-format", 0x7f420888);
	if (AMediaCodec_configure(c, f, NULL, NULL, 0) || AMediaCodec_start(c)) {
		printf("%s: %s does not start\n", j->file, j->component);
		return NULL;
	}
	snprintf(name, sizeof(name), "%s.sums", j->file);
	o = fopen(name, "w");
	clock_gettime(CLOCK_MONOTONIC, &a);
	again = loops;
	while (idle < 100) {
		AMediaCodecBufferInfo i;
		ssize_t n;

		if (!in_done && (n = AMediaCodec_dequeueInputBuffer(c, 2000)) >= 0) {
			size_t cap;
			uint8_t *p = AMediaCodec_getInputBuffer(c, n, &cap);
			ssize_t len = AMediaExtractor_readSampleData(x, p, cap);

			if (len < 0) {
				AMediaCodec_queueInputBuffer(c, n, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
				in_done = 1;
			} else {
				AMediaCodec_queueInputBuffer(c, n, 0, len, AMediaExtractor_getSampleTime(x), 0);
				AMediaExtractor_advance(x);
			}
		}
		n = AMediaCodec_dequeueOutputBuffer(c, &i, 20000);
		if (n >= 0) {
			size_t cap;
			uint8_t *p = AMediaCodec_getOutputBuffer(c, n, &cap);

			idle = 0;
			if (i.size && p) {
				uint64_t s = 0xcbf29ce484222325ull;
				int32_t y;

				for (y = t; y <= bot; y++)
					s = sum(s, p + y * stride + l, r - l + 1);
				for (y = t / 2; y <= bot / 2; y++)
					s = sum(s, p + slice * stride + y * stride + l, (r - l + 2) & ~1);
				fprintf(o, "%016llx %dx%d %lld\n", (unsigned long long)s, r - l + 1, bot - t + 1, (long long)i.presentationTimeUs);
				j->pictures++;
			}
			AMediaCodec_releaseOutputBuffer(c, n, false);
			if (i.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM && again-- > 0) {
				AMediaCodec_flush(c);
				AMediaExtractor_seekTo(x, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
				in_done = 0;
				fprintf(o, "again\n");
			} else if (i.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
				j->err = 0;
				break;
			}
			if (!sought && j->pictures == 12) {
				/* back to the beginning, as if the user had moved the slider */
				AMediaCodec_flush(c);
				AMediaExtractor_seekTo(x, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
				in_done = 0;
				sought = 1;
				fprintf(o, "seek\n");
			}
		} else if (n == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
			AMediaFormat *g = AMediaCodec_getOutputFormat(c);

			AMediaFormat_getInt32(g, "width", &w);
			AMediaFormat_getInt32(g, "height", &h);
			stride = w;
			slice = h;
			AMediaFormat_getInt32(g, "stride", &stride);
			AMediaFormat_getInt32(g, "slice-height", &slice);
			l = t = 0;
			r = w - 1;
			bot = h - 1;
			AMediaFormat_getRect(g, "crop", &l, &t, &r, &bot);
			AMediaFormat_delete(g);
		} else {
			idle++;
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
	j->ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
	fclose(o);
	AMediaCodec_stop(c);
	AMediaCodec_delete(c);
	AMediaExtractor_delete(x);
	return NULL;
}

int main(int c, char **v)
{
	static struct job j[32];
	const char *component = NULL;
	int n = 0, i, bad = 0;

	for (i = 1; i < c && n < 32; i++) {
		if (!strcmp(v[i], "-s"))
			seek = 1;
		else if (!strcmp(v[i], "-l") && i + 1 < c)
			loops = atoi(v[++i]);
		else if (!strcmp(v[i], "--"))
			component = NULL;
		else if (!component)
			component = v[i];
		else
			j[n++] = (struct job){ .component = component, .file = v[i] };
	}
	/* the codec service calls back to hand over the pictures */
	{
		void *b = dlopen("libbinder_ndk.so", RTLD_NOW);
		void (*start)(void) = b ? (void (*)(void))dlsym(b, "ABinderProcess_startThreadPool") : NULL;

		if (start)
			start();
	}
	for (i = 0; i < n; i++)
		pthread_create(&j[i].t, NULL, decode, &j[i]);
	for (i = 0; i < n; i++) {
		pthread_join(j[i].t, NULL);
		printf("%s: %d pictures in %.0f ms (%.1f per second)%s\n", j[i].file, j[i].pictures, j[i].ms, j[i].pictures * 1e3 / (j[i].ms + 1e-9), j[i].err ? ", FAILED" : "");
		bad |= j[i].err;
	}
	return bad;
}
