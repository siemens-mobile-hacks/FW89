/* SPDX-License-Identifier: MIT */
/* An SGOLD DSP that stops answering (platform/dsp/hang.c, sgold_dsp.c) while the player (sgold_ima.c) or the
 * synth (sgold_midi.c) uses it, over a fake DSP: who notices, the restart, and what goes on after it. And its
 * clock, between layer 1's paging blocks (sgold_l1.c) and those two; a command without the clock fails. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <fw89_audio.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "dsp_internal.h"
#include "sgold_internal.h"
#include "stream.h"

const uint8_t FW89_AUDIO_STREAM[FW89_AUDIO_STREAM_SIZE], FW89_DSP_STREAMS[FW89_DSP_STREAMS_SIZE],
        FW89_AUDIO_ROUTE[FW89_AUDIO_ROUTE_SIZE];
_Alignas(2) const uint8_t FW89_AUDIO_MIDI_TABLE[FW89_AUDIO_MIDI_TABLE_SIZE],
        FW89_AUDIO_MIDI_WAVES[FW89_AUDIO_MIDI_WAVES_SIZE];

static struct {
	bool hung, booted, playing, irq, speaker, deaf; /* deaf: it runs, but asks for nothing */
	bool dies_booting;
	bool gated, idle, ignores_idle;
	bool frame; /* layer 1 wakes up while the next IDLE is under way */
	unsigned int stops, wakes;
	unsigned int slow_boot; /* commands it doesn't take after a boot */
	unsigned int resets, starts, commands, taken;
	uint16_t ram[2048], flags;
	uint64_t next;
	hal_irq_handler_t handler;
} dsp;
static enum dsp_restart_reason why_hung = DSP_RESTART_TIMEOUTS;
static struct fw89_board phone;
static uint64_t now;
static bool in_irq;
static char log_text[8192];
static unsigned int heard[3];

const struct fw89_board *fw89_board(void) { return &phone; }

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	const size_t n = strlen(log_text);
	va_list ap;

	(void)level;
	va_start(ap, fmt);
	vsnprintf(log_text + n, sizeof(log_text) - n - 1, fmt, ap);
	va_end(ap);
	strcat(log_text, "\n");
}

static bool said(const char *what) {
	const bool found = strstr(log_text, what);

	log_text[0] = 0;
	return found;
}

/* Every 20 ms it asks for sound, having taken the last (flags 9 and 10). */
static void pass(uint64_t us) {
	now += us;
	while (dsp.playing && !dsp.hung && !in_irq && now >= dsp.next) {
		dsp.next += 20000;
		dsp.taken += dsp.flags & 0x600 ? 1 : 0;
		dsp.flags &= (uint16_t)~0x600;
		if (dsp.irq && !dsp.deaf) {
			in_irq = true;
			dsp.handler(0, NULL);
			in_irq = false;
		}
	}
}

uint64_t hal_time_us(void) {
	pass(5);
	return now;
}
uint32_t hal_stm_us(void) { return (uint32_t)now; }
void hal_msleep(uint32_t ms) { pass(ms * 1000u); }
hal_irqstate_t hal_irq_save(void) { return 0; }
void hal_irq_restore(hal_irqstate_t state) { (void)state; }
void hal_mutex_init(hal_mutex_t *m) { (void)m; }
void hal_mutex_lock(hal_mutex_t *m) { (void)m; }
void hal_mutex_unlock(hal_mutex_t *m) { (void)m; }
static int *sem(hal_sem_t *s) { return (int *)(void *)s; }
void hal_sem_init(hal_sem_t *s, unsigned int value) { *sem(s) = (int)value; }
void hal_sem_destroy(hal_sem_t *s) { (void)s; }
void hal_sem_post(hal_sem_t *s) { ++*sem(s); }
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	for (; ms && !*sem(s); ms--)
		pass(1000);
	return *sem(s) ? (*sem(s))--, true : false;
}

void hal_dsp_clock(bool on) {
	assert(on == dsp.gated); /* switched only when it changes */
	assert(on || (!dsp.playing && !dsp.irq) || dsp.hung);
	dsp.gated = !on;
	dsp.stops += !on;
	dsp.wakes += on;
}
bool hal_dsp_active(void) {
	pass(5);
	return !dsp.gated && !dsp.idle;
}

static int boot(uint16_t *mask) {
	assert(!dsp.gated);
	dsp.idle = false;
	*mask = 0x0602;
	dsp.booted = false;
	dsp.playing = false;
	dsp.flags = 0;
	return 0;
}
int hal_dsp_start(uint16_t *mask) { return boot(mask); }
int hal_dsp_reset(uint16_t *mask) {
	dsp.resets++;
	assert(!dsp.irq); /* no request of the old sound while it boots */
	if (dsp.dies_booting)
		return -ETIMEDOUT;
	dsp.hung = false;
	return boot(mask);
}
int hal_dsp_boot_write(enum hal_dsp_boot type, uint16_t address, const uint16_t *words, size_t n) {
	(void)type, (void)address, (void)words, (void)n;
	return 0;
}
int hal_dsp_boot_branch(uint16_t address) {
	assert(address == 0x123);
	dsp.booted = true;
	return 0;
}
void hal_dsp_shared_fill(unsigned int word, uint16_t value, size_t n) {
	for (size_t i = 0; i < n; i++)
		dsp.ram[word + i] = value;
}
void hal_dsp_shared_write(unsigned int word, const uint16_t *src, size_t n) { memcpy(dsp.ram + word, src, n * 2); }
void hal_dsp_shared_set(unsigned int word, uint16_t value) { dsp.ram[word] = value; }
uint16_t hal_dsp_shared_get(unsigned int word) { return dsp.ram[word]; }
void hal_dsp_flags_set(uint16_t f) { dsp.flags |= f; }
void hal_dsp_flags_clear(uint16_t f) { dsp.flags &= (uint16_t)~f; }
uint16_t hal_dsp_flags(void) { return dsp.flags; }
int hal_dsp_irq_attach(unsigned int line, hal_irq_handler_t handler, void *arg) {
	(void)arg;
	assert(line == 1);
	dsp.handler = handler;
	return 0;
}
void hal_dsp_irq_enable(unsigned int line, bool on) { dsp.irq = line == 1 ? on : dsp.irq; }

void hal_dsp_signal(uint16_t pipe) {
	uint16_t *w = dsp.ram + (pipe == 1 ? 5 : pipe == 2 ? 0x21 : 0x3d);

	assert((pipe == 1 || pipe == 2 || pipe == 4) && !dsp.gated);
	if (dsp.hung || !dsp.booted)
		return;
	if (dsp.slow_boot) {
		dsp.slow_boot--;
		return;
	}
	dsp.commands++;
	assert(pipe == 1 || w[0] != DSP_CMD_IDLE);
	dsp.idle = w[0] == DSP_CMD_IDLE && !dsp.ignores_idle;
	if (dsp.idle && dsp.frame) {
		dsp.frame = false;
		dsp_l1_rest(false);
	}
	if (w[0] == DSP_CMD_WRITE_PROG)
		dsp.hung = true; /* only dsp_debug_hang() does here */
	if (pipe == 4 && w[0] == 0x25) {
		assert(w[10] == phone.mic_clock);
		dsp.playing = w[3] == 3;
		dsp.starts += dsp.playing;
		dsp.next = now + 3000;
	}
	if (w[0] == 0x33) { /* it takes a chunk of waves and asks for the next */
		dsp.ram[0x28d] = 0xffff;
		dsp.handler(0, NULL);
	}
	w[0] = (uint16_t)-w[0];
	dsp.flags &= (uint16_t)~pipe;
}

int sgold_audio_scale(void) { return 0; }
bool hal_s66_speaker(bool on) { return hal_s66_speaker_rate(on, false); }
bool hal_s66_speaker_rate(bool on, bool khz32) {
	(void)khz32;
	dsp.speaker = on;
	return true;
}
bool hal_sgold_has_speaker(void) { return true; }
unsigned int hal_sgold_speaker_steps(const uint8_t **gain) { return *gain = NULL, 0; }
bool hal_sgold_speaker_step(unsigned int step) { return step < 99; }
bool hal_sgold_key_click(void) { return true; }
void dsp_mic_get_stats(struct dsp_mic_stats *out) { memset(out, 0, sizeof(*out)); }

int dsp_stream_pick(const uint8_t *data, size_t size, uint16_t mask, size_t max_words,
        const uint8_t (*accepted)[SHA256_BYTES], size_t count, struct dsp_stream *s) {
	(void)accepted, (void)count, (void)max_words;
	assert(mask == 0x0602);
	*s = (struct dsp_stream){.size = size, .branch = 0x123};
	return data == FW89_AUDIO_STREAM ? 0 : -ENOENT;
}
int dsp_stream_walk(const struct dsp_stream *s, int (*fn)(const struct dsp_record *, void *), void *arg) {
	(void)s, (void)fn, (void)arg;
	return 0;
}

/* The headset's requests (test_sgold_headset.c). */
static bool headset;
uint16_t sgold_route_level[5] = {0x28, 0x4000, 0, 15, 4};
int sgold_headset_play(bool on, bool midi) {
	(void)midi;
	headset = on;
	return 0;
}
int sgold_headset_step(unsigned int step) { return step < 99 ? 0 : -EIO; }
void sgold_headset_rings(bool rings) { (void)rings; }

static void on_restart(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why) {
	(void)ctx;
	assert(why == why_hung);
	heard[event]++;
}

static int play(unsigned int packets) {
	uint16_t packet[96] = {0};
	int ret = 0;

	for (unsigned int i = 0; i < packets && ret == 0; i++) {
		pass(3000);
		ret = sgold_ima_write(packet);
	}
	return ret;
}

static void test_player(void) {
	struct sgold_ima_stats st;

	assert(play(50) == 0 && dsp.starts == 1);
	assert(dsp_debug_hang() == 0 || dsp.hung);
	const unsigned int taken = dsp.taken;
	const uint64_t at = now;
	/* The queue fills, nobody asks: the writer finds out, restarts it and goes on. */
	assert(play(30) == 0 && dsp.resets == 1 && dsp.starts == 2 && dsp.taken > taken + 10);
	assert(now - at < 1500000);
	assert(strstr(log_text, "dsp: hung (timeouts)") && strstr(log_text, "at the hang sound=1 midi=0") &&
	        strstr(log_text, "restarted after hang"));
	assert(said("the DSP was restarted: the player starts over"));
	assert(heard[DSP_EVENT_HUNG] == 1 && heard[DSP_EVENT_RESTARTED] == 1 && !heard[DSP_EVENT_DEAD]);
	/* audiod's counters go on, the silence among them. */
	sgold_ima_stats(&st);
	assert(st.requests > 40 && st.empty >= 4 && st.empty < 50);
	assert(sgold_ima_stop() == 0 && !dsp.playing && !dsp.speaker);
}

/* The same on the headset: its route is opened again, and the loudspeaker stays off. */
static void test_headset(void) {
	const unsigned int resets = dsp.resets;

	sgold_audio_output(AUDIO_HEADSET, false);
	assert(play(50) == 0 && headset && !dsp.speaker);
	assert(dsp_debug_hang() == 0 || dsp.hung);
	assert(play(30) == 0 && dsp.resets == resets + 1 && headset && !dsp.speaker);
	assert(sgold_ima_stop() == 0 && !headset);
	sgold_audio_output(AUDIO_SPEAKER, false);
	assert(play(20) == 0 && dsp.speaker && !headset && sgold_ima_stop() == 0);
}

/* It answers, but has stopped asking. */
static void test_deaf(void) {
	const unsigned int resets = dsp.resets;

	assert(play(100) == 0);
	dsp.deaf = true;
	const uint64_t at = now;
	unsigned int starts = dsp.starts;
	uint16_t packet[96] = {0};
	while (dsp.starts == starts && now - at < 3000000)
		if (sgold_ima_write(packet) < 0)
			break;
	assert(dsp.starts == starts + 1 && now - at >= 1000000 && dsp.resets == resets);
	assert(said("the DSP runs: the player starts over"));
	/* Again, without having played: the writer gives up. */
	starts = dsp.starts;
	assert(play(40) == -ETIMEDOUT && dsp.starts == starts);
	dsp.deaf = false;
	sgold_ima_stop();
}

/* Hung while nothing played: the start's own commands find out. */
static void test_start(void) {
	const unsigned int resets = dsp.resets;

	dsp.hung = true;
	assert(play(20) == 0 && dsp.resets == resets + 1);
	assert(sgold_ima_stop() == 0);

	/* The old command still in its pipe. */
	dsp.hung = true;
	hal_dsp_flags_set(SGOLD_PIPE_CONFIG);
	dsp.slow_boot = 3;
	assert(play(20) == 0 && dsp.resets == resets + 2 && !dsp.slow_boot);
	assert(sgold_ima_stop() == 0);
	assert(said("restarted after hang"));
}

static void test_midi(void) {
	static const uint16_t frame[DSP_MIDI_FRAME_WORDS];
	const unsigned int resets = dsp.resets;
	int ret = 0;

	assert(dsp_midi_start(AUDIO_SPEAKER, 1, frame) == 0);
	for (unsigned int i = 0; i < 20; i++)
		assert(dsp_midi_write(frame) == 0);
	dsp.hung = true;
	for (unsigned int i = 0; i < 20 && ret == 0; i++)
		ret = dsp_midi_write(frame);
	assert(ret == -ETIMEDOUT && dsp.resets == resets + 1);
	assert(dsp_midi_write(frame) == -EIO);
	/* The stop has nothing to wait for. */
	const uint64_t at = now;
	dsp_midi_stop();
	assert(now - at < 100000 && !dsp_midi_running());
	assert(dsp_midi_start(AUDIO_SPEAKER, 1, frame) == 0 && dsp_midi_write(frame) == 0 && dsp_midi_stop() == 0);
	log_text[0] = 0;
}

/* One command late isn't a hang. */
static void test_single(void) {
	const unsigned int resets = dsp.resets;

	assert(dsp_power_hold() == 0);
	dsp.slow_boot = 1;
	assert(sgold_audio_idle() == -ETIMEDOUT);
	hal_dsp_flags_clear(SGOLD_PIPE_CONFIG);
	assert(sgold_audio_idle() == 0 && dsp_check() == 0 && dsp.resets == resets);
	assert(!said("hung"));
	dsp_power_release();
}

/* The clock is on while somebody holds the DSP and off after the last. */
static void test_clock(void) {
	static const uint16_t frame[DSP_MIDI_FRAME_WORDS];
	unsigned int stops = dsp.stops;

	assert(dsp.gated && dsp.idle);
	assert(dsp_check() == 0 && dsp.gated && dsp.stops == ++stops);
	assert(dsp_init() == 0 && dsp.gated && dsp.stops == stops);
	assert(dsp_power_hold() == 0 && dsp_power_hold() == 0 && !dsp.gated);
	dsp_power_release();
	assert(!dsp.gated && dsp_check() == 0 && !dsp.gated);
	dsp_power_release();
	assert(dsp.gated && dsp.stops == ++stops);
	assert(play(20) == 0 && !dsp.gated && dsp_midi_start(AUDIO_SPEAKER, 1, frame) == -EBUSY);
	assert(sgold_ima_stop() == 0 && dsp.gated && dsp.stops == ++stops);
	assert(dsp_midi_start(AUDIO_SPEAKER, 1, frame) == 0 && !dsp.gated);
	assert(dsp_midi_stop() == 0 && dsp.gated && dsp.stops == ++stops && dsp.stops == dsp.wakes + 1);
	log_text[0] = 0;

	/* IDLE taken, but it runs on: its clock is cut, and that is all. */
	const unsigned int resets = dsp.resets;
	const uint64_t at = now;
	dsp.ignores_idle = true;
	assert(dsp_check() == 0 && dsp.gated && now - at < 2000 && said("cut while it ran"));
	dsp.ignores_idle = false;
	assert(play(20) == 0 && sgold_ima_stop() == 0 && dsp.resets == resets);

	/* Hung with nobody using it: the stop finds out, the next user restarts it. */
	why_hung = DSP_RESTART_IDLE;
	dsp_debug_hang();
	assert(dsp.gated && dsp.resets == resets && said("dsp: hung (IDLE)"));
	assert(play(20) == 0 && dsp.resets == resets + 1 && sgold_ima_stop() == 0 && dsp.gated);
	why_hung = DSP_RESTART_TIMEOUTS;
}

/* Layer 1 holds the DSP for good, but its clock stops between its blocks, as the stock's. */
static void test_layer1(void) {
	static const uint16_t block[7] = {0xffff};
	const enum dsp_pipe pipe = DSP_PIPE_RESERVED;
	unsigned int stops = dsp.stops;

	assert(dsp.gated && dsp_power_hold() == 0 && !dsp.gated && dsp_l1_alone());
	for (int i = 0; i < 3; i++) {
		assert(dsp_irq_send(pipe, 7, block, 7) == 0 && !dsp.gated);
		assert(!dsp_l1_rest(false));
		assert(dsp_irq_send(pipe, DSP_CMD_IDLE, NULL, 0) == 0 && !dsp.gated);
		dsp_l1_rest(true);
		assert(dsp_l1_rest(true) && dsp.gated && dsp.stops == ++stops);
	}
	/* A thread's command wakes it too. */
	assert(dsp_l1_command(pipe, 13, NULL, 0) == 0 && !dsp.gated);
	assert(dsp_l1_command(pipe, DSP_CMD_IDLE, NULL, 0) == 0);
	dsp_l1_rest(true);
	assert(dsp.gated && dsp.stops == ++stops);

	/* Its clock off without IDLE, as just after a boot: IDLE comes first all the same. */
	assert(dsp_l1_command(pipe, 13, NULL, 0) == 0);
	dsp.idle = true;
	const unsigned int commands = dsp.commands;
	dsp_l1_rest(true);
	assert(!dsp.gated && dsp.commands == commands);
	dsp_l1_rest(true);
	dsp_l1_rest(true);
	assert(dsp.gated && dsp.commands == commands + 1 && dsp.stops == ++stops);

	/* A sound between and over the blocks; the end that finds layer 1 resting stops the DSP. */
	assert(play(20) == 0 && !dsp.gated && !dsp_l1_alone());
	dsp_l1_rest(true);
	assert(!dsp.gated && dsp_irq_send(pipe, 7, block, 7) == 0);
	dsp_l1_rest(true);
	assert(!dsp.gated && sgold_ima_stop() == 0 && dsp.gated && dsp.stops == ++stops);
	/* The end that finds it awake leaves the DSP to it, and it sends the IDLE when it rests. */
	assert(play(20) == 0);
	dsp_l1_rest(false);
	assert(sgold_ima_stop() == 0 && !dsp.gated && !dsp.idle);
	for (int i = 0; i < 3; i++)
		dsp_l1_rest(true);
	assert(dsp.gated && dsp.stops == ++stops);
	/* It wakes up during the end's IDLE. */
	assert(play(20) == 0);
	dsp.frame = true;
	assert(sgold_ima_stop() == 0 && !dsp.frame && !dsp.gated && dsp.stops == stops);
	dsp_l1_rest(true);
	assert(dsp.gated && dsp.stops == ++stops);
	dsp_power_release();
	assert(dsp.gated && dsp.stops == stops);
	log_text[0] = 0;
}

/* It doesn't come back: everything fails at once from then on. */
static void test_dead(void) {
	dsp.hung = dsp.dies_booting = true;
	assert(play(20) < 0 && heard[DSP_EVENT_DEAD] == 1);
	assert(said("the DSP stays off"));
	const unsigned int resets = dsp.resets;
	const uint64_t at = now;
	assert(dsp_init() < 0 && sgold_audio_idle() == -EIO && dsp.resets == resets && now - at < 1000);
}

int main(void) {
	phone = (struct fw89_board){.speaker_limiters = 2, .speaker_level = 0x4000, .mic_clock = 0x0714};
	dsp_on_restart(on_restart, NULL);
	assert(dsp_init() == 0 && dsp_init() == 0 && !dsp.resets);
	log_text[0] = 0;
	test_player();
	test_deaf();
	test_start();
	test_midi();
	test_single();
	test_clock();
	test_layer1();
	test_headset();
	test_dead();
	puts("PASS");
	return 0;
}
