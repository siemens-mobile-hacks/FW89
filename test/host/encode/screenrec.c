/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fw89/audio.h>
#include <fw89/system/screenrec.h>
#include <audiod/capture.h>

static uint64_t stamp;
static uint64_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
int fw89_microphone_start(unsigned rate, unsigned ms, fw89_microphone **c) {
	assert(rate == 16000 && ms);
	*c = (fw89_microphone *)&stamp;
	stamp = now();
	return 0;
}
int fw89_microphone_stop(fw89_microphone *c) {
	assert(c == (fw89_microphone *)&stamp);
	return 0;
}
int fw89_microphone_read(fw89_microphone *c, int wait, uint64_t *t, int16_t *pcm, size_t cap) {
	assert(c == (fw89_microphone *)&stamp && cap >= 320 && !wait);
	if (now() - stamp < 20000)
		return 0;
	*t = stamp += 20000;
	for (int i = 0; i < 320; i++)
		pcm[i] = (i & 8) ? 8000 : -8000;
	return 320;
}
int main(int argc, char **argv) {
	assert(argc == 4);
	unsigned audio = (unsigned)atoi(argv[2]);
	bool avi = atoi(argv[3]);
	struct fw89_screenrec_config cfg = {
	        .width = 132, .height = 176, .quality = 1, .audio = audio, .avi = avi, .half = avi};
	int fd = open(argv[1], O_CREAT | O_TRUNC | O_WRONLY, 0600);
	assert(fd >= 0);
	assert(!fw89_screenrec_start(&cfg, fd));
	assert(fw89_screenrec_start(&cfg, fd) == -EALREADY);
	assert(audiod_monitor_mix() == (audio == 3));
	struct fw89_screenrec_stats stats;
	uint16_t frame[132 * 176];
	int16_t stereo[640];
	for (int i = 0; i < 640; i++)
		stereo[i] = i & 32 ? 6000 : -6000;
	uint32_t paused = 0;
	for (int f = 0; f < 55; f++) {
		bool pause = f >= 20 && f < 30;
		for (int i = 0; i < 132 * 176; i++)
			frame[i] = pause ? 0x7e0 : f < 20 ? 0xf800 : 0x1f;
		if (audio == 2)
			audiod_monitor_put(stereo, 320, 16000);
		assert(!fw89_screenrec_update(frame, pause, &stats, NULL));
		if (f == 20)
			paused = stats.ms;
		if (f == 30)
			assert(stats.ms == paused);
		struct timespec delay = {0, 20000000};
		nanosleep(&delay, NULL);
	}
	assert(!fw89_screenrec_stop(&stats));
	assert(stats.pictures >= 2 && stats.pictures < 10);
	assert(!audiod_monitor_active());
	assert(!close(fd));
	return 0;
}
