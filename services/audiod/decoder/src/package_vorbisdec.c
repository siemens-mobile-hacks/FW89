/* SPDX-License-Identifier: MIT */
#include <fw89/package.h>

FW89_LIBRARY("vorbisdec", "1.0");
FW89_REQUIRES("core", "0.104");
FW89_EXPORT(dec_backend_vorbis);
FW89_EXPORT(dec_vorbis_packets_v1);
