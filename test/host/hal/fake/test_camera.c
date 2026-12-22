/* SPDX-License-Identifier: MIT */
/* hal/src/camera/camera_port.c, third_party/siecamera and platform/camera on fake registers. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <board.h>
#include <hal/os.h>
#include <hal/camera.h>
#include <platform/camera.h>
#include <platform/cpu.h>
#include <pmb887x.h>
#include <encode/encode.h>
#include <siecamera.h>
#include "camera_bus.h"
#include "fw89_camera.h"

static enum cpu_level level;
void cpu_request(enum cpu_client client, enum cpu_level min) {
	assert(client == CPU_CLIENT_CAMERA);
	level = min;
}

static struct fw89_board board;
static uint32_t regs[64], gpio[128], con2, con3, osc;
static uint64_t now;
static int transfers, version, live;
static bool busy, missing, frame_ready = true;
/* A frame the CIF has begun: like the handset's, it ends only while the sensor clocks. */
static bool frame_open;
static char logs[4096];
/* The scene the fake CIF writes: luma of the first row pair, of the rest, and the two chroma
   planes in the order the CIF writes them. */
static uint8_t luma_top = 200, luma = 81, first = 90, second = 240;

const struct fw89_board *fw89_board(void) {
	return &board;
}
volatile uint32_t *fake_mmio32(uint32_t a) {
	if (a >= CIF_BASE && a < CIF_BASE + sizeof(regs))
		return &regs[(a - CIF_BASE) / 4];
	if (a >= GPIO_BASE + 32 && a < GPIO_BASE + 32 + sizeof(gpio))
		return &gpio[(a - GPIO_BASE - 32) / 4];
	if (a == VIC_BASE)
		return &regs[63];
	if (a == CGU_BASE + 0xac)
		return &con2;
	if (a == CGU_BASE + 0xb4)
		return &con3;
	assert(a == CGU_BASE + 0xa0);
	return &osc;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	assert(!s);
}
void hal_vlog(enum hal_log_level l, const char *fmt, va_list ap) {
	(void)l;
	size_t n = strlen(logs);
	vsnprintf(logs + n, sizeof(logs) - n, fmt, ap);
	n = strlen(logs);
	if (n + 1 < sizeof(logs))
		strcat(logs, "\n");
}
void hal_log(enum hal_log_level l, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	hal_vlog(l, fmt, ap);
	va_end(ap);
}
void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}
void *hal_dma_alloc(size_t size) {
	live++;
	return aligned_alloc(32, (size + 31) & ~(size_t)31);
}
void hal_dma_free(void *p) {
	live--;
	free(p);
}
bool hal_dma_reachable(const void *p, size_t n) {
	(void)p;
	(void)n;
	return true;
}
void hal_dcache_clean(const void *p, size_t n) {
	(void)p;
	assert(n == regs[0x38 / 4] || !regs[0x38 / 4] || n);
}
/* The frame's invalidate: what the CIF wrote, in its format 2 (doc/format.md in siecamera). */
void hal_dcache_invalidate(void *p, size_t n) {
	unsigned w = regs[0x48 / 4];
	assert(w && n == (size_t)w * (n / w));
	uint8_t *out = p;
	for (size_t pair = 0; pair < n / (3 * w); pair++) {
		uint8_t y = pair ? luma : luma_top;
		memset(out, y, w);
		for (unsigned x = 0; x < w / 16; x++) {
			uint8_t *b = out + w + 32 * x;
			memset(b, y, 16);
			memset(b + 16, first, 8);
			memset(b + 24, second, 8);
		}
		out += 3 * w;
	}
}
uint64_t hal_time_us(void) {
	return now;
}
/* The CIF's FRAME and ERR lines: delivered at the next sleep, as a frame ends meanwhile. */
static hal_irq_handler_t cif_handler;
static void *cif_arg;
static bool irq_on;
int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	assert(irq == VIC_CIF_FRAME_IRQ || irq == VIC_CIF_ERR_IRQ);
	cif_handler = handler;
	cif_arg = arg;
	return 0;
}
void hal_irq_enable(int irq) {
	(void)irq;
	irq_on = true;
}
void hal_irq_disable(int irq) {
	(void)irq;
	irq_on = false;
}
void hal_msleep(uint32_t ms) {
	now += ms * 1000;
	if ((con3 & CGU_CON3_CLKOUT2_EN) && (gpio[GPIO_CIF_PD] & GPIO_DATA_HIGH))
		frame_open = false;
	regs[0x28 / 4] = busy || frame_open ? BIT(16) : 0;
	regs[0xa8 / 4] = frame_ready && (regs[0x20 / 4] & 6) == 2 ? 2 : regs[0xa8 / 4];
	if (irq_on && (regs[0xa8 / 4] & 6))
		cif_handler(VIC_CIF_FRAME_IRQ, cif_arg);
}
int camera_transfer(uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	assert(n == (addr == 0x30 ? 1 : 2));
	transfers++;
	if (missing)
		return -EIO;
	if (read && addr == 0x30)
		data[0] = reg == 10 ? 0x96 : reg == 11 ? version : reg;
	else if (read)
		data[0] = data[1] = reg;
	return 0;
}

static uint8_t file[4 * 1024 * 1024];
static size_t file_size;
static int collect(void *ctx, const void *data, size_t n) {
	(void)ctx;
	assert(file_size + n <= sizeof(file));
	memcpy(file + file_size, data, n);
	file_size += n;
	return 0;
}
static int full(void *ctx, const void *data, size_t n) {
	(void)ctx;
	(void)data;
	(void)n;
	return -ENOSPC;
}

struct still {
	bool bmp;
	unsigned quality;
	enc_write_fn write;
};

/* What the SDK's fw89_camera_still does with the lent picture (sdk/src/camera.c). */
static int encode(void *ctx, unsigned w, unsigned h, camera_pair_fn pair, void *pair_ctx) {
	const struct still *s = ctx;
	struct enc_picture im = {w, h, pair, pair_ctx};
	void *work = malloc(s->bmp ? enc_bmp_work(&im) : enc_jpeg_work(&im));
	int ret = s->bmp ? enc_bmp(&im, s->write, NULL, work)
	                 : enc_jpeg(&im, s->quality, s->write, NULL, work);
	free(work);
	return ret;
}

static int still(unsigned size, bool bmp, unsigned quality, enc_write_fn write) {
	struct still s = {bmp, quality, write};
	return camera_picture(size, encode, &s);
}

/* The SOF0's height and width. */
static void jpeg_size(unsigned *w, unsigned *h) {
	assert(file[0] == 0xff && file[1] == 0xd8);
	assert(file[file_size - 2] == 0xff && file[file_size - 1] == 0xd9);
	for (size_t i = 2; i + 8 < file_size; i++)
		if (file[i] == 0xff && file[i + 1] == 0xc0) {
			*h = file[i + 5] << 8 | file[i + 6];
			*w = file[i + 7] << 8 | file[i + 8];
			return;
		}
	assert(!"no SOF0");
}

static uint8_t bgr[CAMERA_BGR_BYTES];

static int lend_video(
        void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	uint8_t y0[176], y1[176], cb[88], cr[88];
	for (unsigned p = 0; p < height / 2; p++)
		pair(pair_ctx, p, y0, y1, cb, cr);
	((unsigned *)ctx)[0] = width;
	((unsigned *)ctx)[1] = height;
	return 0;
}

static int lend_video_320(
        void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	uint8_t y0[320], y1[320], cb[160], cr[160];
	for (unsigned p = 0; p < height / 2; p++) {
		pair(pair_ctx, p, y0, y1, cb, cr);
		assert(y0[0] == (p ? luma : luma_top) && cb[0] == first && cr[159] == second);
	}
	((unsigned *)ctx)[0] = width;
	return 0;
}

int main(void) {
	board.phone = FW89_PHONE_S75;
	assert(camera_open() == -ENODEV && !con3);
	board.phone = FW89_PHONE_E71;
	assert(camera_open() == -ENODEV && !transfers && strstr(logs, "unexpected CIF ID"));
	CIF_ID = SIECAMERA_CIF_ID;
	missing = true;
	assert(camera_open() == -ENODEV && !gpio[113] && !(con3 & CGU_CON3_CLKOUT2_EN));
	missing = false;

	/* E71: the OV9655 (id 8) sends Cr first. */
	version = 0x57;
	assert(!camera_open() && level == CPU_LEVEL_52M && strstr(logs, "camera: sensor 8 OV9655"));
	assert(gpio[113] == 0x700 && (con3 & CGU_CON3_CLKOUT2_EN));
	assert(!camera_frame(bgr) &&
	        strstr(logs, "CIF crop 0,32 1280x960 -> 320x240 reduced format 2"));
	assert(regs[0x38 / 4] == 115200 && regs[0x30 / 4] - regs[0x2c / 4] == 76800);
	assert(regs[0x34 / 4] - regs[0x30 / 4] == 19200 && regs[0x48 / 4] == 320);
	assert(regs[0x70 / 4] == 1 << 20 && regs[0x74 / 4] == 1 << 20 && regs[0x84 / 4] == 32);
	assert((regs[0x20 / 4] & 0xff8) == 0x550);
	/* Cb 240, Cr 90: blue. The top row (BMP order: last) has the brighter first pair. */
	assert(bgr[0] == 255 && bgr[2] < 40 && bgr[CAMERA_BGR_BYTES - 3] == 255);
	assert(bgr[CAMERA_BGR_BYTES - 2] > bgr[1] + 60);
	assert(!camera_close() && level == CPU_LEVEL_6M5 && !gpio[113]);
	assert(live == 1);

	/* EL71: the OV9650 (id 9), Cb first: red. */
	board.phone = FW89_PHONE_EL71;
	hal_camera()->script = NULL;
	hal_camera()->sensor = NULL;
	hal_camera()->candidates = CAMERA_EL71;
	version = 0x52;
	logs[0] = 0;
	assert(!camera_open() && strstr(logs, "camera: sensor 9 OV9650"));
	assert(strstr(logs, "OV9650 tables 0 12 1 9 19 applied, 4 writes"));
	assert(!camera_open());
	assert(!camera_frame(bgr) && bgr[0] < 40 && bgr[2] > 230);
	assert(camera_frame(NULL) == -EINVAL);
	/* The preview streams: three buffers, the CIF restarted from its interrupt into another
	   one than the frame just taken. */
	assert(irq_on && hal_camera()->stream && live == 3);
	uint32_t taken = regs[0x2c / 4];
	assert(!camera_frame(bgr) && regs[0x2c / 4] != taken && hal_camera()->stream->frames >= 2);
	struct camera_video_stats vs;
	camera_video_stats(&vs);
	assert(vs.preview_us == 0 && vs.age_us == camera_frame_age_us());
	/* At the sensor's video timing while previewing, the stock's for stills. */
	assert(hal_camera()->video && strstr(logs, "OV9650 video timing on") && vs.sensor_expected_us);

	/* Stills: every size's JPEG and BMP, a write error. */
	static const unsigned sizes[][2] = {{1280, 1024}, {640, 480}, {320, 240}, {240, 320}};
	for (unsigned i = 0; i < CAMERA_SIZES; i++) {
		unsigned w = 0, h = 0;
		file_size = 0;
		assert(!still(i, false, 80, collect));
		jpeg_size(&w, &h);
		assert(w == sizes[i][0] && h == sizes[i][1] && live == 3);
	}
	assert(strstr(logs, "camera: picture 1280x1024: capture"));
	assert(!hal_camera()->video && strstr(logs, "OV9650 video timing off"));
	assert(!camera_frame(bgr) && hal_camera()->video);
	assert(strstr(logs, "CIF crop 0,0 1280x1024 -> 1280x1024 format 2"));
	for (unsigned i = 0; i < CAMERA_SIZES; i++) {
		unsigned w = sizes[i][0], h = sizes[i][1];
		file_size = 0;
		assert(!still(i, true, 80, collect) && live == 3);
		assert(file_size == 54 + w * h * 3 && file[0] == 'B' && file[1] == 'M' && file[28] == 24);
		assert((unsigned)(file[18] | file[19] << 8) == w &&
		        (unsigned)(file[22] | file[23] << 8) == h);
		/* Red; the frame's top row, brighter, comes last (the wallpaper's crop starts lower). */
		assert(file[54] < 40 && file[56] > 230 && file[file_size - 1] > 230);
		assert(i == 3 ? file[file_size - 2] == file[55] : file[file_size - 2] > file[55] + 30);
	}
	assert(still(2, false, 80, full) == -ENOSPC && live == 3);
	assert(still(4, false, 80, collect) == -EINVAL);
	assert(camera_picture(2, NULL, NULL) == -EINVAL);

	/* A dump while open, then one with a session of its own. */
	file_size = 0;
	assert(!camera_dump(2, collect, NULL));
	assert(!memcmp(file, SIECAMERA_DUMP_MAGIC, 8) && file[8] == 0x40 && file[9] == 1);
	assert(file[13] == 9 && file_size > 115200 && live == 3);
	/* The stock's recording row, raw in format 4. */
	file_size = 0;
	assert(!camera_dump(CAMERA_SIZES, collect, NULL) && file[12] == 4 && live == 3);
	assert(file_size > 176 * 144 * 3 / 2 && file_size < 115200);
	assert(camera_dump(CAMERA_SIZES + 1, collect, NULL) == -EINVAL);

	/* A video frame: the preview's centre lent at the recording's size, and the preview. */
	unsigned lent[2] = {0, 0};
	assert(!camera_video_frame(176, 144, lend_video, lent, bgr) && lent[0] == 176 &&
	        lent[1] == 144);
	assert(!camera_video_frame(320, 240, lend_video_320, lent, NULL) && lent[0] == 320);
	assert(camera_video_frame(176, 145, lend_video, lent, bgr) == -EINVAL);

	/* The CIF's error, a frame that never comes, an abort. */
	frame_ready = false;
	regs[0xa8 / 4] = 6;
	assert(camera_frame(bgr) == -EIO);
	regs[0xa8 / 4] = 0;
	uint64_t start = now;
	assert(camera_frame(bgr) == -ETIMEDOUT && now - start >= 1000000);
	camera_abort();
	start = now;
	assert(camera_frame(bgr) == -ECANCELED && now - start < 10000);
	assert(!camera_close() && level == CPU_LEVEL_52M);
	assert(!camera_close() && level == CPU_LEVEL_6M5);
	assert(camera_close() == -EINVAL);

	frame_ready = true;
	file_size = 0;
	assert(!camera_dump(1, collect, NULL) && file_size > 1843200 && live == 1 && !gpio[113]);
	assert(!irq_on);
	assert(level == CPU_LEVEL_6M5);

	/* Closed mid-frame while streaming (the handset's "CIF drain timed out"): the CIF is drained
	   before the sensor's clock goes. */
	assert(!camera_open() && !camera_frame(bgr) && hal_camera()->stream);
	frame_open = true;
	regs[0x28 / 4] = BIT(16);
	assert(!camera_close() && !frame_open && !hal_camera()->stalled && level == CPU_LEVEL_6M5);
	assert(!gpio[GPIO_CIF_PD] && !(con3 & CGU_CON3_CLKOUT2_EN) && live == 1);

	/* A CIF that does not stop keeps the buffer it was writing until a start drains it. */
	assert(!camera_open() && !camera_frame(bgr));
	busy = true;
	regs[0x28 / 4] = BIT(16);
	/* The stream still hands out the frame that ended; the next one never comes. */
	assert(!camera_frame(bgr) && camera_frame(bgr) == -ETIMEDOUT && hal_camera()->stalled);
	assert(camera_close() == -ETIMEDOUT && level == CPU_LEVEL_52M && !gpio[113]);
	assert(camera_open() == -EBUSY && live == 3 && !gpio[113]);
	/* Once it stops with the sensor clocking the camera opens again, on the buffers it kept. */
	busy = false;
	frame_open = true;
	regs[0x28 / 4] = BIT(16);
	assert(!camera_open() && !hal_camera()->stalled && !frame_open);
	assert(strstr(logs, "CIF stopped after the sensor clock returned"));
	assert(!camera_frame(bgr) && live == 3);
	assert(!camera_close() && level == CPU_LEVEL_6M5 && live == 1);
	puts("camera tests passed");
	return 0;
}
