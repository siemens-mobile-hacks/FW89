/* SPDX-License-Identifier: MIT */
/* SGOLD's recorders (platform/dsp/mic.c, sgold_mic.c) on a fake DSP and PMIC: the order of a chain whose
 * gate comes last, FW89's routine on its way into the DSP and out, its frames, and what can go wrong. test/emu/sgold_mic.py compares it with every phone's stock. */
#include <assert.h>
#include <complex.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>

#include "sgold_internal.h"
#include "../../../platform/dsp/dsp_recorder_code.h"
#include "../../../platform/dsp/sgold_scale.c"

#define FLAG    0x4000u
#define COUNT   (FW89_DSP_RECORDER_COUNT - 0xd800u)
#define SAMPLES 160u
#define STOCK_HOOK 0x01f6 /* the S66's stream has it */
#define CALLS(code) (code)[FW89_DSP_RECORDER_STOCK + 1 - FW89_DSP_RECORDER_CODE]

static struct fw89_board phone;
static uint16_t sent[32][16];
static unsigned int commands, resets, sem;
static int fail_at; /* the command that the DSP doesn't answer; -1: none */
static int dsp_state; /* dsp_power_hold()'s answer */
static bool pmic_ok, mic_on, mic_wide, playing, irq_on;
static uint16_t ram[2048], code[64], hook; /* the DSP's */
static bool bad_ram;
static const uint8_t *route;
static uint16_t flags;
static uint64_t now;
static hal_irq_handler_t handler;

const struct fw89_board *fw89_board(void) { return &phone; }

int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t n) {
	(void)pipe;
	if (fail_at == words[0])
		return -ETIMEDOUT;
	assert(commands < 32 && n <= 16);
	memset(sent[commands], 0, sizeof(sent[0]));
	memcpy(sent[commands++], words, n * 2);
	if (words[0] >= 0x20 && words[0] <= 0x23)
		assert(n == 4);
	if (words[0] == 0x22) {
		assert(words[2] == FW89_DSP_RECORDER_CODE && words[3] <= 64);
		memcpy(code, ram + words[1], words[3] * 2);
		code[7] ^= bad_ram;
	} else if (words[0] == 0x23) {
		assert(words[1] == FW89_DSP_RECORDER_CODE);
		memcpy(ram + words[2], code, words[3] * 2);
	} else if (words[0] == 0x20) {
		assert(words[2] == FW89_DSP_RECORDER_HOOK && words[3] == 1);
		hook = ram[words[1]];
	} else if (words[0] == 0x21) {
		assert(words[1] == FW89_DSP_RECORDER_HOOK && words[3] == 1);
		ram[words[2]] = hook;
	}
	return 0;
}
const uint8_t *sgold_route_words(unsigned int offset, unsigned int length) {
	static const uint8_t zero[64];
	assert(length * 2 <= sizeof(zero));
	return route && offset == 0x11a0054 ? route : zero;
}
int sgold_audio_reset(void) { resets++; return 0; }
static const uint8_t *calibration;
static uint32_t calibration_size;
static bool flash_held, flash_refused;
bool flashmap_apps_hold(bool on) {
	assert(flash_held != on);
	flash_held = on && !flash_refused;
	return !flash_refused;
}
int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *b) {
	assert(region == SCALE_PTR(0x1000) && size == 0x20000 && id == 0x42);
	assert(flash_held != flash_refused);
	*b = (struct eelite_block){.data = calibration, .size = calibration_size};
	return calibration ? 0 : -ENOENT;
}
bool sgold_ima_running(void) { return playing; }
bool dsp_midi_running(void) { return false; }
uint32_t dsp_restart_count(void) { return 0; }
static int dsp_holds;
int dsp_power_hold(void) {
	dsp_holds += dsp_state == 0;
	return dsp_state;
}
void dsp_power_release(void) { assert(--dsp_holds >= 0); }
static bool headset_on, headset_wide;
int sgold_headset_record(bool on, bool wide) {
	headset_on = on;
	headset_wide = wide;
	return 0;
}
bool hal_sgold_microphone(bool on, bool wide) {
	mic_on = on && pmic_ok;
	mic_wide = wide;
	return !on || pmic_ok;
}

uint16_t hal_dsp_flags(void) { return flags; }
void hal_dsp_flags_clear(uint16_t mask) { flags &= (uint16_t)~mask; }
void hal_dsp_shared_read(unsigned int word, uint16_t *dst, size_t n) {
	if (word != 0xd7) {
		assert(word + n <= 2048);
		memcpy(dst, ram + word, n * 2);
		return;
	}
	assert(n == DSP_MIC_AMR_WORDS);
	for (size_t i = 0; i < n; i++)
		dst[i] = (uint16_t)(now / 20000 + i);
}
void hal_dsp_shared_write(unsigned int word, const uint16_t *src, size_t n) {
	assert(word + n <= 2048);
	memcpy(ram + word, src, n * 2);
}
void hal_dsp_shared_set(unsigned int word, uint16_t value) { ram[word] = value; }
uint16_t hal_dsp_shared_get(unsigned int word) { return ram[word]; }
int hal_dsp_irq_attach(unsigned int line, hal_irq_handler_t h, void *arg) {
	(void)arg;
	assert(line == 3);
	handler = h;
	return 0;
}
void hal_dsp_irq_enable(unsigned int line, bool on) {
	assert(line == 3);
	irq_on = on;
}

uint64_t hal_time_us(void) { return now; }
hal_irqstate_t hal_irq_save(void) { return 0; }
void hal_irq_restore(hal_irqstate_t s) { (void)s; }
void hal_mutex_init(hal_mutex_t *m) { (void)m; }
void hal_mutex_lock(hal_mutex_t *m) { (void)m; }
void hal_mutex_unlock(hal_mutex_t *m) { (void)m; }
void hal_sem_init(hal_sem_t *s, unsigned int value) { (void)s; sem = value; }
void hal_sem_destroy(hal_sem_t *s) { (void)s; }
void hal_sem_post(hal_sem_t *s) { (void)s; sem++; }
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)s;
	if (sem) {
		sem--;
		return true;
	}
	now += ms * 1000u;
	return false;
}
void hal_log(enum hal_log_level level, const char *fmt, ...) { (void)level; (void)fmt; }

static void frame(void) {
	now += 20000;
	flags |= FLAG;
	if (irq_on)
		handler(0, NULL);
}

/* What the routine does with a frame, whose samples are value; irq false: nobody has time for it yet. */
static void pcm_frame(uint16_t value, bool irq) {
	const unsigned int at = ram[COUNT + 1] - 0xd800u;

	assert(hook == FW89_DSP_RECORDER_CODE && at >= COUNT + 2 && at + SAMPLES <= COUNT + 2 + 3 * SAMPLES);
	for (unsigned int i = 0; i < SAMPLES; i++)
		ram[at + i] = value;
	ram[COUNT + 1] = (uint16_t)(ram[COUNT + 1] + SAMPLES);
	if (ram[COUNT + 1] == FW89_DSP_RECORDER_END)
		ram[COUNT + 1] = FW89_DSP_RECORDER_SLOTS;
	ram[COUNT]++;
	flags |= FLAG;
	if (irq && irq_on)
		handler(0, NULL);
}

static void setup(void) {
	phone = (struct fw89_board){.eelite = 0x1000, .audio_scale = {0x1000, 0x3000, 0x1000, 0x3000},
	        .mic_gain = 3, .mic_levels = {0x111, 0x222, 0x333}, .mic_gate = {0, 5, 6}};
	commands = resets = 0;
	fail_at = -1;
	pmic_ok = true;
	playing = false;
	bad_ram = false;
	hook = STOCK_HOOK;
	route = NULL;
}

static const uint16_t *command(uint16_t id, unsigned int nth) {
	for (unsigned int i = 0; i < commands; i++)
		if (sent[i][0] == id && !nth--)
			return sent[i];
	return NULL;
}

/* The headers of the chain's records, in the order sent. */
static void chain(const uint16_t *headers, unsigned int n) {
	unsigned int got = 0;
	for (unsigned int i = 0; i < commands; i++)
		if (sent[i][0] == 0x2b && sent[i][2] != 1) {
			assert(got < n && sent[i][2] == headers[got]);
			got++;
		}
	assert(got == n);
}

static void test_chain(void) {
	setup();
	assert(dsp_mic_start(44100, AUDIO_SPEAKER) == -ENOTSUP);
	assert(dsp_mic_start(DSP_MIC_AMR, AUDIO_SPEAKER) == 0);
	chain((const uint16_t[]){0x0013, 0x0115, 0x0208, 0x0311, 0x0416, 0x0500, 0x0603}, 7);
	assert(sent[commands - 1][0] == 0x19 && sent[commands - 1][1] == 0x7100 && resets == 1 && mic_on && hook == STOCK_HOOK);
	assert(dsp_mic_start(DSP_MIC_AMR, AUDIO_SPEAKER) == -EBUSY);
	assert(dsp_mic_stop() == 0 && !mic_on && !irq_on && resets == 2);
	assert(sent[commands - 1][0] == 0x19 && sent[commands - 1][1] == 0);
	assert(dsp_mic_stop() == -EINVAL);

	setup();
	memset(phone.mic_levels, 0, sizeof(phone.mic_levels));
	phone.mic_gate[0] = 0x2011;
	assert(dsp_mic_start(DSP_MIC_AMR, AUDIO_SPEAKER) == 0);
	chain((const uint16_t[]){0x0008, 0x0100, 0x0203, 0x2011}, 4);
	dsp_mic_stop();
}

/* The phone's own words, each within the script's limits; the CX65's and the SL65's differ. */
static void test_scale(void) {
	static const struct {
		uint8_t data[4], size;
		uint16_t limits[4], words[2];
	} cases[] = {
	        {{0x7a, 0x1b, 0x00, 0x20}, 8, {0x1000, 0x3000, 0x1000, 0x3000}, {0x1b7a, 0x2000}},
	        {{0x00, 0x10, 0x00, 0x30}, 4, {0x1000, 0x3000, 0x1000, 0x3000}, {0x1000, 0x3000}},
	        {{0xff, 0x0f, 0x01, 0x30}, 4, {0x1000, 0x3000, 0x1000, 0x3000}, {0x2000, 0x2000}},
	        {{0xff, 0x0f, 0x01, 0x11}, 4, {0x0f24, 0x35d8, 0x1000, 0x3000}, {0x0fff, 0x1101}},
	        {{0x00, 0x40, 0x01, 0x20}, 4, {0x1000, 0x4000, 0x2000, 0x2000}, {0x4000, 0x2000}},
	        {{0x7a, 0x1b, 0x00, 0x20}, 2, {0x1000, 0x3000, 0x1000, 0x3000}, {0x2000, 0x2000}},
	};
	uint16_t words[2];

	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
		assert(choose(cases[i].data, cases[i].size, cases[i].limits, words) == (cases[i].size >= 4) &&
		        words[0] == cases[i].words[0] && words[1] == cases[i].words[1]);
	assert(!choose(NULL, 0, cases[0].limits, words) && words[0] == 0x2000 && words[1] == 0x2000);

	/* Not found while the flash was busy: the default for now. */
	setup();
	flash_refused = true;
	assert(sgold_audio_scale() == 0 && sent[0][0] == 0x29 && sent[0][1] == 0x2000 && sent[0][2] == 0x2000);
	flash_refused = false;
	calibration = cases[0].data;
	calibration_size = 8;
	for (unsigned int i = 1; i <= 2; i++) {
		assert(sgold_audio_scale() == 0 && sent[i][0] == 0x29 && sent[i][1] == 0x1b7a && sent[i][2] == 0x2000);
		calibration = NULL; /* kept */
	}
	assert(!flash_held);
}

static void test_failures(void) {
	setup();
	playing = true; /* what plays isn't cut */
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EBUSY && !mic_on && !resets && !commands);
	assert(!dsp_holds);
	setup();
	pmic_ok = false;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EIO && !mic_on && !irq_on && resets == 2);
	assert(!dsp_holds);
	for (int command = 0x19; command <= 0x2d; command++) {
		if (command != 0x19 && command != 0x25 && command != 0x2b && command != 0x2d)
			continue;
		setup();
		fail_at = command;
		assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -ETIMEDOUT && !mic_on && !irq_on);
	}
	setup();
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
	dsp_mic_stop();
	setup();
}

static void test_frames(void) {
	uint16_t words[DSP_MIC_AMR_WORDS];
	uint32_t age;
	struct dsp_mic_stats st;

	setup();
	assert(dsp_mic_read_amr(words, &age, 10) == -EINVAL);
	assert(dsp_mic_start(DSP_MIC_AMR, AUDIO_SPEAKER) == 0);
	assert(dsp_mic_read_amr(words, &age, 100) == -ETIMEDOUT);
	frame();
	const uint16_t first = (uint16_t)(now / 20000);
	assert(!(flags & FLAG));
	now += 3000;
	assert(dsp_mic_read_amr(words, &age, 100) == DSP_MIC_AMR_WORDS && age == 3000);
	assert(words[0] == first && words[16] == first + 16);
	now -= 3000;
	/* A reader held up for longer than the ring loses the newest ones, counted. */
	for (int i = 0; i < 18; i++)
		frame();
	dsp_mic_get_stats(&st);
	assert(st.blocks == 19 && st.lost == 2 && st.late == 0);
	for (int i = 0; i < 16; i++)
		assert(dsp_mic_read_amr(words, &age, 100) == DSP_MIC_AMR_WORDS && words[0] == first + 1 + i);
	now += 20000;
	frame();
	dsp_mic_get_stats(&st);
	assert(st.late == 1);
	dsp_mic_stop();
	frame();
	assert(flags & FLAG); /* nobody listens after the stop */
}

/* The routine is read back and its hook set before the mode, and the hook cleared after it. */
static void test_pcm_start(void) {
	setup();
	assert(!dsp_holds);
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0 && mic_on && !mic_wide);
	assert(dsp_holds == 1);
	assert(CALLS(code) == STOCK_HOOK);
	CALLS(code) = CALLS(fw89_dsp_recorder_record_0);
	assert(!memcmp(code, fw89_dsp_recorder_record_0, sizeof(fw89_dsp_recorder_record_0)));
	assert(commands > 5 && hook == FW89_DSP_RECORDER_CODE);
	static const uint16_t order[] = {0x21, 0x22, 0x23, 0x20, 0x19};
	for (unsigned int i = 0; i < 5; i++)
		assert(sent[commands - 5 + i][0] == order[i]);
	assert(sent[commands - 1][1] == 0x0010 && ram[COUNT] == 0 && ram[COUNT + 1] == FW89_DSP_RECORDER_SLOTS);
	assert(command(0x25, 0)[5] == 0);
	dsp_mic_stop();
	assert(hook == STOCK_HOOK && sent[commands - 2][0] == 0x19 && sent[commands - 2][1] == 0 && !mic_on);

	/* The headset's microphone comes by its own route, the recorder is the same. */
	setup();
	assert(dsp_mic_start(DSP_MIC_WIDE, AUDIO_HEADSET) == 0 && headset_on && headset_wide && !mic_on);
	assert(hook == FW89_DSP_RECORDER_CODE && sent[commands - 1][0] == 0x19);
	dsp_mic_stop();
	assert(hook == STOCK_HOOK && !headset_on && !mic_on);
	uint16_t clock[12] = {0x25, 0x0c, 1, 0, 0x47, 0x1010, 0x659, 0x1010, 0x659}, level[3] = {0x2b, 2, 0x0015};
	sgold_mic_widen(clock);
	sgold_mic_widen(level);
	assert(clock[5] == 0x1020 && clock[7] == 0x1020 && clock[6] == 0x659 && level[2] == 0x0015);

	setup();
	assert(dsp_mic_start(DSP_MIC_WIDE, AUDIO_SPEAKER) == 0 && mic_wide);
	assert(command(0x25, 0)[5] == 0x1020 && command(0x25, 0)[7] == 0x1020 && command(0x25, 0)[6] == 0);
	dsp_mic_stop();

	setup(); /* the DSP's memory doesn't hold it: a jump there would hang the DSP */
	bad_ram = true;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EIO && hook == STOCK_HOOK && !mic_on && !irq_on);
	setup(); /* no command's answer, nor a stream that FW89 knows */
	hook = 0x1234;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EADDRINUSE && hook == 0x1234 && !mic_on);

	setup(); /* a DSP that hung and doesn't come back */
	dsp_state = -ETIMEDOUT;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -ETIMEDOUT && !commands && !mic_on);
	dsp_state = 0;

	setup(); /* a stream without a patch there */
	hook = 0;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0 && CALLS(code) == FW89_DSP_RECORDER_NONE);
	dsp_mic_stop();
	assert(hook == 0);

	/* The hook can't be given back: the next recording still calls the stock's patch and gives it back. */
	setup();
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
	fail_at = 0x20;
	dsp_mic_stop();
	assert(hook == FW89_DSP_RECORDER_CODE && !mic_on);
	fail_at = -1;
	commands = 0;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0 && CALLS(code) == STOCK_HOOK);
	dsp_mic_stop();
	assert(hook == STOCK_HOOK);
	for (int id = 0x20; id <= 0x23; id++) {
		setup();
		fail_at = id;
		assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -ETIMEDOUT && !mic_on && !irq_on);
	}
	setup();
}

static void read_block(uint16_t value) {
	int16_t pcm[SAMPLES];
	uint32_t age;

	assert(dsp_mic_read(pcm, SAMPLES, &age, 100) == SAMPLES);
	assert((uint16_t)pcm[0] == value && (uint16_t)pcm[SAMPLES - 1] == value);
}

static void test_pcm_frames(void) {
	struct dsp_mic_stats st;
	uint32_t age;
	int16_t pcm[SAMPLES];

	setup();
	assert(dsp_mic_start(DSP_MIC_WIDE, AUDIO_SPEAKER) == 0);
	ram[COUNT] = 0;
	for (uint16_t i = 0; i < 7; i++) {
		now += 10000;
		pcm_frame(100 + i, true);
		read_block(100 + i);
	}
	/* Two while the interrupt was held up: both are there, the older one 10 ms older. */
	now += 10000;
	pcm_frame(200, false);
	now += 10000;
	pcm_frame(201, true);
	assert(dsp_mic_read(pcm, SAMPLES, &age, 100) == SAMPLES && pcm[0] == 200 && age == 10000);
	read_block(201);
	dsp_mic_get_stats(&st);
	assert(st.blocks == 9 && st.lost == 0 && st.late == 0 && st.min_step_us == 10000 &&
	        st.max_step_us == 10000 && st.rate == 16000);
	/* Four: the DSP may be at the third place, so the two oldest are gone, and counted. */
	for (uint16_t i = 0; i < 4; i++)
		pcm_frame(300 + i, i == 3);
	read_block(302);
	read_block(303);
	dsp_mic_get_stats(&st);
	assert(st.lost == 2);
	now += 10000;
	pcm_frame(400, true);
	read_block(400);
	assert(dsp_mic_read(pcm, SAMPLES, &age, 100) == -ETIMEDOUT);
	dsp_mic_stop();

	/* 65536 frames are 11 minutes. */
	setup();
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
	for (unsigned int i = 0; i < 65600; i++) {
		now += 20000;
		pcm_frame((uint16_t)i, true);
		read_block((uint16_t)i);
	}
	dsp_mic_get_stats(&st);
	assert(st.lost == 0 && st.late == 0 && st.blocks == 65600);
	dsp_mic_stop();
}

static double level(const uint16_t w[5], double hz, double rate) {
	const double b1 = (int16_t)w[0] / 16384.0, a1 = (int16_t)w[1] / 16384.0, b2 = (int16_t)w[2] / 32768.0,
	             a2 = (int16_t)w[3] / 32768.0, b0 = (int16_t)w[4] / 32768.0;
	const double complex z = cexp(-2 * I * acos(-1) * hz / rate);

	return 20 * log10(cabs((b0 + b1 * z + b2 * z * z) / (1 + a1 * z + a2 * z * z)));
}

/* A high-pass at 300 Hz and the C65's second section, whose last word passes 1 at 16 kHz: the same sound
 * at both rates, but for the gain that the latter costs. */
static void test_wide_filter(void) {
	static const uint16_t words[10] = {40609, 38227, 24927, 23402, 24927, 41379, 42705, 16943, 19543, 32715};
	setup();
	route = (const uint8_t *)words;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
	const uint16_t *narrow = command(0x2b, 3);
	assert(narrow[2] == 0x0208 && !memcmp(narrow + 3, words, 20));
	dsp_mic_stop();
	setup();
	route = (const uint8_t *)words;
	assert(dsp_mic_start(DSP_MIC_WIDE, AUDIO_SPEAKER) == 0);
	const uint16_t *wide = command(0x2b, 3);
	for (int section = 0; section < 2; section++)
		for (double hz = 100; hz <= 1000; hz += 100)
			assert(fabs(level(words + 5 * section, hz, 8000) - level(wide + 3 + 5 * section, hz, 16000)) < .25);
	dsp_mic_stop();
	setup();
}

int main(void) {
	test_scale();
	test_chain();
	test_failures();
	test_frames();
	test_pcm_start();
	test_pcm_frames();
	test_wide_filter();
	assert(dsp_holds == 0);
	puts("PASS");
	return 0;
}
