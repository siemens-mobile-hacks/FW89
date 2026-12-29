/* SPDX-License-Identifier: MIT */
#include "audiod/aacenc.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <cmnMemory.h>
#include <voAAC.h>

static const unsigned rates[] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};

struct aacenc {
	VO_AUDIO_CODECAPI api;
	VO_HANDLE handle;
	VO_MEM_OPERATOR mem;
	unsigned rate_index, channels;
};

struct aacenc *aacenc_open(unsigned rate, unsigned channels, unsigned bitrate) {
	unsigned index = 0;
	while (index < sizeof(rates) / sizeof(rates[0]) && rates[index] != rate)
		index++;
	if (index == sizeof(rates) / sizeof(rates[0]) || rate > 48000 || channels < 1 || channels > 2)
		return NULL;
	struct aacenc *e = calloc(1, sizeof(*e));
	if (!e)
		return NULL;
	e->rate_index = index;
	e->channels = channels;
	voGetAACEncAPI(&e->api);
	e->mem.Alloc = cmnMemAlloc;
	e->mem.Copy = cmnMemCopy;
	e->mem.Free = cmnMemFree;
	e->mem.Set = cmnMemSet;
	e->mem.Check = cmnMemCheck;
	VO_CODEC_INIT_USERDATA user = {VO_IMF_USERMEMOPERATOR, &e->mem, 0, 0};
	AACENC_PARAM p = {(int)rate, (int)bitrate, (short)channels, 0};
	if (e->api.Init(&e->handle, VO_AUDIO_CodingAAC, &user) != VO_ERR_NONE) {
		free(e);
		return NULL;
	}
	if (e->api.SetParam(e->handle, VO_PID_AAC_ENCPARAM, &p) != VO_ERR_NONE) {
		aacenc_close(e);
		return NULL;
	}
	return e;
}

bool aacenc_limit(struct aacenc *e, unsigned peak, unsigned fixed_bps) {
	VO_AAC_FRAME_LIMIT limit = {peak, fixed_bps};
	return e->api.SetParam(e->handle, VO_PID_AAC_FRAME_LIMIT, &limit) == VO_ERR_NONE;
}

void aacenc_close(struct aacenc *e) {
	if (!e)
		return;
	e->api.Uninit(e->handle);
	free(e);
}

size_t aacenc_config(const struct aacenc *e, uint8_t out[2]) {
	out[0] = (uint8_t)(2 << 3 | e->rate_index >> 1);
	out[1] = (uint8_t)((e->rate_index & 1) << 7 | e->channels << 3);
	return 2;
}

long aacenc_frame(struct aacenc *e, const int16_t *pcm, uint8_t *out, size_t cap) {
	if (cap < AACENC_FRAME_MAX * e->channels)
		return -EINVAL;
	VO_CODECBUFFER in = {(VO_PBYTE)(uintptr_t)pcm, AACENC_FRAME * e->channels * 2, 0};
	VO_CODECBUFFER o = {out, (VO_U32)cap, 0};
	VO_AUDIO_OUTPUTINFO info;
	memset(&info, 0, sizeof(info));
	if (e->api.SetInputData(e->handle, &in) != VO_ERR_NONE)
		return -EINVAL;
	VO_U32 r = e->api.GetOutputData(e->handle, &o, &info);
	if (r == VO_ERR_INPUT_BUFFER_SMALL)
		return 0;
	return r == VO_ERR_NONE ? (long)o.Length : -EIO;
}
