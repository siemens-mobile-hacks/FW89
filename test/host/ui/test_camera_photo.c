/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fw89/system/camera.h>
#include "photo.h"

static uint8_t pixels[FW89_CAMERA_BYTES];

int main(void) {
	char folder[] = "camera-XXXXXX";
	assert(mkdtemp(folder));
	char first[PHOTO_PATH_SIZE], second[PHOTO_PATH_SIZE];
	pixels[0] = 0xff;
	pixels[sizeof(pixels) - 1] = 0x77;
	assert(save_photo(pixels, folder, first) == 0);
	memset(pixels, 0, sizeof(pixels));
	assert(save_photo(pixels, folder, second) == 0);
	assert(strstr(first, "/IMG_0001.bmp") && strstr(second, "/IMG_0002.bmp"));
	FILE *f = fopen(first, "rb");
	assert(f);
	unsigned char header[54];
	assert(fread(header, 1, sizeof(header), f) == sizeof(header));
	assert(header[0] == 'B' && header[1] == 'M' && header[10] == 54 && header[14] == 40);
	assert(header[18] == 64 && header[19] == 1 && header[22] == 240 && header[26] == 1 &&
	        header[28] == 24);
	assert(fread(pixels, 1, sizeof(pixels), f) == sizeof(pixels) && fgetc(f) == EOF);
	assert(pixels[0] == 0xff && pixels[sizeof(pixels) - 1] == 0x77);
	assert(fclose(f) == 0);
	assert(!unlink(first) && !unlink(second) && !rmdir(folder));
	return 0;
}
