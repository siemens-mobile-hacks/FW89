/* SPDX-License-Identifier: MIT */
/*
 * One video is open at a time (sdk/src/video.c, included, on a stand-in for the engine): a video
 * waits for a silent preview that is about to end, and nothing else waits.
 */
#include <pthread.h>
#include <stdio.h>

#include "../../../sdk/src/video.c"

static int failures;
#define CHECK(c)                                                                                   \
	do {                                                                                           \
		if (!(c)) {                                                                                \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);                  \
			failures++;                                                                            \
		}                                                                                          \
	} while (0)

static int engines;
int video_open(const char *path, const struct video_config *cfg, struct video **out) {
	static int it;
	(void)path, (void)cfg;
	engines++;
	*out = (struct video *)&it;
	return 0;
}
void video_close(struct video *v) {
	(void)v;
	engines--;
}
int video_ffmpeg_use(const char *package) {
	(void)package;
	return 0;
}
struct bus *sdk_port_bus(void) {
	return NULL;
}
int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 176;
}
const char *fw89_device_model(void) {
	return "EL71";
}
void sdk_store_make_room(const char *keep, bool (*fits)(void *ctx), void *ctx) {
	(void)keep, (void)fits, (void)ctx;
}

static void *close_soon(void *v) {
	usleep(100000);
	fw89_video_close(v);
	return NULL;
}

int main(void) {
	fw89_video *preview, *v, *other;
	pthread_t t;

	CHECK(!fw89_video_open("a", FW89_VIDEO_SILENT_PREVIEW, &preview));
	CHECK(fw89_video_open("b", FW89_VIDEO_SILENT_PREVIEW, &other) == -EBUSY);
	CHECK(fw89_video_use_ffmpeg(NULL) == -EBUSY);
	CHECK(!pthread_create(&t, NULL, close_soon, preview));
	CHECK(!fw89_video_open("b", 0, &v) && engines == 1);
	pthread_join(t, NULL);

	uint64_t from = now_us();
	CHECK(fw89_video_open("c", 0, &other) == -EBUSY);
	CHECK(fw89_video_open("c", FW89_VIDEO_SILENT_PREVIEW, &other) == -EBUSY);
	CHECK(now_us() - from < 1000000);
	fw89_video_close(v);

	/* A preview that doesn't end. */
	CHECK(!fw89_video_open("a", FW89_VIDEO_SILENT_PREVIEW, &preview));
	CHECK(fw89_video_open("b", 0, &other) == -EBUSY);
	fw89_video_close(preview);
	CHECK(!fw89_video_use_ffmpeg(NULL) && !engines);
	return failures ? 1 : 0;
}
