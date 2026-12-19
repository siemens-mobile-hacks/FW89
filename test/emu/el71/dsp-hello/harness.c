// SPDX-License-Identifier: MIT
/*
 * S0.3 DSP harness (doc/spikes/S0.3-dsp-toolchain.md). A bare-metal program in FW89's firmware
 * slot that boots the DSP with the stock startup stream run.py stores in the erased apps area,
 * adds FW89's own records, and checks:
 *   - which FW89 boot records survive the stock start code;
 *   - FW89 code loaded with WRITE_PROG answering FW89 commands (IDs 53, 54);
 *   - overlays replacing each other at run time;
 *   - the stock commands still working, and the stock PCM player playing a tone while FW89
 *     commands run in between its buffer refills.
 * TAP output on USART0. Built and run by test/emu/el71/dsp-hello/run.py.
 *
 * The bsp's test support, DSP boot helpers and EL71 audio driver are linked unchanged. The bsp
 * boots the DSP through dsp_user_rom_start(); this file provides it, so the bsp never sees its
 * own embedded copies of the stock streams.
 */
#include <pmb887x.h>
#include <gen/dsp.h>
#include <stopwatch.h>
#include <string.h>

#include "dsp/audio/board.h"
#include "dsp/audio/tone.h"
#include "dsp/dsp-container.h"
#include "dsp/dsp-hw.h"
#include "dsp/hle/user-rom.h"
#include "dsp/runtime.h"
#include "test.h"

#include "fw89-dsp-hello.h"
#include "fw89-dsp-overlay-negsum.h"
#include "fw89-dsp-overlay-xor.h"

/* run.py writes the stock stream behind this index in the erased apps area (flash map 5). */
#define STOCK_INDEX_ADDRESS      0xA0F80000u
#define STOCK_INDEX_MAGIC        0x53393846u /* "F89S" */
#define STOCK_ENTRY_SIZE         0x40u
#define STOCK_TYPE_DSP_STREAM    1u

#define CMD_READ_DSP           33
#define CMD_WRITE_PROG         34
#define CMD_READ_PROG          35
#define CMD_DSET_VOL           40
#define CMD_FW89_HELLO_SUM     53
#define CMD_FW89_HELLO_OVERLAY 54
#define CMD_FW89_UNROUTED      55

#define ACK(id)            ((uint16_t)-(id))
#define PIPE_PARAMETERS    27
#define STAGING            0x0300
#define STAGING_WORDS      0x0180
#define COMMAND_TIMEOUT_MS 50

#define PATTERN_START     0x1B40
#define PATTERN_END       0x1FC0
#define COEXIST_PERIOD_MS 15

void __real_test_watchdog_serve(void);

static const uint8_t *stock_stream;
static size_t stock_stream_size;
static uint16_t stock_mask;
static uint16_t stock_branch;

static struct dsp_user_rom stock_rom = {
        .name = "stock stream from the run's index",
        .accepts_i2s_swap = true,
        .supports_fc_notifications = true,
        .uses_stm_command_timeout = true,
};

static uint16_t boot_buffer[1024];

static struct {
	bool active;
	bool busy;
	stopwatch_t last;
	uint32_t sent;
	uint32_t failed;
	uint32_t value;
} coexist;

static uint32_t read_u32(uintptr_t address) {
	return *(const volatile uint32_t *)address;
}

static uint16_t read_u16(uintptr_t address) {
	return *(const volatile uint16_t *)address;
}

static bool find_stock_stream(void) {
	uint32_t region = STOCK_INDEX_ADDRESS;

	if (read_u32(region) != STOCK_INDEX_MAGIC) {
		printf("# no stock index at %08lX\n", region);
		return false;
	}
	uint16_t entries = read_u16(region + 6);
	for (uint16_t i = 0; i < entries; i++) {
		uintptr_t entry = region + 0x10 + i * STOCK_ENTRY_SIZE;
		if (read_u16(entry + 0x10) != STOCK_TYPE_DSP_STREAM)
			continue;
		stock_mask = read_u16(entry + 0x12);
		stock_stream = (const uint8_t *)(region + read_u32(entry + 0x14));
		stock_stream_size = read_u32(entry + 0x18);
		printf("# stock DSP stream: mask %04X, %lu bytes at %08lX, copied from %08lX\n", stock_mask,
		        (uint32_t)stock_stream_size, (uint32_t)(uintptr_t)stock_stream,
		        read_u32(entry + 0x1C));
		break;
	}
	if (stock_stream == NULL)
		return false;

	dsp_container_reader_t reader = dsp_container_reader_init(stock_stream, stock_stream_size);
	dsp_container_record_t record;
	while (dsp_container_next(&reader, &record)) {
		if (record.command == DSP_CONTAINER_BRANCH) {
			stock_branch = record.destination;
			stock_rom.mask_id = stock_mask;
			return true;
		}
	}
	return false;
}

/* Words of PLOAD/DLOAD records followed by a BRANCH, as dsp_hw_load_image() expects. */
static size_t boot_append(
        size_t at, uint16_t kind, uint16_t address, const uint16_t *words, size_t count) {
	if (at + 3 + count + 2 > ARRAY_SIZE(boot_buffer))
		return SIZE_MAX;
	boot_buffer[at++] = kind;
	boot_buffer[at++] = address;
	boot_buffer[at++] = (uint16_t)count;
	memcpy(&boot_buffer[at], words, count * sizeof(*words));
	return at + count;
}

/* XRAM probes sent as DLOAD records before the BRANCH: 4 words every 0x100 words. */
#define PROBE_WORDS 4
#define PROBE_COUNT 120
static uint16_t probe_address(size_t index) {
	return (uint16_t)(0x0080 + index * 0x100);
}

static void probe_words(size_t index, uint16_t *words) {
	uint16_t address = probe_address(index);
	words[0] = 0xF089;
	words[1] = address;
	words[2] = (uint16_t)~address;
	words[3] = 0x5AA5;
}

static bool probe_allowed(uint16_t address) {
	static const uint16_t KEEP_OUT[][2] = {
	        {0x4CAD, 0x4DED}, /* stock PCM buffer (dsp-memory-map.md fact 16) */
	        {0x7700, 0x8000}, /* mask ROM state, stack and stream data (facts 3, 11) */
	};
	for (size_t i = 0; i < ARRAY_SIZE(KEEP_OUT); i++)
		if (address + PROBE_WORDS > KEEP_OUT[i][0] && address < KEEP_OUT[i][1])
			return false;

	dsp_container_reader_t reader = dsp_container_reader_init(stock_stream, stock_stream_size);
	dsp_container_record_t record;
	while (dsp_container_next(&reader, &record)) {
		if (record.command == DSP_CONTAINER_DLOAD && address + PROBE_WORDS > record.destination &&
		        address < record.destination + record.words)
			return false;
	}
	return true;
}

static bool load_fw89_boot_records(void) {
	size_t at = 0;
	uint16_t words[PROBE_WORDS];

	/* All of hello's records, code included, to see what the stock start code leaves. */
	for (size_t i = 0; i < FW89_DSP_HELLO_RECORDS && at != SIZE_MAX; i++) {
		const struct fw89_dsp_record *r = &fw89_dsp_hello_records[i];
		at = boot_append(at, r->kind, r->address, r->data, r->words);
	}
	for (size_t i = 0; i < PROBE_COUNT && at != SIZE_MAX; i++) {
		if (!probe_allowed(probe_address(i)))
			continue;
		probe_words(i, words);
		at = boot_append(at, DSP_CONTAINER_DLOAD, probe_address(i), words, PROBE_WORDS);
	}
	if (at == SIZE_MAX)
		return false;
	boot_buffer[at++] = DSP_CONTAINER_BRANCH;
	boot_buffer[at++] = stock_branch;
	return dsp_hw_load_image((const uint8_t *)boot_buffer, at * sizeof(*boot_buffer));
}

/* Replaces the bsp's version, which would load its own embedded stream. */
bool dsp_user_rom_start(const struct dsp_user_rom **selected_rom) {
	if (!dsp_hw_reset())
		return false;
	if (dsp_hw_shared_memory[0] != stock_mask) {
		printf("# DSP mask %04X, stock stream is for %04X\n", dsp_hw_shared_memory[0], stock_mask);
		return false;
	}
	for (size_t i = 0; i < TEAK_SHARED_RAM_SIZE / sizeof(*dsp_hw_shared_memory); i++)
		dsp_hw_shared_memory[i] = 0;
	DSP_COM_CLEAR = UINT16_MAX;
	if (!dsp_hw_load_image(stock_stream, stock_stream_size))
		return false;
	if (!load_fw89_boot_records())
		return false;
	if (!dsp_hw_branch(stock_branch))
		return false;
	if (selected_rom != NULL)
		*selected_rom = &stock_rom;
	return true;
}

/* One runtime command; returns the ack word (pipe[0] afterwards), or 0xDEAD on a timeout. */
static uint16_t command(size_t pipe_index, uint16_t id, const uint16_t *parameters, size_t count,
        uint16_t *reply, size_t reply_words) {
	volatile uint16_t *pipe = dsp_runtime_pipe_get(pipe_index);
	uint16_t flag = BIT(pipe_index);

	pipe[0] = id;
	for (size_t i = 0; i < count && i < PIPE_PARAMETERS; i++)
		pipe[1 + i] = parameters[i];
	DSP_COM_SET = flag;
	SCU_DSP_INT = flag;
	SCU_DSP_INT = 0;

	stopwatch_t start = stopwatch_get();
	while ((DSP_COM_STATUS & flag) != 0) {
		if (stopwatch_elapsed_ms(start) >= COMMAND_TIMEOUT_MS)
			return 0xDEAD;
		__real_test_watchdog_serve();
	}
	for (size_t i = 0; i < reply_words; i++)
		reply[i] = pipe[1 + i];
	return pipe[0];
}

static bool read_prog(uint16_t address, uint16_t *words, size_t count) {
	uint16_t parameters[] = {address, STAGING, (uint16_t)count};

	if (count > STAGING_WORDS ||
	        command(0, CMD_READ_PROG, parameters, 3, NULL, 0) != ACK(CMD_READ_PROG))
		return false;
	for (size_t i = 0; i < count; i++)
		words[i] = dsp_hw_shared_memory[STAGING + i];
	return true;
}

static bool read_data(uint16_t address, uint16_t *words, size_t count) {
	uint16_t parameters[] = {address, STAGING, (uint16_t)count};

	if (count > STAGING_WORDS ||
	        command(0, CMD_READ_DSP, parameters, 3, NULL, 0) != ACK(CMD_READ_DSP))
		return false;
	for (size_t i = 0; i < count; i++)
		words[i] = dsp_hw_shared_memory[STAGING + i];
	return true;
}

static bool write_prog(uint16_t address, const uint16_t *words, size_t count) {
	for (size_t done = 0; done < count;) {
		size_t chunk = count - done < STAGING_WORDS ? count - done : STAGING_WORDS;
		uint16_t parameters[] = {STAGING, (uint16_t)(address + done), (uint16_t)chunk};

		for (size_t i = 0; i < chunk; i++)
			dsp_hw_shared_memory[STAGING + i] = words[done + i];
		if (command(0, CMD_WRITE_PROG, parameters, 3, NULL, 0) != ACK(CMD_WRITE_PROG))
			return false;
		done += chunk;
	}
	return true;
}

static bool prog_equals(uint16_t address, const uint16_t *words, size_t count) {
	uint16_t actual[STAGING_WORDS];

	for (size_t done = 0; done < count; done += STAGING_WORDS) {
		size_t chunk = count - done < STAGING_WORDS ? count - done : STAGING_WORDS;
		if (!read_prog((uint16_t)(address + done), actual, chunk))
			return false;
		if (memcmp(actual, words + done, chunk * sizeof(*words)) != 0)
			return false;
	}
	return true;
}

/* WRITE_PROG every record; code first, routes last, so no route points at missing code. */
static bool load_runtime(const struct fw89_dsp_record *records, size_t count) {
	for (int routes = 0; routes < 2; routes++) {
		for (size_t i = 0; i < count; i++) {
			const struct fw89_dsp_record *r = &records[i];
			if (r->kind != DSP_CONTAINER_PLOAD || r->route != (routes == 1))
				continue;
			if (!write_prog(r->address, r->data, r->words) ||
			        !prog_equals(r->address, r->data, r->words))
				return false;
		}
	}
	return true;
}

static bool hello_sum(size_t pipe_index, const uint16_t *values, size_t count, uint32_t *sum) {
	uint16_t parameters[PIPE_PARAMETERS];
	uint16_t reply[2];

	parameters[0] = (uint16_t)count;
	memcpy(&parameters[1], values, count * sizeof(*values));
	if (command(pipe_index, CMD_FW89_HELLO_SUM, parameters, count + 1, reply, 2) !=
	        ACK(CMD_FW89_HELLO_SUM))
		return false;
	*sum = reply[0] | (uint32_t)reply[1] << 16;
	return true;
}

static uint32_t expected_sum(const uint16_t *values, size_t count) {
	uint32_t sum = 0;

	for (size_t i = 0; i < count; i++)
		sum += values[i];
	return sum;
}

/* Reads the XRAM probes back and lists them; returns how many still hold their pattern. */
static unsigned int probes_kept(const char *when) {
	unsigned int kept = 0, changed = 0, skipped = 0;

	for (size_t i = 0; i < PROBE_COUNT; i++) {
		uint16_t address = probe_address(i);
		uint16_t want[PROBE_WORDS], got[PROBE_WORDS];

		if (!probe_allowed(address)) {
			skipped++;
			continue;
		}
		probe_words(i, want);
		if (!read_data(address, got, PROBE_WORDS)) {
			printf("# READ_DSP of the probe at D:%04X failed\n", address);
			return 0;
		}
		bool same = memcmp(want, got, sizeof(want)) == 0;
		same ? kept++ : changed++;
		printf("# DLOAD probe %s D:%04X %s: %04X %04X %04X %04X\n", when, address,
		        same ? "kept" : "CHANGED", got[0], got[1], got[2], got[3]);
	}
	printf("# DLOAD probes %s: %u kept, %u changed, %u not sent\n", when, kept, changed, skipped);
	return kept;
}

static void test_boot_records(void) {
	const struct fw89_dsp_record *route = NULL;
	const struct fw89_dsp_record *code = NULL;
	uint16_t words[STAGING_WORDS];

	test_category("FW89 boot records after the stock start code");
	for (size_t i = 0; i < FW89_DSP_HELLO_RECORDS; i++) {
		if (fw89_dsp_hello_records[i].route)
			route = &fw89_dsp_hello_records[i];
		else if (fw89_dsp_hello_records[i].kind == DSP_CONTAINER_PLOAD)
			code = &fw89_dsp_hello_records[i];
	}
	test_check("a route PLOADed before the BRANCH survives (ID 53 trampoline)",
	        route != NULL && prog_equals(route->address, route->data, route->words));

	bool cleared = code != NULL && read_prog(code->address, words, code->words);
	for (size_t i = 0; cleared && i < code->words; i++)
		cleared = words[i] == 0;
	test_check("code PLOADed into free P-RAM before the BRANCH is cleared by the stock start code",
	        cleared);

	test_check("DLOAD records before the BRANCH reach XRAM (at least one probe kept)",
	        probes_kept("after boot") > 0);
}

static void test_write_prog(void) {
	static const uint16_t THREE[] = {0x1111, 0x2222, 0x3333};
	uint16_t many[26];
	uint32_t sum = 0;

	test_category("FW89 code loaded with WRITE_PROG after the BRANCH");
	test_check("WRITE_PROG loads hello and READ_PROG reads it back",
	        load_runtime(fw89_dsp_hello_records, FW89_DSP_HELLO_RECORDS));

	test_check("ID 53 HELLO_SUM of 3 values on pipe 0",
	        hello_sum(0, THREE, 3, &sum) && sum == expected_sum(THREE, 3));
	for (size_t i = 0; i < ARRAY_SIZE(many); i++)
		many[i] = (uint16_t)(0xFFFF - i * 0x0101);
	test_check("ID 53 HELLO_SUM of 26 values carries into the high word",
	        hello_sum(1, many, 26, &sum) && sum == expected_sum(many, 26));
	printf("# HELLO_SUM(26 values) = %08lX\n", sum);
	test_check("ID 53 HELLO_SUM of no values on pipe 2", hello_sum(2, NULL, 0, &sum) && sum == 0);

	uint16_t too_many[PIPE_PARAMETERS] = {27};
	test_eq_u32("ID 53 rejects 27 values (ack 0)", 0,
	        command(0, CMD_FW89_HELLO_SUM, too_many, PIPE_PARAMETERS, NULL, 0));
	test_eq_u32("unrouted FW89 ID 55 is rejected by the stock route", 0,
	        command(0, CMD_FW89_UNROUTED, NULL, 0, NULL, 0));
}

static void test_overlays(void) {
	static const uint16_t XOR_VALUES[] = {3, 0x00FF, 0x0F0F, 0x3333};
	static const uint16_t NEG_VALUES[] = {2, 0x0001, 0x0002};
	uint16_t reply[2] = {0};

	test_category("Overlays loaded with WRITE_PROG at run time");
	test_check("WRITE_PROG loads overlay A and routes ID 54 at run time",
	        load_runtime(fw89_dsp_overlay_xor_records, FW89_DSP_OVERLAY_XOR_RECORDS));
	test_eq_u32("ID 54 runs overlay A (ack)", ACK(CMD_FW89_HELLO_OVERLAY),
	        command(0, CMD_FW89_HELLO_OVERLAY, XOR_VALUES, 4, reply, 2));
	test_eq_u32("overlay A: XOR of the values", 0x00FF ^ 0x0F0F ^ 0x3333, reply[0]);
	test_eq_u32("overlay A: variant marker", 0x00A1, reply[1]);

	test_check("WRITE_PROG replaces overlay A with overlay B",
	        load_runtime(fw89_dsp_overlay_negsum_records, FW89_DSP_OVERLAY_NEGSUM_RECORDS));
	test_eq_u32("ID 54 runs overlay B (ack)", ACK(CMD_FW89_HELLO_OVERLAY),
	        command(0, CMD_FW89_HELLO_OVERLAY, NEG_VALUES, 3, reply, 2));
	test_eq_u32("overlay B: negated sum", (uint16_t)-3, reply[0]);
	test_eq_u32("overlay B: variant marker", 0x00B2, reply[1]);
}

static uint16_t pattern_word(uint16_t address) {
	return (uint16_t)(address * 0x9E37u ^ 0xF089u);
}

static bool pattern_write(void) {
	static uint16_t words[PATTERN_END - PATTERN_START];

	for (size_t i = 0; i < ARRAY_SIZE(words); i++)
		words[i] = pattern_word(PATTERN_START + i);
	return write_prog(PATTERN_START, words, ARRAY_SIZE(words)) &&
	       prog_equals(PATTERN_START, words, ARRAY_SIZE(words));
}

static unsigned int pattern_changed(void) {
	uint16_t words[STAGING_WORDS];
	unsigned int changed = 0;

	for (uint16_t address = PATTERN_START; address < PATTERN_END; address += STAGING_WORDS) {
		size_t chunk =
		        PATTERN_END - address < STAGING_WORDS ? PATTERN_END - address : STAGING_WORDS;
		if (!read_prog(address, words, chunk))
			return UINT32_MAX;
		for (size_t i = 0; i < chunk; i++)
			changed += words[i] != pattern_word(address + i);
	}
	return changed;
}

static void test_stock_commands(void) {
	static const uint16_t VOLUME[] = {0x4000, 0x0000, 0x0010, 0x000A};
	static const uint16_t VALUES[] = {0x7FFF, 0x8001};
	uint32_t sum = 0;

	test_category("Stock commands next to FW89 code");
	test_check("free P-RAM above FW89's code filled with a pattern (P:1B40-1FBF)", pattern_write());
	test_eq_u32("stock DSET_VOL (40) is acknowledged", ACK(CMD_DSET_VOL),
	        command(1, CMD_DSET_VOL, VOLUME, ARRAY_SIZE(VOLUME), NULL, 0));
	test_check("FW89 HELLO_SUM still answers after DSET_VOL",
	        hello_sum(0, VALUES, 2, &sum) && sum == 0x10000);
}

void __wrap_test_watchdog_serve(void) {
	__real_test_watchdog_serve();
	if (!coexist.active || coexist.busy || stopwatch_elapsed_ms(coexist.last) < COEXIST_PERIOD_MS)
		return;

	uint16_t values[] = {(uint16_t)coexist.value, 0x1000};
	uint32_t sum = 0;

	coexist.busy = true;
	coexist.last = stopwatch_get();
	coexist.sent++;
	if (!hello_sum(0, values, 2, &sum) || sum != (uint32_t)values[0] + 0x1000)
		coexist.failed++;
	coexist.value += 0x0123;
	coexist.busy = false;
}

static void test_pcm_coexistence(void) {
	static const struct audio_tone TONE = {PCM_WAVEFORM_TRIANGLE, 440, 3000};
	static const uint16_t VOLUME[] = {0x4000, 0x0000, 0x0010, 0x000A};
	uint32_t sum = 0;

	test_category("Stock PCM playback with FW89 commands between buffer refills");
	if (!test_check("board audio clocks", audio_board_configure_clocks()))
		return;
	if (!test_check("stock I2S output configured", audio_output_configure(AUDIO_OUTPUT_I2S)))
		return;

	memset(&coexist, 0, sizeof(coexist));
	coexist.last = stopwatch_get();
	coexist.active = true;
	test_check("stock PCM player plays a 440 Hz tone", audio_tone_play(AUDIO_OUTPUT_I2S, &TONE));
	coexist.active = false;
	printf("# FW89 HELLO_SUM during playback: %lu sent, %lu failed\n", coexist.sent,
	        coexist.failed);
	test_check("FW89 commands answered during playback", coexist.sent > 50 && coexist.failed == 0);
	test_check("stock audio stop", audio_output_stop(AUDIO_OUTPUT_I2S));

	test_eq_u32("stock DSET_VOL (40) still acknowledged after playback", ACK(CMD_DSET_VOL),
	        command(1, CMD_DSET_VOL, VOLUME, ARRAY_SIZE(VOLUME), NULL, 0));
	test_check("FW89 HELLO_SUM still answers after playback",
	        hello_sum(2, VOLUME, 4, &sum) && sum == expected_sum(VOLUME, 4));
	unsigned int changed = pattern_changed();
	printf("# P:1B40-1FBF pattern words changed by stock activity: %u\n", changed);
	test_eq_u32("free P-RAM pattern untouched by the stock code during boot commands, volume "
	            "and PCM playback",
	        0, changed);
	test_check("XRAM probes read back after playback", probes_kept("after playback") > 0);
}

int main(void) {
	test_start("FW89 S0.3 DSP toolchain harness");
	DSP_CLC = 1 << MOD_CLC_RMC_SHIFT;

	test_category("Stock stream from the run's index");
	if (!test_check("stock index holds the DSP stream", find_stock_stream()))
		return test_finish();

	test_category("Boot: stock records, FW89 boot records, BRANCH");
	const struct dsp_user_rom *rom = NULL;
	if (!test_check("DSP starts with the stock stream and FW89's records", dsp_runtime_start(&rom)))
		return test_finish();

	test_boot_records();
	test_write_prog();
	test_overlays();
	test_stock_commands();
	test_pcm_coexistence();
	return test_finish();
}
