/* SPDX-License-Identifier: MIT */
/* SGOLD's recorder (platform/dsp/mic.c, sgold_mic.c) on a fake DSP and PMIC: the order of a chain whose
 * gate comes last, and what can go wrong. test/emu/sgold_mic.py compares it with every phone's stock. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>

#include "sgold_internal.h"
#include "../../../platform/dsp/sgold_scale.c"

#define FLAG 0x4000u

static struct fw89_board phone;
static uint16_t sent[32][16];
static unsigned int commands, resets, sem;
static int fail_at; /* the command that the DSP doesn't answer; -1: none */
static bool pmic_ok, mic_on, playing, irq_on;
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
	return 0;
}
const uint8_t *sgold_route_words(unsigned int offset, unsigned int length) {
	static const uint8_t zero[64];
	(void)offset;
	assert(length * 2 <= sizeof(zero));
	return zero;
}
int sgold_audio_reset(void) { resets++; return 0; }
static const uint8_t *calibration;
static uint32_t calibration_size;
int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *b) {
	assert(region == SCALE_PTR(0x1000) && size == 0x20000 && id == 0x42);
	*b = (struct eelite_block){.data = calibration, .size = calibration_size};
	return calibration ? 0 : -ENOENT;
}
bool sgold_ima_running(void) { return playing; }
bool dsp_midi_running(void) { return false; }
uint32_t dsp_restart_count(void) { return 0; }
bool hal_sgold_microphone(bool on) {
	mic_on = on && pmic_ok;
	return !on || pmic_ok;
}

uint16_t hal_dsp_flags(void) { return flags; }
void hal_dsp_flags_clear(uint16_t mask) { flags &= (uint16_t)~mask; }
void hal_dsp_shared_read(unsigned int word, uint16_t *dst, size_t n) {
	assert(word == 0xd7 && n == DSP_MIC_AMR_WORDS);
	for (size_t i = 0; i < n; i++)
		dst[i] = (uint16_t)(now / 20000 + i);
}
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

static void setup(void) {
	phone = (struct fw89_board){.eelite = 0x1000, .audio_scale = {0x1000, 0x3000, 0x1000, 0x3000},
	        .mic_gain = 3, .mic_levels = {0x111, 0x222, 0x333}, .mic_gate = {0, 5, 6}};
	commands = resets = 0;
	fail_at = -1;
	pmic_ok = true;
	playing = false;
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
	assert(dsp_mic_start(DSP_MIC_WIDE, AUDIO_SPEAKER) == -ENOTSUP);
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
	chain((const uint16_t[]){0x0013, 0x0115, 0x0208, 0x0311, 0x0416, 0x0500, 0x0603}, 7);
	assert(sent[commands - 1][0] == 0x19 && sent[commands - 1][1] == 0x7100 && resets == 1 && mic_on);
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EBUSY);
	assert(dsp_mic_stop() == 0 && !mic_on && !irq_on && resets == 2);
	assert(sent[commands - 1][0] == 0x19 && sent[commands - 1][1] == 0);
	assert(dsp_mic_stop() == -EINVAL);

	setup();
	memset(phone.mic_levels, 0, sizeof(phone.mic_levels));
	phone.mic_gate[0] = 0x2011;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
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

	setup();
	calibration = cases[0].data;
	calibration_size = 8;
	assert(sgold_audio_scale() == 0 && sent[0][0] == 0x29 && sent[0][1] == 0x1b7a && sent[0][2] == 0x2000);
}

static void test_failures(void) {
	setup();
	playing = true; /* what plays isn't cut */
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EBUSY && !mic_on && !resets && !commands);
	setup();
	pmic_ok = false;
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == -EIO && !mic_on && !irq_on && resets == 2);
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
}

static void test_frames(void) {
	uint16_t words[DSP_MIC_AMR_WORDS];
	uint32_t age;
	struct dsp_mic_stats st;

	setup();
	assert(dsp_mic_read_amr(words, &age, 10) == -EINVAL);
	assert(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER) == 0);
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

int main(void) {
	test_scale();
	test_chain();
	test_failures();
	test_frames();
	puts("PASS");
	return 0;
}
