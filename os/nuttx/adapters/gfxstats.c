/* SPDX-License-Identifier: MIT */
/*
 * The graphics path's counters and the spike's prototype switches (platform/gfxstats.h). Stages
 * are added from the UI, javad's VM, the video engine and the display's DMA interrupt, so each
 * update masks interrupts.
 */
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/gfxstats.h>

static const char *const names[GFX_STAGES] = {"refresh", "render", "flush_wait", "dif",
        "img_copy", "img_dma", "fill_dma", "java_write", "java_wait", "video_conv", "video_copy",
        "direct", "java_direct", "img_argb"};
static const char *const proto_names[GFX_PROTOS] = {"dma2d", "direct", "area", "yuv", "javalvgl"};

struct stage {
	uint32_t n, total, max;
	uint64_t px;
};

static struct stage st[GFX_STAGES];
static uint32_t since;
/* A build's starting switches, a mask in enum gfx_proto's order: FW89_GFX_PROTO in the build's
   environment (os/nuttx/arch/pmb887x/Make.defs), for the emulator tests with prototypes on. */
#ifndef GFX_PROTO_DEFAULT
#if FW89_IMAGE_HAS_EL71
#define GFX_PROTO_DEFAULT (1u << GFX_P_YUV)
#else
#define GFX_PROTO_DEFAULT 0
#endif
#endif
static volatile bool protos[GFX_PROTOS] = {GFX_PROTO_DEFAULT & 1, GFX_PROTO_DEFAULT >> 1 & 1,
        GFX_PROTO_DEFAULT >> 2 & 1, GFX_PROTO_DEFAULT >> 3 & 1, GFX_PROTO_DEFAULT >> 4 & 1};

uint32_t gfx_now(void) {
	return hal_stm_us();
}

void gfx_stat_add(enum gfx_stage stage, uint32_t us, uint32_t pixels) {
	hal_irqstate_t flags = hal_irq_save();
	st[stage].n++;
	st[stage].total += us;
	if (us > st[stage].max)
		st[stage].max = us;
	st[stage].px += pixels;
	hal_irq_restore(flags);
}

void gfx_stats_reset(void) {
	hal_irqstate_t flags = hal_irq_save();
	memset(st, 0, sizeof(st));
	since = hal_stm_us();
	hal_irq_restore(flags);
}

void gfx_stats_print(void) {
	hal_irqstate_t flags = hal_irq_save();
	struct stage s[GFX_STAGES];
	memcpy(s, st, sizeof(s));
	uint32_t window = hal_stm_us() - since;
	hal_irq_restore(flags);

	uint32_t ms = window / 1000u ? window / 1000u : 1u;
	uint32_t frames = s[GFX_REFRESH].n + s[GFX_JAVA_DIRECT].n + s[GFX_DIRECT].n;
	printf("gfx-stats: window %lu ms frames %lu (%lu.%lu/s)\n", (unsigned long)ms,
	        (unsigned long)frames, (unsigned long)(frames * 1000ULL / ms),
	        (unsigned long)(frames * 10000ULL / ms % 10u));
	for (unsigned i = 0; i < GFX_STAGES; i++) {
		if (!s[i].n)
			continue;
		printf("gfx-stats: %s n %lu total %lu avg %lu max %lu us px %llu load %lu permille\n",
		        names[i], (unsigned long)s[i].n, (unsigned long)s[i].total,
		        (unsigned long)(s[i].total / s[i].n), (unsigned long)s[i].max,
		        (unsigned long long)s[i].px,
		        (unsigned long)((uint64_t)s[i].total * 1000u / (window ? window : 1u)));
	}
	printf("gfx-stats: done\n");
	fflush(stdout);
}

bool gfx_proto_on(enum gfx_proto p) {
	return protos[p];
}

int gfx_proto_set(const char *name, bool on) {
	for (unsigned i = 0; i < GFX_PROTOS; i++) {
		if (!strcmp(name, proto_names[i])) {
			protos[i] = on;
			return 0;
		}
	}
	return -1;
}

void gfx_proto_print(void) {
	printf("gfx-proto:");
	for (unsigned i = 0; i < GFX_PROTOS; i++)
		printf(" %s=%s", proto_names[i], protos[i] ? "on" : "off");
	printf("\n");
	fflush(stdout);
}
