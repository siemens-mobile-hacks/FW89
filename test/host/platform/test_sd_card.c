/* SPDX-License-Identifier: MIT */
/*
 * platform/sd against the scripted cards of fake_card.c: identification of SD, SDHC and MMC cards
 * (RS-MMC 3.x, 2 GB byte mode, MMC 4.x sector mode with EXT_CSD), the stock's MMC sequence and
 * limits (doc/hw/mmci.md facts 21-27: RCA 1, 200 kHz identification, at most 12 MHz, no CMD6),
 * refusals (wrong voltage, a card that never gets ready, no card), and reads and writes with byte
 * and sector addresses.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <hal/os.h>
#include <platform/sd.h>

#include "../lib/check.h"
#include "fake_card.h"

#define V_27_36  0x00FF8000u /* 2.7-3.6 V */
#define V_18     0x00000080u /* 1.65-1.95 V only */
#define MAX_DATA 12000000u   /* the stock's data clock, MCLK / 2 */
#define FAST_HZ  24000000u   /* MCLK with BYPASS */

static const struct fc_spec SD1 = {
        .kind = FC_SD1, .voltage = V_27_36, .blocks = 262144, .busy = 3, .tran_speed = 0x32};
static const struct fc_spec SDHC = {.kind = FC_SDHC,
        .voltage = V_27_36,
        .sector = true,
        .blocks = 15523840,
        .busy = 3,
        .structure = 1,
        .tran_speed = 0x32};
/* A 512 MB RS-MMC (MMC 3.x): CSD 1.2, 20 MHz. */
static const struct fc_spec RSMMC = {.kind = FC_MMC,
        .voltage = V_27_36,
        .blocks = 1048576,
        .busy = 12,
        .structure = 2,
        .spec_vers = 3,
        .tran_speed = 0x2A,
        .read_bl_len = 9};
/* A 2 GB MMCmobile in byte mode: 1024-byte READ_BL_LEN, 26 MHz. */
static const struct fc_spec MMC2G = {.kind = FC_MMC,
        .voltage = V_27_36 | V_18,
        .blocks = 4194304,
        .busy = 2,
        .structure = 2,
        .spec_vers = 4,
        .tran_speed = 0x32,
        .read_bl_len = 10};
/* An 8 GB MMCplus in sector mode, capacity only in EXT_CSD. */
static const struct fc_spec MMC8G = {.kind = FC_MMC,
        .voltage = V_27_36,
        .sector = true,
        .blocks = 15269888,
        .busy = 5,
        .structure = 3,
        .spec_vers = 4,
        .tran_speed = 0x32};

static uint8_t buf[32 * 512];
static uint8_t want[512];

/* The commands an identification sent, in order, as "CMD0 CMD8 ..." (ACMDs as "A41"). */
static void sequence(char *out, size_t size) {
	size_t n = 0;

	out[0] = 0;
	for (unsigned int i = 0; i < fc.n_log && n + 8 < size; i++)
		n += (size_t)snprintf(out + n, size - n, "%s%s%u", i ? " " : "",
		        fc.log[i].app ? "A" : "CMD", fc.log[i].index);
}

/* Reads blocks one at a time and as one multiple-block run and compares with the card. */
static void check_reads(uint32_t lba, uint32_t count) {
	CHECK_INT(sd_read(lba, buf, count), 0);
	for (uint32_t i = 0; i < count; i++) {
		fc_block(lba + i, want);
		CHECK(memcmp(buf + 512 * i, want, 512) == 0);
	}
	/* unaligned buffer: the bounce path */
	CHECK_INT(sd_read(lba, buf + 1, 1), 0);
	fc_block(lba, want);
	CHECK(memcmp(buf + 1, want, 512) == 0);
}

static void check_write(uint32_t lba, uint32_t count) {
	for (uint32_t i = 0; i < count * 512; i++)
		buf[i] = (uint8_t)(i * 7 + lba);
	CHECK_INT(sd_write(lba, buf, count), 0);
	for (uint32_t i = 0; i < count; i++) {
		fc_block(lba + i, want);
		CHECK(memcmp(buf + 512 * i, want, 512) == 0);
	}
}

static void probe_ok(const struct fc_spec *spec, struct sd_info *info) {
	fc_insert(spec);
	CHECK_INT(sd_probe(), 0);
	sd_get_info(info);
	CHECK(info->present);
	CHECK_INT(fc.violations, 0);
	CHECK(fc.max_id_clock <= 400000u);
	CHECK_INT(fc.max_id_clock, 200000);
	CHECK_INT(fc_count(6, false), 0);
}

static void test_usb_card_change(void) {
	struct sd_info info;
	probe_ok(&SD1, &info);
	sd_usb_clock(true);
	probe_ok(&SDHC, &info);
	CHECK_INT(info.clock_hz, MAX_DATA);
	sd_usb_clock(false);
	sd_get_info(&info);
	CHECK_INT(info.clock_hz, MAX_DATA);
	check_reads(1000, 1);
}

static void test_sd(void) {
	struct sd_info info;
	char seq[256];

	probe_ok(&SD1, &info);
	CHECK(!info.mmc);
	CHECK(!info.high_capacity);
	CHECK_STR(sd_type_name(&info), "sdsc");
	CHECK_INT(info.csd.blocks, SD1.blocks);
	CHECK_INT(info.clock_hz, FAST_HZ);
	sd_usb_clock(true);
	sd_get_info(&info);
	CHECK_INT(info.clock_hz, MAX_DATA);
	sd_usb_clock(false);
	sd_get_info(&info);
	CHECK_INT(info.clock_hz, FAST_HZ);
	CHECK_INT(fc_count(1, false), 0);
	CHECK_INT(fc_arg(16, false), 512);
	sequence(seq, sizeof(seq));
	CHECK_STR(seq, "CMD0 CMD8 CMD55 A41 CMD55 A41 CMD55 A41 CMD55 A41 CMD2 CMD3 CMD9 CMD7 "
	               "CMD16 CMD17 CMD17");
	CHECK_INT(fc.log[fc.n_log - 2].clock_hz, MAX_DATA);
	CHECK_INT(fc.log[fc.n_log - 1].clock_hz, FAST_HZ);
	CHECK_INT(fc.log[fc.n_log - 2].arg, 0);
	CHECK_INT(fc.log[fc.n_log - 1].arg, 0);
	fc_clear_log();
	check_reads(1000, 20);
	check_write(77, 3);
	CHECK_INT(fc.violations, 0);
	CHECK_INT(fc.max_data_clock, FAST_HZ);

	probe_ok(&SDHC, &info);
	CHECK_INT(info.clock_hz, FAST_HZ);
	CHECK(!info.mmc);
	CHECK(info.high_capacity);
	CHECK_STR(sd_type_name(&info), "sdhc");
	CHECK_INT(info.csd.blocks, SDHC.blocks);
	CHECK_INT(fc_count(16, false), 0);
	fc_clear_log();
	check_reads(SDHC.blocks - 32, 32);
	CHECK_INT(fc.log[0].arg, SDHC.blocks - 32); /* block address */
	CHECK_INT(fc_count(18, false), 1);
	CHECK_INT(fc_arg(17, false), SDHC.blocks - 1);
	check_write(SDHC.blocks - 32, 32);
	CHECK_INT(fc_count(25, false), 1);
	CHECK_INT(fc_arg(24, false), SDHC.blocks - 1);
	CHECK_INT(sd_read(SDHC.blocks - 1, buf, 2), -ERANGE);
	CHECK_INT(fc.violations, 0);
}

/* OUT_OF_RANGE in the CMD12 answer doesn't count after a CMD18 up to the last block, and only
 * there; another error beside it does. */
static void test_last_block(struct fc_spec spec) {
	struct sd_info info;
	uint32_t hz;

	spec.stop_out_of_range = true;
	probe_ok(&spec, &info);
	hz = info.clock_hz;
	fc_clear_log();
	check_reads(spec.blocks - 8, 8);
	CHECK_INT(fc_count(18, false), 1);
	sd_get_info(&info);
	CHECK_INT(info.clock_hz, hz);
	CHECK_INT(fc.violations, 0);

	fc.spec.stop_errors = 1u << 19;
	CHECK_INT(sd_read(spec.blocks - 8, buf, 8), -EIO);
	fc.spec.stop_errors = 1u << 31;
	CHECK_INT(sd_read(spec.blocks - 9, buf, 8), -ERANGE);
	CHECK_INT(sd_write(spec.blocks - 8, buf, 8), -ERANGE);
	fc.spec.stop_errors = 0;
	check_reads(spec.blocks - 9, 8);
	CHECK_INT(fc.violations, 0);
}

static void test_sd_clock(void) {
	struct sd_info info;
	struct fc_spec slow = SDHC;
	slow.tran_speed = 0x2A; /* 20 MHz */
	probe_ok(&slow, &info);
	CHECK_INT(info.clock_hz, MAX_DATA);
	CHECK_INT(fc_count(17, false), 0);

	struct fc_spec unstable = SDHC;
	unstable.corrupt_fast_read = true;
	probe_ok(&unstable, &info);
	CHECK_INT(fc.max_data_clock, FAST_HZ);
	CHECK_INT(info.clock_hz, MAX_DATA);
	fc_clear_log();
	check_write(5, 2);
	check_reads(5, 2);
	CHECK_INT(fc.max_data_clock, MAX_DATA);

	unstable.corrupt_fast_read = false;
	unstable.fail_fast_read = true;
	probe_ok(&unstable, &info);
	CHECK_INT(fc_count(17, false), 3); /* reference, failed read, retry */
	CHECK_INT(info.clock_hz, MAX_DATA);

	probe_ok(&SDHC, &info);
	CHECK_INT(info.clock_hz, FAST_HZ);
	fc.spec.fail_fast_read = true;
	fc_clear_log();
	check_reads(11, 2);
	CHECK_INT(fc_count(18, false), 2);
	CHECK_INT(fc.violations, 0);
	sd_get_info(&info);
	CHECK_INT(info.clock_hz, MAX_DATA);
}

/* What every MMC identification must look like: the stock's sequence (fact 22) with FW89's two
 * additions, CMD8 before CMD55 (the SD 2.0 probe) and the sector-mode bit in CMD1. */
static void check_mmc_identification(const struct fc_spec *spec) {
	char seq[512], want_seq[512];
	size_t n;

	sequence(seq, sizeof(seq));
	n = (size_t)snprintf(want_seq, sizeof(want_seq), "CMD0 CMD8 CMD55 CMD0 CMD1");
	for (unsigned int i = 0; i <= spec->busy; i++)
		n += (size_t)snprintf(want_seq + n, sizeof(want_seq) - n, " CMD1");
	snprintf(want_seq + n, sizeof(want_seq) - n, " CMD2 CMD3 CMD9 CMD7 %s",
	        spec->sector ? "CMD8" : "CMD16");
	CHECK_STR(seq, want_seq);
	CHECK_INT(fc.log[4].arg, 0);          /* CMD1 inquiry, as the stock */
	CHECK_INT(fc.log[5].arg, 0x40030000); /* the stock's window + sector mode */
	CHECK_INT(fc_arg(3, false), 0x00010000);
	CHECK_INT(fc_arg(9, false), 0x00010000);
	CHECK_INT(fc_arg(7, false), 0x00010000);
	for (unsigned int i = 0; i < fc.n_log; i++)
		CHECK_INT(fc.log[i].clock_hz, i < fc.n_log - 1 ? 200000u : MAX_DATA);
}

static void test_rsmmc(void) {
	struct sd_info info;

	probe_ok(&RSMMC, &info);
	check_mmc_identification(&RSMMC);
	CHECK(info.mmc);
	CHECK(!info.high_capacity);
	CHECK_STR(sd_type_name(&info), "mmc");
	CHECK_INT(info.rca, 1);
	CHECK_INT(info.csd.blocks, RSMMC.blocks);
	CHECK_INT(info.csd.spec_vers, 3);
	CHECK_INT(info.csd.tran_speed, 20000000);
	CHECK_INT(info.clock_hz, MAX_DATA);
	CHECK_INT(info.cid.mid, 0x15);
	CHECK_STR(info.cid.oid, "01");
	CHECK_STR(info.cid.pnm, "RSMMC1");
	CHECK_INT(info.cid.year, 2006);
	CHECK(!info.csd.write_protected);

	fc_clear_log();
	check_reads(0, 1);
	CHECK_INT(fc.log[0].index, 17);
	check_reads(RSMMC.blocks - 32, 32);
	CHECK_INT(fc_count(18, false), 1);
	CHECK_INT(fc_count(12, false), 1);
	CHECK_INT(fc_arg(18, false), (RSMMC.blocks - 32) * 512u); /* byte address */
	check_write(4096, 1);
	check_write(5000, 17);
	CHECK_INT(sd_read(RSMMC.blocks, buf, 1), -ERANGE);
	CHECK_INT(fc.violations, 0);
	CHECK_INT(fc.max_data_clock, MAX_DATA);

	CHECK(sd_alive());
	struct sd_info again;
	CHECK_INT(sd_probe(), 0);
	sd_get_info(&again);
	CHECK_INT(again.generation, info.generation + 1);
}

static void test_mmc_2g(void) {
	struct sd_info info;

	probe_ok(&MMC2G, &info);
	check_mmc_identification(&MMC2G);
	CHECK_STR(sd_type_name(&info), "mmc");
	CHECK_INT(info.csd.blocks, 4194304);
	CHECK_INT(info.csd.tran_speed, 26000000); /* MMC multiplier 2.6, not SD's 2.5 */
	CHECK_INT(fc_arg(16, false), 512);
	fc_clear_log();
	check_reads(4194304 - 16, 16);
	CHECK_INT(fc.log[0].arg, (4194304u - 16u) * 512u);
	check_write(4194304 - 1, 1);
	CHECK_INT(fc.violations, 0);
}

static void test_mmc_sector(void) {
	struct sd_info info;

	probe_ok(&MMC8G, &info);
	check_mmc_identification(&MMC8G);
	CHECK(info.mmc);
	CHECK(info.high_capacity);
	CHECK_STR(sd_type_name(&info), "mmchc");
	CHECK_INT(info.csd.blocks, MMC8G.blocks);
	CHECK_INT(info.ocr & 0x60000000u, 0x40000000u);
	CHECK_INT(fc_count(16, false), 0);
	fc_clear_log();
	/* past 4 GiB: only a block address can say this */
	check_reads(MMC8G.blocks - 16, 16);
	CHECK_INT(fc.log[0].arg, MMC8G.blocks - 16);
	check_write(MMC8G.blocks - 2, 2);
	CHECK_INT(sd_read(MMC8G.blocks - 1, buf, 2), -ERANGE);
	CHECK_INT(fc.violations, 0);
	CHECK_INT(fc.max_data_clock, MAX_DATA);

	/* sector mode without EXT_CSD (claims MMC 3.x): refused, EXT_CSD never asked for */
	struct fc_spec odd = MMC8G;
	odd.spec_vers = 3;
	fc_insert(&odd);
	CHECK_INT(sd_probe(), -EMEDIUMTYPE);
	CHECK_INT(fc.violations, 0);
	CHECK_INT(fc_count(8, false), 1); /* only the SD probe */
}

static void test_mmc_clock_and_wp(void) {
	struct sd_info info;
	struct fc_spec slow = RSMMC;

	slow.tran_speed = 0x29; /* 2 MHz */
	probe_ok(&slow, &info);
	CHECK_INT(info.clock_hz, 2000000);
	fc_clear_log();
	check_reads(10, 2);
	CHECK_INT(fc.max_data_clock, 2000000);

	struct fc_spec wp = RSMMC;
	wp.tmp_write_protect = true;
	probe_ok(&wp, &info);
	CHECK(info.csd.write_protected);
}

static void test_refusals(void) {
	struct sd_info info;

	fc_insert(NULL);
	CHECK_INT(sd_probe(), -ENODEV);
	sd_get_info(&info);
	CHECK(!info.present);
	CHECK_INT(sd_read(0, buf, 1), -ENODEV);

	/* 1.8 V only: refused after the inquiry, before a CMD1 that would make it inactive */
	struct fc_spec low = RSMMC;
	low.voltage = V_18;
	fc_insert(&low);
	CHECK_INT(sd_probe(), -EMEDIUMTYPE);
	CHECK_INT(fc_count(1, false), 1);
	CHECK_INT(fc.violations, 0);

	struct fc_spec stuck = RSMMC;
	stuck.never_ready = true;
	fc_insert(&stuck);
	CHECK_INT(sd_probe(), -ETIMEDOUT);
	CHECK(fc_count(1, false) > 10);
	CHECK_INT(fc_count(2, false), 0);
	sd_get_info(&info);
	CHECK(!info.present);

	/* a card that is not MMC either: nothing answers CMD1 */
	struct fc_spec sd_stuck = SD1;
	sd_stuck.never_ready = true;
	fc_insert(&sd_stuck);
	CHECK_INT(sd_probe(), -ETIMEDOUT);
	CHECK_INT(fc_count(1, false), 0);
}

static void test_program_error(struct fc_spec spec) {
	struct sd_info info;
	spec.fail_program = true;
	probe_ok(&spec, &info);
	fc_clear_log();
	CHECK_INT(sd_write(77, buf, 1), -EIO); /* CMD13, before the ready response */
	CHECK_INT(fc_count(24, false), 3);
	CHECK_INT(sd_write(77, buf, 2), -EIO); /* CMD12, only on STOP_TRANSMISSION */
	CHECK_INT(fc_count(25, false), 3);
	CHECK_INT(fc.blocks_written, 0);
	CHECK_INT(fc.violations, 0);
	fc.spec.fail_program = false;
	check_write(77, 2);
}

/* Slow cards the stock works with: it gives them 5 s to get ready and to program a write. */
static void test_slow(struct fc_spec spec) {
	struct sd_info info;

	spec.init_ms = 4500;
	probe_ok(&spec, &info);
	spec.init_ms = 0;
	spec.program_ms = 4500;
	probe_ok(&spec, &info);
	check_write(77, 1);
	check_write(77, 5);
	CHECK_INT(fc.violations, 0);
	/* Longer: no data command to the busy card, and it works once it is ready. */
	spec.program_ms = 6000;
	probe_ok(&spec, &info);
	fc_clear_log();
	uint64_t t0 = hal_time_us();
	CHECK_INT(sd_write(77, buf, 2), -EIO);
	CHECK(hal_time_us() - t0 < 5500000);
	CHECK_INT(fc_count(25, false), 1);
	CHECK_INT(fc.violations, 0);
	/* The time it is polled, not the commands: lower threads run meanwhile. */
	CHECK(fc_count(13, false) < 5500);
	hal_msleep(1000);
	fc.spec.program_ms = 0;
	check_write(77, 2);
	spec.program_ms = 0;
	spec.init_ms = 6000;
	fc_insert(&spec);
	CHECK_INT(sd_probe(), -ETIMEDOUT);
}

static void test_paged_buffers(void) {
	struct sd_info info;

	probe_ok(&SDHC, &info);
	fc_clear_log();
	fake_paged_start = buf + SD_BLOCK;
	fake_paged_len = SD_BLOCK;
	CHECK_INT(sd_read(0, buf, 2), -EFAULT);
	CHECK_INT(sd_read_quiet(0, buf + SD_BLOCK, 1), -EFAULT);
	CHECK_INT(fc.n_log, 0);
	check_write(1000, 20);
	CHECK_INT(fc.violations, 0);
	fake_paged_start = NULL;
	fake_paged_len = 0;
	CHECK_INT(sd_read_quiet(1000, buf, 1), 0);
}

/* The S75 owner's silent card loss: every step now logs, and the event wakes storaged. */
static void test_lost(void) {
	struct sd_info info;

	probe_ok(&SDHC, &info);
	/* One silent read: retried, logged, the data still right. */
	fc_log_text[0] = 0;
	sd_inject_silence(1);
	check_reads(5000, 2);
	CHECK(strstr(fc_log_text, "sd: read 5000+2 failed") != NULL);
	CHECK(!sd_take_lost());
	/* A read, then three CMD13s unanswered: lost, logged, an event. */
	fc_log_text[0] = 0;
	sd_inject_silence(4);
	CHECK_INT(sd_read(6000, buf, 1), -ENODEV);
	CHECK(strstr(fc_log_text, "sd: card stopped answering after read 6000+1") != NULL);
	CHECK_INT(sd_read(6000, buf, 1), -ENODEV);
	CHECK(sd_wait_event(0));
	CHECK(sd_take_lost());
	CHECK(!sd_take_lost());
	/* It answers again: a probe brings it back. */
	CHECK_INT(sd_probe(), 0);
	check_reads(6000, 1);
	/* Error lines are limited: 30 retried reads give at most 8 lines (and a count later). */
	fc_log_text[0] = 0;
	for (unsigned int i = 0; i < 30; i++) {
		sd_inject_silence(1);
		CHECK_INT(sd_read(7000, buf, 1), 0);
	}
	unsigned int lines = 0;
	for (const char *p = fc_log_text; (p = strstr(p, "sd: ")) != NULL; p++)
		lines++;
	CHECK(lines <= 8);
	sd_inject_silence(0);
}

/* The fake reports a violation for every command, clock change or power-off with stopped clocks. */
static void test_idle_clock(void) {
	struct sd_info info;

	probe_ok(&SD1, &info);
	CHECK(fc_timer());
	CHECK(fc_running());
	hal_msleep(200);
	CHECK(fc_timer());
	CHECK(!fc_running());
	CHECK(!fc_timer());

	check_reads(1000, 4);
	CHECK(fc_running());
	hal_msleep(200);
	fc_timer();
	CHECK(!fc_running());
	check_write(2000, 4);

	hal_msleep(200);
	fc_timer();
	CHECK(!fc_running());
	sd_usb_clock(true);
	sd_get_info(&info);
	CHECK_INT(info.clock_hz, MAX_DATA);
	hal_msleep(200);
	fc_timer();
	CHECK(!fc_running());
	sd_usb_clock(false);
	check_reads(2000, 4);

	hal_msleep(200);
	fc_timer();
	CHECK(!fc_running());
	CHECK(sd_alive());
	hal_msleep(200);
	fc_timer();
	sd_release();
	CHECK(!fc_running());
	CHECK(!fc_timer());
	CHECK_INT(fc.violations, 0);
}

int main(void) {
	CHECK_INT(sd_init(), 0);
	test_lost();
	test_sd();
	test_usb_card_change();
	test_idle_clock();
	test_last_block(SD1);
	test_last_block(SDHC);
	test_last_block(MMC8G);
	test_sd_clock();
	test_paged_buffers();
	test_program_error(SDHC);
	test_program_error(MMC8G);
	test_slow(SDHC);
	test_slow(MMC8G);
	test_rsmmc();
	test_mmc_2g();
	test_mmc_sector();
	test_mmc_clock_and_wp();
	test_refusals();
	return check_result("sd_card");
}
