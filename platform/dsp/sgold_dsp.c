/* SPDX-License-Identifier: MIT */
/* S66 0602 boot channel only. No 0801 patching, routing or RF commands.
 * See doc/hw/sgold-s66-dsp.md for the source and the address range. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#define FW89_AUDIO_IMPLEMENTATION
#include <fw89_audio.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>
#include <platform/power.h>

#include "dsp_internal.h"
#include "stream.h"

#define S66_MASK 0x0602
#define S66_STREAM_SIZE 9192
#define S66_RECORD_WORDS 256

static const uint8_t accepted[][SHA256_BYTES] = {
        {0x63, 0xb5, 0x3f, 0x6e, 0x21, 0xd9, 0x67, 0x0d, 0x38, 0xa3, 0xf4, 0x69, 0xe7, 0x73,
                0xbb, 0xbe, 0xfa, 0xe2, 0xbc, 0x24, 0xcb, 0x68, 0x49, 0xe6, 0xf7, 0x49, 0x10, 0xff,
                0x86, 0x6a, 0x6f, 0xce},
};

static int send_record(const struct dsp_record *r, void *arg) {
	(void)arg;
	uint16_t words[S66_RECORD_WORDS];
	for (unsigned i = 0; i < r->count; ++i)
		words[i] = dsp_le16(r->data + 2 * i);
	return hal_dsp_boot_write((enum hal_dsp_boot)r->type, r->address, words, r->count);
}

static_assert(FW89_AUDIO_STREAM_SIZE == S66_STREAM_SIZE, "S66 embedded stream size");
static const uint8_t *const image = FW89_AUDIO_STREAM;

static bool valid_stream(struct dsp_stream *stream) {
	return dsp_stream_at(image, S66_STREAM_SIZE, S66_MASK, stream) == 0 &&
	       dsp_stream_check(stream, S66_RECORD_WORDS) == 0 &&
	       dsp_stream_accepted(stream, accepted, 1);
}

static int boot(void) {
	struct dsp_stream stream;
	if (!valid_stream(&stream))
		return -EBADMSG;

	uint16_t mask;
	int ret = hal_dsp_start(&mask);
	if (ret < 0)
		return ret;
	if (mask != S66_MASK)
		return -ENODEV;
	ret = dsp_stream_walk(&stream, send_record, NULL);
	if (ret < 0)
		return ret;
	ret = hal_dsp_boot_branch(stream.branch);
	if (ret < 0)
		return ret;
	hal_dsp_shared_fill(0, 0, 768);
	hal_log(HAL_LOG_INFO, "sgold: DSP mask %04x accepted %u records, branch %04x",
	        mask, stream.records, stream.branch);
	return 0;
}

/* Once: a second boot of a DSP that runs, or stopped halfway, isn't known to work. */
int dsp_init(void) {
	static bool done;
	static int result;
	static hal_mutex_t lock;
	static bool lock_ready;
	hal_irqstate_t s = hal_irq_save();

	if (!lock_ready) {
		hal_mutex_init(&lock);
		lock_ready = true;
	}
	hal_irq_restore(s);
	hal_mutex_lock(&lock);
	if (!done) {
		result = boot();
		done = true;
	}
	hal_mutex_unlock(&lock);
	return result;
}

uint32_t dsp_restart_count(void) {
	return 0;
}
