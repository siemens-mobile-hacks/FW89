/* SPDX-License-Identifier: MIT */
#pragma once

struct siecamera;

/* The EL71/E71 direct-CIF camera: third_party/siecamera over this board's port, with the
   sensors' startup tables from the build (tools/re/stock_camera.py). NULL on another phone or
   when the build had no tables. One owner at a time (platform/camera). */
struct siecamera *hal_camera(void);
