/* SPDX-License-Identifier: MIT */
/* Names of profiles and levels for the info (video/video.h). FFmpeg's own tables are left out
   of its CONFIG_SMALL build, so avcodec_profile_name() answers NULL: these name its public
   AV_PROFILE_* ids instead. */
#ifndef FW89_VIDEO_PROFILE_H
#define FW89_VIDEO_PROFILE_H

#include <stddef.h>
#include <stdint.h>

#include <libavcodec/codec_id.h>

/* "" for an unknown profile or level, or a codec without them. */
void vprof_video(enum AVCodecID id, int profile, char *out, size_t cap);
void vprof_level(enum AVCodecID id, int profile, int level, char *out, size_t cap);
void vprof_audio(enum AVCodecID id, int profile, char *out, size_t cap);
/* The AAC profile (AV_PROFILE_AAC_*) an AudioSpecificConfig declares, with SBR and PS
   signalled explicitly (ISO/IEC 14496-3 1.6.2.1, 1.6.6); AV_PROFILE_UNKNOWN without one. */
int vprof_aac_config(const uint8_t *asc, int len);

#endif
