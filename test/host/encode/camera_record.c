/* SPDX-License-Identifier: MIT */
/* Test-pattern camera recording with a microphone that keeps refilling its ring. */
#include <assert.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <fw89/audio.h>
#include <fw89/system/camera.h>
#include <platform/camera.h>
#include <platform/fastmem.h>

static uint64_t now = 30000000, mic_time;
static unsigned capacity, read_count, ready;
static bool active;

int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
	assert(id == CLOCK_MONOTONIC);
	*ts = (struct timespec){now / 1000000, (long)(now % 1000000) * 1000};
	return 0;
}

int fw89_microphone_start(unsigned rate, unsigned ms, fw89_microphone **out) {
	assert(rate == FW89_MICROPHONE_RATE_16K && ms >= 20 && !active);
	active = true;
	mic_time = now;
	capacity = ms / 20;
	*out = (fw89_microphone *)&active;
	return 0;
}

int fw89_microphone_read(fw89_microphone *c, int wait, uint64_t *t, int16_t *pcm, size_t cap) {
	assert(c == (fw89_microphone *)&active && active && cap >= 320 && !wait);
	read_count++;
	if (!ready)
		return 0;
	ready--;
	*t = mic_time += 20000;
	memset(pcm, 0, 320 * sizeof(*pcm));
	return 320;
}

unsigned fw89_microphone_lost_blocks(fw89_microphone *c) {
	assert(c == (fw89_microphone *)&active && active);
	return 0;
}

int fw89_microphone_stop(fw89_microphone *c) {
	assert(c == (fw89_microphone *)&active && active);
	active = false;
	return 0;
}

bool recording_claim(void) {
	return true;
}

void recording_release(void) {
}

void *fastmem_claim(size_t *size) {
	*size = 0;
	return NULL;
}

void fastmem_release(void *mem) {
	assert(!mem);
}

int camera_video_size(unsigned size, unsigned *width, unsigned *height) {
	assert(size == 0);
	*width = 128;
	*height = 96;
	return 0;
}

/* The capture test uses the SDK's own picture pattern, with no preview. */
int camera_video_frame(unsigned w, unsigned h, camera_picture_fn fn, void *ctx,
        const struct camera_screen *screen) {
	(void)w;
	(void)h;
	(void)fn;
	(void)ctx;
	(void)screen;
	assert(false);
	return -1;
}

void camera_video_stats(struct camera_video_stats *out) {
	(void)out;
	assert(false);
}

uint32_t camera_frame_age_us(void) {
	return 0;
}

unsigned camera_frame_zoom(void) {
	return 0;
}

void camera_rgb(camera_pair_fn pair, void *ctx, uint16_t *rgb, unsigned w, unsigned h) {
	(void)pair;
	(void)ctx;
	(void)rgb;
	(void)w;
	(void)h;
	assert(false);
}

int main(int argc, char **argv) {
	assert(argc == 2);
	int fd = open(argv[1], O_CREAT | O_TRUNC | O_RDWR, 0600);
	assert(fd >= 0 && !fw89_camera_record_start(0, fd, FW89_RECORD_TEST | FW89_RECORD_AVI));
	ready = capacity + 1;
	assert(!fw89_camera_record_view(NULL, 0, 0));
	assert(read_count == capacity && ready == 1);

	now = mic_time + (uint64_t)capacity * 20000;
	ready = capacity + 1;
	assert(!fw89_camera_record_stop());
	assert(!active && read_count == 2 * capacity && ready == 1);
	char header[12];
	assert(pread(fd, header, sizeof(header), 0) == sizeof(header));
	assert(!memcmp(header, "RIFF", 4) && !memcmp(header + 8, "AVI ", 4));
	assert(!close(fd));
	return 0;
}
