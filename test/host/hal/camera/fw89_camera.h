/* SPDX-License-Identifier: MIT */
/* Synthetic, one operation per table. */
static const uint8_t test_script[] = {1, 0xff, 2, 1, 1, 2, 1, 2, 3, 1, 3, 4, 1, 4, 5};
static const struct camera_script modules[] = {{8, test_script, sizeof(test_script)},
        {9, test_script, sizeof(test_script)}, {10, NULL, 0}, {0}};
#define CAMERA_E71  modules
#define CAMERA_EL71 (modules + 1)
