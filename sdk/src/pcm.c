// SPDX-License-Identifier: MIT
#include <errno.h>
#include <stdlib.h>
#include <audiod/audiod.h>
#include <audiod/feed.h>
#include <bus/bus.h>
#include <fw89/audio.h>
#include "sdk_port.h"

#define QUEUE_BYTES  32768
#define HEADER_BYTES 44

struct fw89_audio_stream {
	struct audiod_feed *feed;
	unsigned frame_size;
	bool playing;
	int error;
};

static int start(fw89_audio_stream *s) {
	struct audiod_msg msg = {0};
	msg.u.feed.feed = (uintptr_t)s->feed;
	msg.u.feed.play = 1;
	s->error = sdk_audio_call(AUDIOD_REQ_FEED, &msg, sizeof(msg.u.feed), NULL);
	s->playing = !s->error;
	return s->error;
}

int fw89_audio_stream_open(unsigned rate, unsigned channels, fw89_audio_stream **out) {
	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!rate || (channels != 1 && channels != 2) || rate > UINT32_MAX / (channels * 2))
		return -EINVAL;
	if (!sdk_port_bus())
		return -ENOSYS;
	fw89_audio_stream *s = calloc(1, sizeof(*s));
	if (!s)
		return -ENOMEM;
	struct audiod_feed_info info = {
	        .format = TAGS_FMT_WAV, .channels = channels, .sample_rate = rate};
	s->feed = audiod_feed_create(AUDIOD_FEED_BACK + QUEUE_BYTES, &info);
	if (!s->feed) {
		free(s);
		return -ENOMEM;
	}
	s->frame_size = channels * 2;
	uint8_t header[HEADER_BYTES];
	audiod_feed_pcm_header(header, rate, channels);
	int rc = audiod_feed_put(s->feed, header, sizeof(header), NULL, 0);
	if (rc) {
		fw89_audio_stream_close(s);
		return rc;
	}
	*out = s;
	return 0;
}

static int writable(fw89_audio_stream *s) {
	if (s->error)
		return s->error;
	size_t used;
	int rc = audiod_feed_pending(s->feed, 0, &used);
	if (rc)
		return rc;
	return used < QUEUE_BYTES ? (int)((QUEUE_BYTES - used) / s->frame_size) : 0;
}

size_t fw89_audio_stream_writable_frames(fw89_audio_stream *s) {
	int frames = s ? writable(s) : 0;
	return frames > 0 ? (size_t)frames : 0;
}

size_t fw89_audio_stream_queued_frames(fw89_audio_stream *s) {
	size_t bytes;
	if (!s || !s->playing || audiod_feed_pending(s->feed, HEADER_BYTES, &bytes))
		return 0;
	return bytes / s->frame_size;
}

int fw89_audio_stream_write(fw89_audio_stream *s, const int16_t *samples, size_t frames) {
	if (!s || (!samples && frames))
		return -EINVAL;
	int available = writable(s);
	if (available < 0)
		return available;
	if (frames > (size_t)available)
		frames = available;
	if (!frames)
		return 0;
	int rc = audiod_feed_put(s->feed, NULL, 0, samples, frames * s->frame_size);
	if (rc)
		return rc == -EAGAIN ? 0 : rc;
	if (!s->playing && audiod_feed_queued(s->feed) >= AUDIOD_FEED_LOOKAHEAD)
		rc = start(s);
	return rc ? rc : (int)frames;
}

static int finish_stream(fw89_audio_stream *s, bool drain) {
	if (!s)
		return -EINVAL;
	int rc = s->error;
	if (drain && !rc) {
		audiod_feed_end(s->feed);
		if (!s->playing && audiod_feed_queued(s->feed) > HEADER_BYTES)
			rc = start(s);
	} else {
		audiod_feed_abort(s->feed);
	}
	audiod_feed_unref(s->feed);
	free(s);
	return rc;
}

int fw89_audio_play_tone(unsigned hz, unsigned ms, unsigned level) {
	if (!hz || hz > 16383 || !ms || ms > 4095 || !level || level > FW89_VOLUME_MAX)
		return -ERANGE;
	struct bus *b = sdk_port_bus();
	if (!b)
		return -ENOSYS;
	struct audiod_msg msg = {.u.value = AUDIOD_TONE(hz, ms, level)};
	int rc = bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_TONE, &msg, sizeof(msg.u.value));
	return rc == -ENOENT ? -ENOSYS : rc;
}

int fw89_audio_stream_close(fw89_audio_stream *stream) {
	return finish_stream(stream, false);
}

int fw89_audio_stream_finish(fw89_audio_stream *stream) {
	return finish_stream(stream, true);
}

int fw89_audio_stream_error(fw89_audio_stream *stream) {
	return fw89_audio_stream_write(stream, NULL, 0);
}
