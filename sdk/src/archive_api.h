/* SPDX-License-Identifier: MIT */
/* The package and the built-in backend expose the same typed interface. */
#include <fw89/system/archive.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct archive_request {
	fw89_archive_entry_callback list;
	fw89_archive_cancel_callback cancel;
	void *ctx;
	const struct fw89_archive_extract_options *extract;
};

static bool request_canceled(void *ctx) {
	struct archive_request *r = ctx;
	return r->cancel && r->cancel(r->ctx);
}

static int request_item(void *ctx, const char *path, int64_t n) {
	struct archive_request *r = ctx;
	struct fw89_archive_entry item = {.path = path, .size_known = r->list && n >= 0,
	        .size = r->list && n >= 0 ? (uint64_t)n : 0, .is_folder = n == -2};
	if (r->list)
		return r->list(&item, r->ctx);
	if (n == -4)
		return 0;
	if (n == -3)
		return !r->extract->wanted || r->extract->wanted(&item, r->ctx);
	if (r->extract->progress)
		r->extract->progress(&item, n > 0 ? (uint64_t)n : 0, r->ctx);
	return 0;
}

int fw89_archive_list(const char *path, fw89_archive_entry_callback entry,
        fw89_archive_cancel_callback cancel, void *ctx) {
	if (!path || !entry)
		return -EINVAL;
	struct archive_request r = {.list = entry, .cancel = cancel, .ctx = ctx};
	return fw89_archive_read(path, NULL, -1, request_item, request_canceled, &r);
}

int fw89_archive_extract(const char *path, const char *folder,
        const struct fw89_archive_extract_options *options) {
	if (!path || !folder || !*folder)
		return -EINVAL;
	const struct fw89_archive_extract_options defaults = {0};
	if (!options)
		options = &defaults;
	struct archive_request r = {.extract = options, .cancel = options->canceled, .ctx = options->context};
	return fw89_archive_read(path, folder, options->wanted ? -2 : -1, request_item, request_canceled, &r);
}

int fw89_archive_create_zip(const char *path, const char *const *sources, unsigned count,
        unsigned level, fw89_archive_cancel_callback cancel, void *ctx) {
	if (!path || !*path || strchr(path, '\n') || !count || !sources || level > 9)
		return -EINVAL;
	size_t bytes = strlen(path) + 4;
	for (unsigned i = 0; i < count; i++) {
		if (!sources[i] || sources[i][0] != '/' || strchr(sources[i], '\n'))
			return -EINVAL;
		size_t n = strlen(sources[i]);
		if (n >= SIZE_MAX - bytes)
			return -EOVERFLOW;
		bytes += n + 1;
	}
	char *request = malloc(bytes);
	if (!request)
		return -ENOMEM;
	strcpy(request, path);
	char *p = request + strlen(path);
	*p++ = '\n';
	*p++ = '@';
	*p++ = (char)('0' + level);
	for (unsigned i = 0; i < count; i++) {
		*p++ = '\n';
		strcpy(p, sources[i]);
		p += strlen(p);
	}
	int err = fw89_archive_zip(request, cancel, ctx);
	free(request);
	return err;
}
