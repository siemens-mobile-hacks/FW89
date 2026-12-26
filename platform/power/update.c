/* SPDX-License-Identifier: MIT */
/* Hands the phone to the updater (platform/updater.h, os/updater, doc/updates.md). */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <hal/os.h>
#include <hal/vic.h>
#include <hal/wdt.h>
#include <platform/camera.h>
#include <platform/console.h>
#include <platform/cpu.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/flashmap.h>
#include <platform/power.h>
#include <platform/sd.h>
#include <platform/updater.h>
#ifdef FW89_SGOLD_FULL
#include <hal/cfi.h>
#include <hal/rtc.h>
#include <hal/sgold.h>
#include <platform/rtc.h>
#else
#include <hal/dma.h>
#include <hal/pmic.h>
#include <siegsm/sim.h>
#endif

#define FREEZE_MS 5000u
#define SIM_MS    2000u
#define DRAIN_MS  500u

static uint32_t crc32(const void *data, size_t len) {
	const uint8_t *p = data;
	uint32_t crc = ~0u;

	while (len--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
	}
	return ~crc;
}

#ifdef FW89_SGOLD_FULL
static _Noreturn void give_up(void) {
	power_off();
}

/* The updater ends with a switch-off: what power_off() leaves in the RTC is set here. The CPU keeps
 * its clock, the stock's. The bridge stays locked, so that the display and the card's controller are
 * between two transfers when FW89 ends. */
static void prepare(struct updater_request *req) {
	struct updater_phone phone;

	if (hal_cfi_busy() || updater_phone(&phone) < 0) {
		hal_log(HAL_LOG_ERR, "update: the flash can't be written now, switching off");
		give_up();
	}
	memcpy(req->layout, phone.layout, sizeof(req->layout));
	rtc_alarm_going_off();
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	hal_s66_bridge_lock();
	req->panel_strap = hal_sgold_display_state();
}

/* Nothing in the SGOLD image uses the DMA controller. */
static void stop_dma(void) {
}
#else
int updater_phone(struct updater_phone *out) {
	const struct fw89_board *b = fw89_board();

	memset(out, 0, sizeof(*out));
	snprintf(out->image, sizeof(out->image), "%ux%u", FW89_BOARD_PANEL_WIDTH,
	        FW89_BOARD_PANEL_HEIGHT);
	out->fw_start = FW89_FLASH_FW_START;
	out->fw_size = FW89_FLASH_FW_SIZE;
	out->end = b->apps_min;
	for (unsigned i = 0; i < b->region_count && out->nkept < 8; i++) {
		const struct fw89_board_region *r = &b->regions[i];
		if (strcmp(r->name, "fw") && strncmp(r->name, "apps", 4)) {
			out->kept[out->nkept][0] = r->start;
			out->kept[out->nkept++][1] = r->size;
		}
	}
	return 0;
}

static _Noreturn void give_up(void) {
	power_restart();
}

static void prepare(struct updater_request *req) {
	struct display_info panel;

	dsp_pcm_shutdown();
	while (camera_close() == 0)
		;
	int ret = sim_prepare_reset(SIM_MS);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "update: SIM shutdown failed (%d), switching off", ret);
		power_off();
	}
	/* The user's cap would make an update of minutes longer. */
	cpu_max_set(CPU_LEVEL_208M);
	display_get_info(&panel);
	req->panel_strap = (uint32_t)panel.panel_strap;
	req->reset_busap = hal_boot_ebu_reset_busap();
	req->reset_record = hal_reset_record();
}

static void stop_dma(void) {
	hal_dma_stop_all();
}
#endif

void updater_run(const void *program, size_t size, struct updater_request *req, size_t capacity,
        int fd) {
	struct updater_run *runs = (struct updater_run *)((uint8_t *)req + req->runs);
	struct sd_info card;
	int ret;

	/* A finished erase or program first; from here on nothing moves the update file. */
	ret = flashmap_freeze(FREEZE_MS);
	hal_log(HAL_LOG_INFO, "update: flash writes stopped (%d)", ret);
	uint32_t max = (uint32_t)((capacity - req->runs) / sizeof(*runs));
	ret = updater_locate(fd, runs, max, &req->where);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "update: the file can't be located (%d), giving up", ret);
		give_up();
	}
	if (display_torch_on() && display_torch_set(false) < 0)
		power_off();
	power_charge_end();
	prepare(req);
	sd_get_info(&card);
	req->magic = UPDATER_MAGIC;
	req->phone = fw89_board()->phone;
	req->card_serial = card.cid.psn;
	req->size = req->runs + req->where.nruns * sizeof(*runs);
	const size_t head = offsetof(struct updater_request, crc) + sizeof(req->crc);
	req->crc = crc32((const uint8_t *)req + head, req->size - head);
	hal_log(HAL_LOG_INFO, "update: %u bytes in %u runs on the %s, tail %u; starting the updater",
	        (unsigned)req->file_size, (unsigned)req->where.nruns,
	        req->where.source == UPDATER_SOURCE_CARD ? "card" : "phone",
	        (unsigned)req->where.tail_len);
	platform_console_drain(DRAIN_MS);

	hal_dcache_clean(program, size);
	hal_code_sync(program, size);
	hal_irq_save();
	hal_vic_init();
	stop_dma();
	hal_pmic_wdt_serve();
	((void (*)(const struct updater_request *, uint32_t))(uintptr_t)program)(req, req->size);
	__builtin_unreachable();
}
