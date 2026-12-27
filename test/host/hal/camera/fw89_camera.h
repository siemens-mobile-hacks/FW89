/* SPDX-License-Identifier: MIT */
/* Synthetic, one operation per table. */
static const uint8_t test_script[] = {1, 0xff, 2, 1, 1, 2, 1, 2, 3, 1, 3, 4, 1, 4, 5};
static const uint8_t test_tables[] = {0, 12, 1, 9, 19};
/* Register 0x24 at 0x47 for +3 down to 0x41 for -3. */
static const uint8_t test_exposure[] = {1, 0x24, 0x47, 1, 0x24, 0x46, 1, 0x24, 0x45, 1, 0x24, 0x44,
        1, 0x24, 0x43, 1, 0x24, 0x42, 1, 0x24, 0x41};
static const struct siecamera_script modules[] = {
        {8, test_script, sizeof(test_script), test_tables, 5, test_exposure, sizeof(test_exposure)},
        {9, test_script, sizeof(test_script), test_tables, 5, test_exposure, sizeof(test_exposure)},
        {10, NULL, 0, NULL, 0, NULL, 0}, {0}};
#define CAMERA_E71  modules
#define CAMERA_EL71 (modules + 1)
