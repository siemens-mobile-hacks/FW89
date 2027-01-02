/* SPDX-License-Identifier: MIT */
#include <pthread.h>
#include <safefile/unfinished.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned running;
static bool going_off;

bool unfinished_begin(void) {
	pthread_mutex_lock(&lock);
	bool ok = !going_off;
	running += ok;
	pthread_mutex_unlock(&lock);
	return ok;
}

void unfinished_end(void) {
	pthread_mutex_lock(&lock);
	running--;
	pthread_mutex_unlock(&lock);
}

bool unfinished_any(void) {
	pthread_mutex_lock(&lock);
	bool any = running != 0;
	pthread_mutex_unlock(&lock);
	return any;
}

bool unfinished_finish(void) {
	pthread_mutex_lock(&lock);
	going_off = true;
	pthread_mutex_unlock(&lock);
	return !unfinished_any();
}
