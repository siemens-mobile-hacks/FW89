static const FFCodecParser * const parser_list[] = {
    &ff_aac_parser,
    &ff_ac3_parser,
    &ff_flac_parser,
    &ff_h263_parser,
    &ff_h264_parser,
#if !FW89_LAVC_SPLIT
    &ff_hevc_parser,
#endif
    &ff_mjpeg_parser,
    &ff_mpeg4video_parser,
    &ff_mpegaudio_parser,
    &ff_mpegvideo_parser,
    &ff_opus_parser,
    &ff_vorbis_parser,
    &ff_vp8_parser,
    NULL };
