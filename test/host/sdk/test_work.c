/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <safefile/unfinished.h>
#include <stdatomic.h>
#include <time.h>

#include "../../../ui/sdk/work.h"

struct fw89_app {
	bool closed;
};

struct state {
	atomic_int ran;
	int done, released;
	bool wait;
	struct state *next;
};

static fw89_app app;
static pthread_t ui;
static atomic_int wakes;
void ui_port_wake(void) {
	atomic_fetch_add(&wakes, 1);
}

bool ui_work_accepts(const fw89_app *a) {
	return !a->closed;
}

static int run(int id, void *ctx) {
	struct state *s = ctx;
	assert(!pthread_equal(ui, pthread_self()));
	atomic_fetch_add(&s->ran, 1);
	while (s->wait && !fw89_work_is_canceled(id))
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	return -EIO;
}

static void done(int status, void *ctx) {
	struct state *s = ctx;
	assert(pthread_equal(ui, pthread_self()) && status == -EIO && !s->released);
	s->done++;
}

static void release(void *ctx) {
	struct state *s = ctx;
	assert(pthread_equal(ui, pthread_self()) && ui_work_pending(&app));
	s->released++;
}

static void chain(int status, void *ctx) {
	struct fw89_work_definition def = {.run = run, .done = done, .release = release};
	struct state *s = ctx;
	assert(status == -EIO && !s->released && fw89_work_start(&app, &def, s->next) > 0);
}
static void drain(void) {
	for (int n = 0; n < 5000 && ui_work_tick(); n++)
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	assert(!ui_work_pending(&app));
}

int main(void) {
	ui = pthread_self();
	struct fw89_work_definition def = {.run = run, .done = done, .release = release};
	struct state first = {0}, second = {0};
	int id = fw89_work_start(&app, &def, &first);
	assert(id > 0 && !first.ran && !fw89_work_is_canceled(id));
	def.run = NULL;
	assert(fw89_work_start(&app, &def, &second) == -EINVAL);
	drain();
	assert(wakes >= 2);
	assert(first.ran == 1 && first.done == 1 && first.released == 1);
	assert(fw89_work_is_canceled(id));
	def.run = run;
	id = fw89_work_start(&app, &def, &second);
	fw89_work_cancel(id);
	fw89_work_cancel(id);
	drain();
	assert(!second.ran && !second.done && second.released == 1);
	/* A completed worker can still have a pending UI delivery. */
	struct state late = {0};
	id = fw89_work_start(&app, &def, &late);
	assert(id > 0 && ui_work_tick());
	for (int n = 0; n < 5000 && !fw89_work_is_canceled(id); n++)
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	assert(fw89_work_is_canceled(id) && late.ran == 1 && !late.done);
	fw89_work_cancel(id);
	drain();
	assert(!late.done && late.released == 1);
	struct state live = {.wait = true};
	id = fw89_work_start(&app, &def, &live);
	assert(id > 0 && ui_work_tick());
	for (int n = 0; n < 5000 && !live.ran; n++)
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	assert(live.ran == 1);
	assert(unfinished_any()); /* a switch-off waits for it */
	app.closed = true;
	ui_work_cancel_app(&app);
	assert(fw89_work_start(&app, &def, &live) < 0);
	assert(fw89_work_is_canceled(id));
	drain();
	assert(!live.done && live.released == 1);
	assert(!unfinished_any());
	app.closed = false;
	struct state followup = {0}, chained = {.next = &followup};
	def.done = chain;
	assert(fw89_work_start(&app, &def, &chained) > 0);
	drain();
	assert(chained.ran == 1 && !chained.done && chained.released == 1);
	assert(followup.ran == 1 && followup.done == 1 && followup.released == 1);
	def.done = done;
	struct state queued = {0};
	int count = 0;
	while ((id = fw89_work_start(&app, &def, &queued)) > 0)
		count++;
	assert(count > 0 && id == -EAGAIN);
	ui_work_cancel_app(&app);
	drain();
	assert(!queued.ran && !queued.done && queued.released == count);
	/* Once the phone goes off nothing begins. */
	assert(unfinished_finish());
	struct state gone = {0};
	def.done = NULL;
	assert(fw89_work_start(&app, &def, &gone) > 0);
	drain();
	assert(!gone.ran && gone.released == 1);
}
