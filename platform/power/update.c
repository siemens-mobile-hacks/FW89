/* SPDX-License-Identifier: MIT */
/* Hands the phone to the updater (platform/updater.h, os/updater, doc/updates.md). */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <hal/dma.h>
#include <hal/os.h>
#include <hal/vic.h>
#include <hal/pmic.h>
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
#include <siegsm/sim.h>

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

void updater_phone(struct updater_phone *out) {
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
}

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
		hal_log(HAL_LOG_ERR, "update: the file can't be located (%d), restarting", ret);
		power_restart();
	}
	if (display_torch_on() && display_torch_set(false) < 0)
		power_off();
	power_charge_end();
	dsp_pcm_shutdown();
#if defined(FW89_DIRECT_CAMERA)
	while (camera_close() == 0)
		;
#endif
	ret = sim_prepare_reset(SIM_MS);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "update: SIM shutdown failed (%d), switching off", ret);
		power_off();
	}
	/* The user's cap would make an update of minutes longer. */
	cpu_max_set(CPU_LEVEL_208M);
	sd_get_info(&card);

	struct display_info panel;
	display_get_info(&panel);
	req->magic = UPDATER_MAGIC;
	req->phone = fw89_board()->phone;
	req->panel_strap = (uint32_t)panel.panel_strap;
	req->reset_busap = hal_boot_ebu_reset_busap();
	req->reset_record = hal_reset_record();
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
	hal_dma_stop_all();
	hal_pmic_wdt_serve();
	((void (*)(const struct updater_request *, uint32_t))(uintptr_t)program)(req, req->size);
	__builtin_unreachable();
}
