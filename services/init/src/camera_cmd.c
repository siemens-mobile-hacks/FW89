/* SPDX-License-Identifier: MIT */
/*
 * "fw89 camera-dump [SIZE]": one raw frame of a still size's CIF mode (0 1280x1024; 1 and 3
 * 1280x960, which the still halves or crops; 2 320x240 (default); 4: the stock's recording row,
 * 176x144 in the CIF's format 4, three planes whose sample order is unchecked) with the CIF's and
 * the sensor's registers, to /card/fw89var/camera/ (or /data/fw89var/camera/ without a card);
 * third_party/siecamera's tools/siecamera_raw.py renders it. Works while the Camera is open.
 * "fw89 camera-bench": encode time of every still size from a synthetic frame, of a video GOP
 * (MPEG-4 Part 2 and H.264 at 320x240 and 176x144, a still scene with a moving object and a
 * panning one, D140) and of AAC-LC sound, no camera needed. "fw89 camera-bench SECTION..." runs
 * only the sections named: still, video320, video176, audio, and cif (only when named): the
 * camera's video path, its frame rate and the cost of each stage, at both video sizes, and the
 * sensor's frame period at the video timing (measured, and as its registers give it).
 */
#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <audiod/aacenc.h>
#include <encode/encode.h>
#include <siecamera.h>
#include <platform/camera.h>
#include <platform/paths.h>
#include <fw89/system/camera.h>

#include "debug_cmd.h"

static int write_fd(void *ctx, const void *data, size_t n) {
	int fd = *(int *)ctx;
	for (const char *p = data; n;) {
		ssize_t done = write(fd, p, n);
		if (done <= 0)
			return done < 0 ? -errno : -EIO;
		p += done;
		n -= (size_t)done;
	}
	return 0;
}

/* The next free dump-NNN file on the card, else on /data. Without a card, mkdir under /card
   makes only pseudo-file-system nodes, so only the open shows which root works. */
static int dump_create(unsigned size, char *path, size_t len) {
	static const char *const roots[] = {FW89_CARD_VAR, FW89_VAR};
	int fd = -ENOENT;
	for (unsigned r = 0; r < 2 && fd < 0; r++) {
		char dir[40];
		snprintf(dir, sizeof(dir), "%s/camera", roots[r]);
		mkdir(roots[r], 0777);
		mkdir(dir, 0777);
		for (unsigned i = 1; i < 1000; i++) {
			if (size == CAMERA_SIZES)
				snprintf(path, len, "%s/dump-%03u-176x144-f4.raw", dir, i);
			else
				snprintf(path, len, "%s/dump-%03u-%ux%u.raw", dir, i, camera_sizes[size].width,
				        camera_sizes[size].height);
			fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
			if (fd >= 0 || errno != EEXIST)
				break;
		}
		if (fd < 0)
			fd = -errno;
	}
	return fd;
}

static int dump_cmd(int argc, char *argv[]) {
	unsigned size = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 2;
	if (size > CAMERA_SIZES) {
		printf("camera-dump: FAIL size 0..%u\n", CAMERA_SIZES);
		return -EINVAL;
	}
	char path[96];
	int fd = dump_create(size, path, sizeof(path));
	if (fd < 0) {
		printf("camera-dump: FAIL %d creating %s\n", fd, path);
		return fd;
	}
	int ret = camera_dump(size, write_fd, &fd);
	if (close(fd) < 0 && !ret)
		ret = -errno;
	if (ret) {
		unlink(path);
		printf("camera-dump: FAIL %d\n", ret);
	} else {
		printf("camera-dump: %s\n", path);
	}
	return ret;
}

static uint64_t now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int count(void *ctx, const void *data, size_t n) {
	(void)data;
	*(size_t *)ctx += n;
	return 0;
}

/* A frame in the CIF's format 2: a luma ramp with chroma bands, enough detail to cost what a
   photo costs to encode. */
static void synthetic(uint8_t *buf, unsigned w, unsigned h) {
	for (unsigned p = 0; p < h / 2; p++) {
		uint8_t *row = buf + (size_t)p * 3 * w;
		for (unsigned x = 0; x < w; x++)
			row[x] = (uint8_t)(x * 7 + p * 3 + ((x ^ p) & 16));
		for (unsigned x = 0; x < 2 * w; x++)
			row[w + x] = x % 32 < 16 ? (uint8_t)(x * 5 + p) : (uint8_t)(96 + (x / 32 + p) % 64);
	}
}

/* A textured scene at (x, y): luma, and chroma (c 0 Cb, 1 Cr) at half resolution. A box moves
   over it when box_x is not negative. */
static uint8_t scene_luma(int x, int y, int box_x) {
	if (box_x >= 0 && x >= box_x && x < box_x + 64 && y >= 88 && y < 152)
		return (uint8_t)(200 - ((x - box_x) ^ (y - 88)) % 48);
	return (uint8_t)(64 + (x * 3 + y * 2) % 96 + ((x / 8 ^ y / 8) & 1) * 40);
}

static uint8_t scene_chroma(int x, int y, unsigned c) {
	return (uint8_t)(c ? 128 + (y % 64) - 32 : 128 + (x % 80) - 40);
}

/* The scene in the CIF's format 2, panned by pan pels, with the box at box_x. */
static void scene(uint8_t *buf, unsigned w, unsigned h, int pan, int box_x) {
	for (unsigned p = 0; p < h / 2; p++) {
		uint8_t *row = buf + (size_t)p * 3 * w;
		int y = 2 * (int)p;
		for (unsigned x = 0; x < w; x++)
			row[x] = scene_luma((int)x + pan, y, box_x);
		for (unsigned x = 0; x < w; x += 32) {
			uint8_t *g = row + w + 2 * x;
			for (unsigned i = 0; i < 16; i++) {
				g[i] = scene_luma((int)(x + i) + pan, y + 1, box_x);
				g[16 + i] = scene_chroma((int)(x / 2 + i) + pan / 2, (int)p, 0);
				g[32 + i] = scene_luma((int)(x + 16 + i) + pan, y + 1, box_x);
				g[48 + i] = scene_chroma((int)(x / 2 + i) + pan / 2, (int)p, 1);
			}
		}
	}
}

/* A siecamera picture of a format-2 frame as services/encode's picture source. */
struct reader {
	struct enc_picture p;
	struct siecamera_image im;
	uint8_t *work;
};

static void read_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	struct reader *r = ctx;
	siecamera_image_pair(&r->im, p, y0, y1, cb, cr, r->work);
}

static void reader_init(struct reader *r, const uint8_t *frame, unsigned fw, unsigned fh, bool half,
        unsigned x, unsigned y, unsigned w, unsigned h, uint8_t *work) {
	*r = (struct reader){{w, h, read_pair, r},
	        {{frame, (uint16_t)fw, (uint16_t)fh, false}, half, (uint16_t)x, (uint16_t)y,
	                (uint16_t)w, (uint16_t)h},
	        work};
}

enum codec {
	M4V,
	H264_FAST,
	H264_BALANCED
};

/* One 15-frame GOP of w x h video (176x144 is the 320x240 frame's centre), key frame then
   predicted ones: the whole scene panning 3 pels a frame (pan), or a still scene with a box
   crossing it at 4 pels a frame. */
static int bench_video(uint8_t *frame, enum codec codec, unsigned w, unsigned h, bool pan) {
	const unsigned fw = 320, fh = 240, frames = 15;
	static const char *const names[] = {
	        "MPEG-4 qp 8", "H.264 qp 30 speed 10", "H.264 qp 30 speed 5"};
	size_t work_size = codec == M4V ? enc_m4v_work(w, h) : enc_h264_work(w, h), cap = 64 * 1024;
	void *work = malloc(work_size);
	uint8_t *out = malloc(cap), *pair_work = malloc(SIECAMERA_IMAGE_WORK(fw));
	int ret = !work || !out || !pair_work ? -ENOMEM
	          : codec == M4V              ? enc_m4v_init(work, w, h)
	                                      : enc_h264_init(work, w, h);
	uint64_t key_us = 0, p_us = 0, p_worst = 0;
	unsigned long key_bytes = 0, p_bytes = 0;
	for (unsigned i = 0; !ret && i < frames; i++) {
		scene(frame, fw, fh, pan ? 3 * (int)i : 0, pan ? -1 : 40 + 4 * (int)i);
		struct reader r;
		reader_init(&r, frame, fw, fh, false, (fw - w) / 2, (fh - h) / 2, w, h, pair_work);
		uint64_t start = now_us();
		long n = codec == M4V ? enc_m4v_vop(work, &r.p, i * 1000 / 15, i == 0, 8, out, cap, NULL)
		                      : enc_h264_frame(work, &r.p, i == 0, 30, codec == H264_FAST ? 10 : 5,
		                                out, cap);
		uint64_t t = now_us() - start;
		if (n < 0) {
			ret = (int)n;
			break;
		}
		if (i == 0) {
			key_us = t;
			key_bytes = (unsigned long)n;
		} else {
			p_us += t;
			p_bytes += (unsigned long)n;
			p_worst = t > p_worst ? t : p_worst;
		}
	}
	if (!ret)
		printf("camera-bench: video %ux%u %s %s: I %lu ms %lu bytes, P %lu ms (worst %lu) "
		       "%lu bytes, work %lu\n",
		        w, h, names[codec], pan ? "pan" : "object", (unsigned long)(key_us / 1000),
		        key_bytes, (unsigned long)(p_us / 1000 / (frames - 1)),
		        (unsigned long)(p_worst / 1000), p_bytes / (frames - 1), (unsigned long)work_size);
	free(work);
	free(out);
	free(pair_work);
	return ret;
}

/* Two seconds of a 1 kHz tone at rate, mono, as AAC-LC at bitrate. */
static int bench_audio(unsigned rate, unsigned bitrate) {
	struct aacenc *e = aacenc_open(rate, 1, bitrate);
	int16_t *pcm = malloc(2 * AACENC_FRAME);
	uint8_t *out = malloc(AACENC_FRAME_MAX);
	int ret = e && pcm && out ? 0 : -ENOMEM;
	unsigned frames = 2 * rate / AACENC_FRAME, phase = 0;
	unsigned long bytes = 0;
	uint64_t us = 0;
	static const int16_t sine8[8] = {0, 5792, 8191, 5792, 0, -5792, -8191, -5792};
	for (unsigned f = 0; !ret && f < frames; f++) {
		for (unsigned i = 0; i < AACENC_FRAME; i++, phase += 8000)
			pcm[i] = sine8[(phase / rate) & 7];
		uint64_t start = now_us();
		long n = aacenc_frame(e, pcm, out, AACENC_FRAME_MAX);
		us += now_us() - start;
		if (n < 0)
			ret = (int)n;
		else
			bytes += (unsigned long)n;
	}
	if (!ret) {
		unsigned long frame_ms = AACENC_FRAME * 1000ul / rate;
		printf("camera-bench: AAC-LC %u Hz mono %u bit/s: %lu.%lu ms a %lu ms frame (%lu %% CPU), "
		       "%lu bytes/s\n",
		        rate, bitrate, (unsigned long)(us / frames / 1000),
		        (unsigned long)(us / frames % 1000 / 100), frame_ms,
		        (unsigned long)(us / frames / 10 / frame_ms), bytes * rate / AACENC_FRAME / frames);
	}
	aacenc_close(e);
	free(pcm);
	free(out);
	return ret;
}

static int pull_pairs(void *ctx, unsigned w, unsigned h, camera_pair_fn pair, void *pair_ctx) {
	uint8_t *row = ctx;
	for (unsigned p = 0; p < h / 2; p++)
		pair(pair_ctx, p, row, row + w, row + 2 * w, row + 2 * w + w / 2);
	return 0;
}

/* The camera's video path, as a recording takes it: a picture at each size straight after the
   last, with and without the preview, timed by stage (camera_video_stats). The frame rate is the
   sensor's when the wait is not zero. */
#define CIF_FRAMES    24
#define SCREEN_WIDTH  240
#define SCREEN_HEIGHT 196
static int bench_cif(void) {
	int ret = camera_open();
	if (ret) {
		printf("camera-bench: cif: no camera (%d)\n", ret);
		return ret;
	}
	uint16_t *rgb = malloc(SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(*rgb));
	uint8_t *row = malloc(3 * 320);
	static const unsigned sizes[][2] = {{320, 240}, {176, 144}};
	for (unsigned z = 0; rgb && row && !ret && z < 4; z++) {
		unsigned w = sizes[z / 2][0], h = sizes[z / 2][1];
		uint64_t capture = 0, convert = 0, preview = 0, start = 0;
		for (unsigned i = 0; !ret && i <= CIF_FRAMES; i++) {
			/* The first frame starts the stream and is not counted. */
			struct camera_screen screen = {z % 2 ? rgb : NULL, SCREEN_WIDTH, SCREEN_WIDTH * h / w};
			ret = camera_video_frame(w, h, pull_pairs, row, &screen);
			struct camera_video_stats st;
			camera_video_stats(&st);
			if (!i) {
				start = now_us();
				continue;
			}
			capture += st.capture_us;
			convert += st.convert_us;
			preview += st.preview_us;
		}
		uint64_t us = now_us() - start;
		if (!ret)
			printf("camera-bench: cif %ux%u%s: %u.%u frames/s (%lu ms a picture): capture wait "
			       "%lu ms, convert %lu.%lu ms, preview %lu.%lu ms\n",
			        w, h, z % 2 ? " with preview" : "", (unsigned)(CIF_FRAMES * 1000000ull / us),
			        (unsigned)(CIF_FRAMES * 10000000ull / us % 10),
			        (unsigned long)(us / CIF_FRAMES / 1000),
			        (unsigned long)(capture / CIF_FRAMES / 1000),
			        (unsigned long)(convert / CIF_FRAMES / 1000),
			        (unsigned long)(convert / CIF_FRAMES / 100 % 10),
			        (unsigned long)(preview / CIF_FRAMES / 1000),
			        (unsigned long)(preview / CIF_FRAMES / 100 % 10));
	}
	if (!rgb || !row)
		ret = -ENOMEM;
	struct camera_video_stats st;
	camera_video_stats(&st);
	if (!ret && st.sensor_us)
		printf("camera-bench: cif sensor frame %lu.%lu ms (%lu.%lu frames/s), its registers say "
		       "%lu.%lu ms\n",
		        (unsigned long)(st.sensor_us / 1000), (unsigned long)(st.sensor_us / 100 % 10),
		        (unsigned long)(10000000ull / st.sensor_us / 10),
		        (unsigned long)(10000000ull / st.sensor_us % 10),
		        (unsigned long)(st.sensor_expected_us / 1000),
		        (unsigned long)(st.sensor_expected_us / 100 % 10));
	free(rgb);
	free(row);
	camera_close();
	return ret;
}

/* Sections: still, video320, video176, audio; all without an argument. cif (the camera's video
   path) only when named: it needs the camera. */
static bool section(int argc, char *argv[], const char *name) {
	if (argc < 2)
		return true;
	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], name))
			return true;
	return false;
}

static int bench_cmd(int argc, char *argv[]) {
	uint8_t *frame = malloc(1280 * 1024 * 3 / 2);
	if (!frame) {
		printf("camera-bench: FAIL no memory for a 1280x1024 frame\n");
		return -ENOMEM;
	}
	int ret = 0;
	static const struct enc_exif exif = {
	        "Siemens", "EL71", "FW89 camera-bench", 2026, 12, 19, 12, 0, 0, true, 0};
	if (section(argc, argv, "still")) {
		uint8_t seg[ENC_EXIF_MAX];
		size_t n = 0;
		uint64_t start = now_us();
		for (unsigned i = 0; i < 1000; i++)
			n = enc_exif(&exif, 1280, 1024, seg, sizeof(seg));
		uint64_t ns = now_us() - start;
		printf("camera-bench: Exif %lu bytes, %lu.%03lu us each (1000 runs)\n", (unsigned long)n,
		        (unsigned long)(ns / 1000), (unsigned long)(ns % 1000));
	}
	for (unsigned i = 0; !ret && section(argc, argv, "still") && i < CAMERA_SIZES; i++) {
		const struct camera_size *s = &camera_sizes[i];
		struct siecamera_geometry g;
		siecamera_geometry(&siecamera_modes[s->mode], 1280, 1024, &g);
		synthetic(frame, g.width, g.height);
		uint8_t *pair_work = malloc(SIECAMERA_IMAGE_WORK(g.width));
		struct reader r;
		reader_init(
		        &r, frame, g.width, g.height, s->half, s->x, s->y, s->width, s->height, pair_work);
		const struct siecamera_image im = r.im;
		size_t work_size = enc_jpeg_work(&r.p), bytes = 0;
		void *work = malloc(work_size);
		uint64_t start = now_us();
		ret = work && pair_work ? enc_jpeg_exif(&r.p, 80, &exif, count, &bytes, work) : -ENOMEM;
		uint64_t jpeg = now_us() - start;
		free(work);
		free(pair_work);
		/* BMP: the same strip conversion, rows to BGR. */
		uint8_t *rows = malloc(3u * s->width + SIECAMERA_IMAGE_WORK(g.width) + 6u * s->width);
		start = now_us();
		for (unsigned p = 0; rows && p < s->height / 2u; p++) {
			uint8_t *y0 = rows, *y1 = y0 + s->width, *cb = y1 + s->width, *cr = cb + s->width / 2;
			uint8_t *scratch = cr + s->width / 2, *bgr = scratch + SIECAMERA_IMAGE_WORK(g.width);
			siecamera_image_pair(&im, p, y0, y1, cb, cr, scratch);
			siecamera_bgr_row(y0, cb, cr, s->width, bgr);
			siecamera_bgr_row(y1, cb, cr, s->width, bgr + 3 * s->width);
		}
		uint64_t bmp = now_us() - start;
		free(rows);
		printf("camera-bench: %ux%u from %ux%u: JPEG q80 %lu ms %lu bytes (work %lu), BMP %lu ms, "
		       "frame %lu bytes\n",
		        s->width, s->height, g.width, g.height, (unsigned long)(jpeg / 1000),
		        (unsigned long)bytes, (unsigned long)work_size, (unsigned long)(bmp / 1000),
		        (unsigned long)siecamera_frame_bytes(&g));
	}
	static const unsigned sizes[][2] = {{320, 240}, {176, 144}};
	static const char *const video[] = {"video320", "video176"};
	for (unsigned z = 0; !ret && z < 2; z++) {
		if (!section(argc, argv, video[z]))
			continue;
		for (unsigned c = M4V; !ret && c <= H264_BALANCED; c++)
			for (unsigned pan = 0; !ret && pan < 2; pan++)
				ret = bench_video(frame, (enum codec)c, sizes[z][0], sizes[z][1], pan);
	}
	for (int i = 1; !ret && i < argc; i++)
		if (!strcmp(argv[i], "cif"))
			ret = bench_cif();
	if (!ret && section(argc, argv, "audio"))
		ret = bench_audio(8000, 16000);
	if (!ret && section(argc, argv, "audio"))
		ret = bench_audio(16000, 64000);
	free(frame);
	printf("camera-bench: %s\n", ret ? "FAIL" : "PASS");
	return ret;
}

/* "fw89 camera-record SECONDS [SIZE] [test|camera] [PREVIEW] [mp4|avi]": a recording to
   /card/Videos/VID_NNNN.mp4 or .avi (or /data/Videos) through the Camera's pipeline, from the
   camera or the test pattern, with the viewfinder every PREVIEW-th picture (0, the default:
   none); avi: Motion JPEG and IMA ADPCM (FW89_RECORD_AVI). */
static int record_cmd(int argc, char *argv[]) {
	unsigned seconds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 5;
	unsigned size = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 0;
	bool test = argc > 3 && !strcmp(argv[3], "test");
	unsigned every = argc > 4 ? (unsigned)strtoul(argv[4], NULL, 0) : 0;
	bool avi = argc > 5 && !strcmp(argv[5], "avi");
	uint16_t *rgb = every ? malloc(SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(*rgb)) : NULL;
	if (every && !rgb) {
		printf("camera-record: FAIL no memory\n");
		return -ENOMEM;
	}
	char path[64];
	int fd = -ENOENT;
	static const char *const dirs[] = {"/card/Videos", "/data/Videos"};
	for (unsigned d = 0; d < 2 && fd < 0; d++) {
		mkdir(dirs[d], 0777);
		for (unsigned i = 1; i < 10000; i++) {
			snprintf(path, sizeof(path), "%s/VID_%04u.%s", dirs[d], i, avi ? "avi" : "mp4");
			fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
			if (fd >= 0 || errno != EEXIST)
				break;
		}
		if (fd < 0)
			fd = -errno;
	}
	if (fd < 0) {
		free(rgb);
		printf("camera-record: FAIL %d creating a file\n", fd);
		return fd;
	}
	bool camera = !test && !fw89_camera_open();
	unsigned flags = (test ? FW89_RECORD_TEST : 0) | (avi ? FW89_RECORD_AVI : 0);
	int ret = test || camera ? fw89_camera_record_start(size, fd, flags) : -ENODEV;
	uint64_t start = now_us();
	for (unsigned frame = 0; !ret && now_us() - start < seconds * 1000000ull; frame++)
		ret = fw89_camera_record_view(
		        every && frame % every == 0 ? rgb : NULL, SCREEN_WIDTH, SCREEN_HEIGHT);
	free(rgb);
	int sound = fw89_camera_record_sound();
	uint32_t ms = 0, pictures = 0;
	uint64_t bytes = 0;
	fw89_camera_record_progress(&ms, &bytes, &pictures);
	int stop = fw89_camera_record_stop();
	if (!ret)
		ret = stop;
	if (camera)
		fw89_camera_close();
	if (close(fd) < 0 && !ret)
		ret = -errno;
	printf("camera-record: %s %u pictures in %lu ms (%lu.%lu frames/s), %lu bytes, sound %d\n",
	        path, (unsigned)pictures, (unsigned long)ms,
	        ms ? (unsigned long)(pictures * 1000ul / ms) : 0ul,
	        ms ? (unsigned long)(pictures * 10000ul / ms % 10) : 0ul, (unsigned long)bytes, sound);
	printf("camera-record: %s %d\n", ret ? "FAIL" : "PASS", ret);
	return ret;
}

int camera_cmd(int argc, char *argv[]) {
	if (argc >= 1 && !strcmp(argv[0], "camera-record"))
		return record_cmd(argc, argv);
	if (argc >= 1 && !strcmp(argv[0], "camera-dump"))
		return dump_cmd(argc, argv);
	return bench_cmd(argc, argv);
}
