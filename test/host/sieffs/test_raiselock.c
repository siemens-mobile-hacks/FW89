/* SPDX-License-Identifier: MIT */
/*
 * The lock of the FAT and sieffs volumes (os/nuttx/patches/0043): threads take, wait for and give back
 * three locks in random orders, and change each other's priority meanwhile. After each step every
 * thread must run at the highest priority of its own and of those that wait for it, through the locks
 * that these hold as well, and at its own when nobody waits.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

#include <nuttx/fs/raiselock.h>

#define THREADS 6
#define LOCKS   3
#define CHECK(x)                                                             \
	do {                                                                     \
		if (!(x)) {                                                          \
			fprintf(stderr, "%s:%d: step %u: %s\n", __FILE__, __LINE__, step, #x); \
			abort();                                                         \
		}                                                                    \
	} while (0)

static struct tcb_s threads[THREADS + 1];
static int own[THREADS + 1];
static struct raiselock_s locks[LOCKS];
static pid_t running;
static jmp_buf asleep;
static unsigned step;

pid_t nxsched_gettid(void) {
	return running;
}

struct tcb_s *nxsched_get_tcb(pid_t pid) {
	return threads + (pid ? pid : running);
}

static void enqueue(mutex_t *m, struct tcb_s *t) {
	struct tcb_s **at = &m->sem.waitlist.head;
	while (*at && (*at)->sched_priority >= t->sched_priority)
		at = &(*at)->next;
	t->next = *at;
	*at = t;
}

static mutex_t *waited(struct tcb_s *t) {
	for (int i = 0; i < LOCKS; i++)
		if (t->waitobj == &locks[i].mutex.sem)
			return &locks[i].mutex;
	return NULL;
}

static void dequeue(mutex_t *m, struct tcb_s *t) {
	struct tcb_s **at = &m->sem.waitlist.head;
	while (*at != t)
		at = &(*at)->next;
	*at = t->next;
}

int nxsched_get_param(pid_t pid, struct sched_param *p) {
	p->sched_priority = nxsched_get_tcb(pid)->sched_priority;
	return 0;
}

int nxsched_set_param(pid_t pid, const struct sched_param *p) {
	struct tcb_s *t = nxsched_get_tcb(pid);
	mutex_t *m = waited(t);
	if (m)
		dequeue(m, t);
	t->sched_priority = p->sched_priority;
	if (m)
		enqueue(m, t);
	return 0;
}

int nxmutex_trylock(mutex_t *m) {
	if (m->sem.holder)
		return -EAGAIN;
	m->sem.holder = running;
	return 0;
}

int nxmutex_lock(mutex_t *m) {
	if (!nxmutex_trylock(m))
		return 0;
	threads[running].waitobj = &m->sem;
	enqueue(m, threads + running);
	longjmp(asleep, 1);
}

/* As the kernel: the most urgent waiter holds it at once. */
int nxmutex_unlock(mutex_t *m) {
	struct tcb_s *t = m->sem.waitlist.head;
	CHECK(m->sem.holder == running);
	m->sem.holder = t ? (pid_t)(t - threads) : 0;
	if (t) {
		m->sem.waitlist.head = t->next;
		t->waitobj = NULL;
	}
	return 0;
}

static int needed(pid_t pid) {
	int p = own[pid];
	for (int i = 0; i < LOCKS; i++)
		if (locks[i].mutex.sem.holder == pid)
			for (struct tcb_s *t = locks[i].mutex.sem.waitlist.head; t; t = t->next)
				p = needed((pid_t)(t - threads)) > p ? needed((pid_t)(t - threads)) : p;
	return p;
}

static void check(void) {
	for (pid_t t = 1; t <= THREADS; t++) {
		if (threads[t].sched_priority != needed(t))
			fprintf(stderr, "thread %d at %d, needs %d\n", (int)t, threads[t].sched_priority, needed(t));
		CHECK(threads[t].sched_priority == needed(t));
	}
}

static void take(pid_t t, int lock) {
	running = t;
	if (!setjmp(asleep))
		CHECK(!raiselock_lock(&locks[lock]));
}

static void give(pid_t t, int lock) {
	running = t;
	raiselock_unlock(&locks[lock]);
}

static void starts_at(pid_t t, int priority) {
	threads[t].sched_priority = own[t] = priority;
}

/* The phone's case: the UI waits for the scan, and a copy that waits for another volume follows. */
static void test_named(void) {
	enum { SCAN = 1, COPY, UI, SOUND };
	enum { CARD, DATA };
	starts_at(SCAN, 20);
	starts_at(COPY, 80);
	starts_at(UI, 100);
	starts_at(SOUND, 160);
	take(SCAN, CARD);
	take(COPY, DATA);
	take(COPY, CARD);
	CHECK(threads[SCAN].sched_priority == 80);
	take(UI, DATA);
	CHECK(threads[COPY].sched_priority == 100 && threads[SCAN].sched_priority == 100);
	take(SOUND, CARD);
	CHECK(threads[SCAN].sched_priority == 160 && threads[COPY].sched_priority == 100);
	give(SCAN, CARD);
	CHECK(threads[SCAN].sched_priority == 20);
	give(SOUND, CARD);
	give(COPY, CARD);
	CHECK(threads[COPY].sched_priority == 100);
	give(COPY, DATA);
	CHECK(threads[COPY].sched_priority == 80);
	give(UI, DATA);
	check();
}

int main(void) {
	for (int i = 0; i < LOCKS; i++)
		raiselock_init(&locks[i]);
	test_named();
	srand(1);
	for (pid_t t = 1; t <= THREADS; t++)
		starts_at(t, 10 * t);
	for (step = 1; step < 300000; step++) {
		pid_t t = 1 + rand() % THREADS;
		int lock = rand() % LOCKS;
		if (threads[t].waitobj)
			continue;
		if (locks[lock].mutex.sem.holder == t) {
			give(t, lock);
		} else {
			int highest = -1;
			for (int i = 0; i < LOCKS; i++)
				if (locks[i].mutex.sem.holder == t)
					highest = i;
			if (lock > highest) /* in one order, so that no two wait for each other */
				take(t, lock);
			else if (rand() % 8 == 0 && threads[t].sched_priority == own[t]) {
				/* A thread gets another priority of its own. */
				struct sched_param p = {.sched_priority = own[t] = 1 + rand() % 200};
				running = 1;
				int before = threads[t].sched_priority;
				if (own[t] > before)
					nxsched_set_param(t, &p);
				else
					own[t] = before;
			}
		}
		check();
	}
	/* One that is raised gets another priority of its own from outside, which stays. */
	for (int i = 0; i < LOCKS; i++)
		while (locks[i].mutex.sem.holder)
			give(locks[i].mutex.sem.holder, i);
	starts_at(1, 60);
	starts_at(2, 100);
	take(1, 0);
	take(2, 0);
	CHECK(threads[1].sched_priority == 100);
	own[1] = 219;
	nxsched_set_param(1, &(struct sched_param){.sched_priority = 219});
	give(1, 0);
	CHECK(threads[1].sched_priority == 219);
	give(2, 0);
	for (int i = 0; i < LOCKS; i++)
		raiselock_destroy(&locks[i]);
	puts("raiselock ok");
	return 0;
}
