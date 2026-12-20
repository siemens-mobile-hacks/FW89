// SPDX-License-Identifier: MIT
// Search-range override for the PV AVC encoder (0: zero motion vector only).
#include "avcenc_lib.h"
extern "C" void pvavc_tune(AVCHandle *h, int range) {
	AVCEncObject *e = (AVCEncObject *)h->AVCObject;
	e->rateCtrl->mvRange = range;
}
