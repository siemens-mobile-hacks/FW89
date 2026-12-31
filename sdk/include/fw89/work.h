/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/app.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_WORK_DEFAULT_STACK_BYTES 16384u
#define FW89_STRUCT_V_WORK_DEFINITION 1
struct fw89_work_definition {
	int (*run)(int work_id, void *context);
	void (*done)(int status, void *context);
	void (*release)(void *context);
	unsigned stack_bytes; /* 0 selects the default */
};

/* UI thread. Requests cooperative stop without waiting. Suppresses a pending done, even if run
 * finished. Release still runs once. Repeated or stale cancellation is harmless. */
void fw89_work_cancel(int work_id);

/* Worker-safe check for the current job. Return from run promptly on true. Unknown and completed
 * IDs are treated as canceled. */
bool fw89_work_is_canceled(int work_id);

/* Copies the definition. Positive ID transfers context to the job. Negative errno leaves it with
 * the caller. Bounded queue, -EAGAIN if full. No callback before return. */
int fw89_work_start(fw89_app *app, const struct fw89_work_definition *definition, void *context);

#ifdef __cplusplus
}
#endif
