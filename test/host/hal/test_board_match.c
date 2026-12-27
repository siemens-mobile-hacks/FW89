// SPDX-License-Identifier: MIT
/* The board detection's matcher (hal/src/board/board_match.c, D84) on synthetic facts, against
 * the descriptors boardgen writes for an image: the S75 and S68 image (FW89_TEST_IMAGE_SGOLD2) or
 * the EL71 and E71 image. Every fact must agree on exactly one board; anything else stops the phone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>

static int failures;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		if (!(cond)) {                                                                     \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                \
			printf(__VA_ARGS__);                                                       \
			printf("\n");                                                              \
			failures++;                                                                \
		}                                                                                  \
	} while (0)

/* With the command set the part reports (doc/hw/flash-chips.md). */
static struct hal_boot_flash_id die(uint16_t vendor, uint16_t device, uint8_t size_log2) {
	uint16_t cmdset = vendor == 0x0001 ? 2 : size_log2 == 26 ? 0x200 : 1;

	return (struct hal_boot_flash_id){
	        .vendor = vendor, .device = device, .size_log2 = size_log2, .cmdset = cmdset};
}

static struct hal_board_facts facts(struct hal_boot_flash_id cs0, struct hal_boot_flash_id cs2,
                                    uint8_t straps, const char *bootcore, uint16_t version) {
	struct hal_board_facts f = {.chip = 0x1B00, .chip_rev = 0x10, .probed = true,
	                            .die = {cs0, cs2, {0}}, .straps = straps,
	                            .bootcore_version = version, .bootcore_version_found = true};
	strncpy(f.bootcore, bootcore, sizeof(f.bootcore) - 1);
	return f;
}

/* The board name the facts pick, or "none"/"several". */
static const char *match(const struct hal_board_facts *f) {
	unsigned int n;
	const struct fw89_board *b = hal_board_match(f, fw89_boards, FW89_IMAGE_BOARDS, &n);

	if (b) {
		CHECK(n == 1, "a match with %u matches", n);
		return b->name;
	}
	return n ? "several" : "none";
}

static inline const struct fw89_board *board(const char *name) {
	for (unsigned int i = 0; i < FW89_IMAGE_BOARDS; i++)
		if (strcmp(fw89_boards[i].name, name) == 0)
			return &fw89_boards[i];
	printf("FAIL no board %s in the image\n", name);
	exit(1);
}

#define EXPECT(f, name)                                                                            \
	do {                                                                                       \
		struct hal_board_facts f_ = (f);                                                   \
		const char *got_ = match(&f_);                                                     \
		char text_[160];                                                                   \
		hal_board_facts_text(&f_, text_, sizeof(text_));                                   \
		CHECK(strcmp(got_, name) == 0, "%s: %s, expected %s", text_, got_, name);         \
	} while (0)

/* The S68 and EL71 share flash and bootcore (BC85 0300, one ST 64 MiB die): only the straps. */
static const struct hal_boot_flash_id st64 = {
        .vendor = 0x0020, .device = 0x8819, .size_log2 = 26, .cmdset = 0x200};
static const struct hal_boot_flash_id none;

static void test_text(void) {
	struct hal_board_facts f = facts(die(0x0089, 0x880D, 25), die(0x0089, 0x881C, 25), 0, "BC75",
	                                 0x0202);
	char buf[160];
	size_t n = hal_board_facts_text(&f, buf, sizeof(buf));

	CHECK(strcmp(buf, "chip 1b00 rev 10, flash cs0 0089:880d 32M cs2 0089:881c 32M cs3 none, "
	                  "hwid 400, bootcore BC75 0202") == 0, "text: %s", buf);
	CHECK(n == strlen(buf), "length %zu", n);
	char small[8];
	CHECK(hal_board_facts_text(&f, small, sizeof(small)) == n, "the length it needed");
	CHECK(strcmp(small, "chip 1b") == 0, "truncated: %s", small);

	f.chip = 0x1A00;
	f.probed = false;
	hal_board_facts_text(&f, buf, sizeof(buf));
	CHECK(strcmp(buf, "chip 1a00 rev 10") == 0, "no probe: %s", buf);
	CHECK(hal_board_hwid(&f) == 0, "hwid off the SGOLD2");
}

static void test_common(void) {
	struct hal_board_facts f = facts(st64, none, 4, "BC85", 0x0300);
	const struct fw89_board *first = &fw89_boards[0];

	/* Another chip: nothing matches, every reason given. */
	f.chip = 0x1A00;
	CHECK(hal_board_check(&f, first) == (HAL_BOARD_WRONG_CHIP | HAL_BOARD_WRONG_FLASH |
	                                     HAL_BOARD_WRONG_HWID | HAL_BOARD_WRONG_BOOTCORE),
	      "chip");
	EXPECT(f, "none");

	/* No bootcore found, or no version. */
	f = facts(st64, none, 4, "", 0x0300);
	EXPECT(f, "none");
	f = facts(st64, none, 4, "BC85", 0x0300);
	f.bootcore_version_found = false;
	EXPECT(f, "none");

	/* Two copies of one board: several match, which stops as none does. */
	struct fw89_board twice[2] = {*first, *first};
	unsigned int n;
	f = facts(first->dies[0].cs[0].any_id ? die(0x89, 2, first->dies[0].cs[0].size_log2)
	                                      : die(first->dies[0].cs[0].vendor,
	                                            first->dies[0].cs[0].device,
	                                            first->dies[0].cs[0].size_log2),
	          first->dies[0].cs[1].size_log2 ? die(first->dies[0].cs[1].vendor,
	                                               first->dies[0].cs[1].device,
	                                               first->dies[0].cs[1].size_log2)
	                                         : none,
	          (uint8_t)(first->hardware_id - 400), first->bootcore, first->bootcore_version);
	CHECK(hal_board_match(&f, twice, 1, &n) == &twice[0] && n == 1, "one copy");
	CHECK(hal_board_match(&f, twice, 2, &n) == NULL && n == 2, "two copies: %u", n);
}

/* Matching by layout and command set, then the timings (D84 amendment 2026-12-16). */
static void test_flash(const char *name, uint8_t straps, const char *bc, uint16_t version) {
	struct hal_boot_flash_id ws = die(0x0001, 0x227E, 25);
	ws.device2 = 0x2230;
	struct hal_boot_flash_id other = ws;
	other.device2 = 0x2218;
	struct hal_boot_flash_id i880d = die(0x0089, 0x880D, 25), i881c = die(0x0089, 0x881C, 25);
	struct hal_board_facts f;

	/* Every layout the stocks map, with any die FW89 drives. */
	EXPECT(facts(st64, none, straps, bc, version), name);
	EXPECT(facts(die(0x0089, 0x887E, 26), none, straps, bc, version), name);
	EXPECT(facts(die(0x1234, 0x5678, 26), none, straps, bc, version), name);
	EXPECT(facts(i880d, i881c, straps, bc, version), name);
	EXPECT(facts(ws, ws, straps, bc, version), name);
	EXPECT(facts(other, ws, straps, bc, version), name);
	EXPECT(facts(i881c, i880d, straps, bc, version), name);
	/* Not: a command set the driver doesn't program, a size no layout has, a die on CS3. */
	struct hal_boot_flash_id w18 = die(0x0089, 0x8862, 22);
	w18.cmdset = 3;
	struct hal_boot_flash_id st3 = st64;
	st3.cmdset = 3;
	EXPECT(facts(st3, none, straps, bc, version), "none");
	EXPECT(facts(i880d, w18, straps, bc, version), "none");
	EXPECT(facts(die(0x0089, 0x880D, 25), none, straps, bc, version), "none");
	EXPECT(facts(die(0x0089, 0x88B0, 27), none, straps, bc, version), "none");
	EXPECT(facts(st64, die(0x0020, 0x8819, 26), straps, bc, version), "none");
	f = facts(st64, none, straps, bc, version);
	f.die[2] = die(0x0020, 0x8819, 26);
	EXPECT(f, "none");
	f = facts(st64, none, straps, bc, version);
	f.die[0].size_log2 = 0;
	EXPECT(f, "none");

	/* The timings follow the dies (flash-chips.md facts 5-8). */
#define TIMING(cs0, cs2, want)                                                                     \
	do {                                                                                       \
		f = facts(cs0, cs2, straps, bc, version);                                          \
		CHECK(hal_board_flash_timing(&f) == (want), "timing %d", (int)hal_board_flash_timing(&f)); \
	} while (0)
	TIMING(st64, none, HAL_FLASH_SINGLE_BURST);
	TIMING(die(0x0089, 0x887E, 26), none, HAL_FLASH_SINGLE_BURST);
	TIMING(die(0x1234, 0x5678, 26), none, HAL_FLASH_ASYNC);
	TIMING(st3, none, HAL_FLASH_ASYNC);
	TIMING(i880d, i881c, HAL_FLASH_INTEL_PAIR);
	TIMING(i880d, die(0x0089, 0x8819, 25), HAL_FLASH_INTEL_PAIR);
	TIMING(i880d, i880d, HAL_FLASH_INTEL_PAIR_BURST);
	TIMING(die(0x0020, 0x880D, 25), i880d, HAL_FLASH_ASYNC);
	TIMING(i881c, i880d, HAL_FLASH_ASYNC);
	TIMING(ws, ws, HAL_FLASH_SPANSION_PAIR);
	TIMING(other, ws, HAL_FLASH_ASYNC);
	TIMING(ws, other, HAL_FLASH_ASYNC);
	TIMING(i880d, ws, HAL_FLASH_ASYNC);
#undef TIMING
}

#ifdef FW89_TEST_IMAGE_SGOLD2
static void test_sgold2_132x176(void) {
	CHECK(FW89_IMAGE_BOARDS == 3, "three boards");
	test_flash("s75", 0, "BC75", 0x0202);
	test_flash("s68", 4, "BC85", 0x0300);
	test_flash("c81", 12, "BC85", 0x0300);

	/* The S75's straps with the S68's bootcore: the S68 for the bootcore, neither for both. */
	struct hal_board_facts f = facts(st64, none, 0, "BC85", 0x0300);
	EXPECT(f, "none");
	CHECK(hal_board_check(&f, board("s75")) == HAL_BOARD_WRONG_BOOTCORE, "s75: the bootcore only");
	CHECK(hal_board_check(&f, board("s68")) == HAL_BOARD_WRONG_HWID, "s68: the hwid only");

	/* One fact off each time. */
	EXPECT(facts(die(0x0089, 0x880D, 25), die(0x0089, 0x881C, 25), 4, "BC75", 0x0202), "none");
	EXPECT(facts(die(0x0089, 0x880D, 25), die(0x0089, 0x881C, 25), 0, "BC85", 0x0202), "none");
	EXPECT(facts(die(0x0089, 0x880D, 25), die(0x0089, 0x881C, 25), 0, "BC75", 0x0203), "none");
	EXPECT(facts(st64, none, 4, "BC85", 0x0301), "none");
	/* The S68 and C81 share the bootcore: the straps alone tell them apart. */
	EXPECT(facts(st64, none, 12, "BC75", 0x0202), "none");
	/* The EL71 isn't in this image. */
	EXPECT(facts(st64, none, 8, "BC85", 0x0300), "none");
}
#else
static void test_sgold2_240x320(void) {
	CHECK(FW89_IMAGE_BOARDS == 2, "two boards");
	test_flash("e71", 13, "BC85", 0x0300);
	test_flash("el71", 8, "BC85", 0x0300);
	EXPECT(facts(st64, none, 13, "BC85", 0x0200), "none");
	CHECK(board("e71")->slider_gpios == 0 && !board("e71")->slider, "E71 has no slider");
	CHECK(board("el71")->slider_gpios == 2 && board("el71")->slider, "EL71 has a slider");
	/* The S68 has the EL71's flash and bootcore: its straps alone keep it out. */
	EXPECT(facts(st64, none, 4, "BC85", 0x0300), "none");
	EXPECT(facts(die(0x0089, 0x880D, 25), die(0x0089, 0x881C, 25), 0, "BC75", 0x0202), "none");
}
#endif

int main(void) {
	test_text();
	test_common();
#ifdef FW89_TEST_IMAGE_SGOLD2
	test_sgold2_132x176();
#else
	test_sgold2_240x320();
#endif
	if (failures)
		return 1;
	printf("PASS\n");
	return 0;
}
