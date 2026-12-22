/* SPDX-License-Identifier: MIT */
/* both.cfg after a power cut (services/telephony/src/config.c). */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"

#define DIR  "var/telephony"
#define FILE_ DIR "/both.cfg"

static const char text[] = "ms 1\n sim reader\n imei 490154203237518 0\n imei-fixed\n"
        " location-updating\n support\n  no gsm-850\n no shutdown\n";
/* The same from a session that could not transmit, with the test IMEI. */
static const char older[] = "ms 1\n sim reader\n imei 358900000000890 0\n imei-fixed\n"
        " no location-updating\n support\n  no gsm-850\n no shutdown\n";

static void put(const char *path, const char *data, size_t n) {
	FILE *f = fopen(path, "wb");
	assert(f && fwrite(data, 1, n, f) == n && !fclose(f));
}

static void expect(const char *want) {
	char got[512];
	FILE *f = fopen(FILE_, "rb");
	assert(f);
	size_t n = fread(got, 1, sizeof(got) - 1, f);
	got[n] = 0;
	assert(!fclose(f) && !strcmp(got, want) && access(FILE_ ".tmp", F_OK));
}

static int prepare(void) { return telephony_config_prepare(FILE_, text, sizeof(text) - 1); }

int main(void) {
	char dir[] = "config-XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir) && !mkdir("var", 0755));
	assert(prepare() == TELEPHONY_CONFIG_WRITTEN);
	expect(text);
	assert(prepare() == TELEPHONY_CONFIG_KEPT);
	const char *const versions[] = {text, older};
	for (unsigned v = 0; v < 2; v++) {
		size_t len = strlen(versions[v]);
		put(FILE_, versions[v], len);
		assert(prepare() == TELEPHONY_CONFIG_KEPT);
		expect(versions[v]);
		/* The first write cut anywhere, in place as it was or in the .tmp. */
		for (size_t n = 0; n < len; n += n < 8 || n + 4 > len ? 1 : 3) {
			put(FILE_, versions[v], n);
			assert(prepare() == TELEPHONY_CONFIG_WRITTEN);
			expect(text);
			assert(!unlink(FILE_));
			put(FILE_ ".tmp", versions[v], n);
			assert(prepare() == TELEPHONY_CONFIG_WRITTEN);
			expect(text);
		}
		/* An update cut between the unlink and the rename. */
		assert(!unlink(FILE_));
		put(FILE_ ".tmp", versions[v], len);
		assert(prepare() == TELEPHONY_CONFIG_KEPT);
		expect(versions[v]);
	}
	/* The user's own text stays, however short. */
	const char *const own[] = {"ms 1\n sim none\n", "hostname x\n", "ms 1\n imei 1 0\n"};
	for (unsigned i = 0; i < 3; i++) {
		put(FILE_, own[i], strlen(own[i]));
		assert(prepare() == TELEPHONY_CONFIG_KEPT);
		expect(own[i]);
	}
	assert(!unlink(FILE_) && !rmdir(DIR) && !rmdir("var") && !chdir("..") && !rmdir(dir));
	return 0;
}
