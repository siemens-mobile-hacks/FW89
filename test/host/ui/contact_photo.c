/* SPDX-License-Identifier: MIT */
/* Only the host photo walk supplies a fixture. Other walks use the real picker. */
#include <stdlib.h>
#include <fw89/fw89.h>
fw89_screen *__real_fw89_picture_pick(fw89_app *, const struct fw89_folder_picker *, void *);
fw89_screen *__wrap_fw89_picture_pick(fw89_app *app, const struct fw89_folder_picker *pick, void *ctx) {
	const char *path = getenv("FW89_TEST_CONTACT_PHOTO");
	if (!path)
		return __real_fw89_picture_pick(app, pick, ctx);
	if (!pick->chosen(NULL, path, ctx))
		abort();
	return NULL;
}
