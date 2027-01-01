/* SPDX-License-Identifier: MIT */
#include <fw89/work.h>
struct test_work {
	struct fw89_work_definition def;
	void *ctx;
};
static void *test_run(void *ctx) {
	struct test_work *t = ctx;
	int rc = t->def.run(1, t->ctx);
	t->def.done(rc, t->ctx);
	t->def.release(t->ctx);
	free(t);
	return NULL;
}
int fw89_work_start(fw89_app *app, const struct fw89_work_definition *def, void *ctx) {
	(void)app;
	struct test_work *t = malloc(sizeof(*t));
	if (!t)
		return -ENOMEM;
	*t = (struct test_work){*def, ctx};
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int rc = pthread_create(&thread, &attr, test_run, t);
	pthread_attr_destroy(&attr);
	if (rc) {
		free(t);
		return -rc;
	}
	return 1;
}
