/* SPDX-License-Identifier: MIT */
/* The Toolkit's worker and the SIM menu, over a stand-in for siegsm's stk.c. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <telephony/menu.h>

#include "../../../services/telephony/src/sms_internal.h"
#include "../../../services/telephony/src/status.h"
#include "../../../services/telephony/src/toolkit.h"

static atomic_bool due, ready = true;
static atomic_int runs, polls, working;
static atomic_bool hold;
static sem_t woken;
static void (*job)(const struct siegsm_stk_app *app);
static struct siegsm_menu card = {.count = 1, .ids = {7}, .labels = {4}, .strings = "SIM\0Info"};

int gsm_l1_sim(const uint8_t *apdu, size_t len, uint8_t *resp, size_t max) {
	(void)apdu; (void)len; (void)resp; (void)max;
	abort();
}
bool sim_up(void) { return ready; }
void telephony_status_wake(void) { sem_post(&woken); }
static char shown[32];
void telephony_sms_card_text(const char *text) { strcpy(shown, text); }
bool siegsm_stk_due(void) { return due; }
bool siegsm_stk_ready(void) { return ready; }
void siegsm_stk_run(const struct siegsm_stk_app *app, bool poll) {
	assert(++working == 1);
	while (hold)
		usleep(1000);
	due = false;
	polls += poll;
	runs++;
	if (job)
		job(app);
	working--;
}
int siegsm_menu_select(const struct siegsm_stk_app *app, uint8_t item, char text[STK_TEXT],
        uint8_t details[3]) {
	assert(++working == 1 && app->send == gsm_l1_sim && item == 7);
	strcpy(text, "Text");
	details[1] = 0x21;
	working--;
	return 0;
}
static int answered;
int siegsm_menu_done(const struct siegsm_stk_app *app, const uint8_t details[3]) {
	(void)app;
	assert(details[1] == 0x21);
	return answered++;
}

static void set_up(const struct siegsm_stk_app *app) {
	app->menu(&card);
	app->poll(5);
	app->text("Hello");
}
static void take_down(const struct siegsm_stk_app *app) {
	app->menu(NULL);
	app->poll(0);
}

/* The status thread's turn, and the worker's end. */
static int turn(void) {
	int wait = telephony_toolkit_poll();
	if (wait < 0)
		sem_wait(&woken);
	return telephony_toolkit_poll();
}

int main(void) {
	struct telephony_menu *m;
	const char *text;

	sem_init(&woken, 0, 0);
	assert(telephony_toolkit_poll() == -1 && !runs);
	assert(telephony_menu_open(&m) == -ENOENT);
	telephony_toolkit_due(NULL);
	sem_wait(&woken);

	due = true;
	job = set_up;
	hold = true;
	/* One worker, however often the card asks. */
	assert(telephony_toolkit_poll() == -1 && telephony_toolkit_poll() == -1);
	hold = false;
	sem_wait(&woken);
	int wait = telephony_toolkit_poll();
	assert(runs == 1 && !polls && wait > 4000 && wait <= 4600 && !strcmp(shown, "Hello"));
	job = NULL;

	assert(telephony_menu_open(&m) == 1);
	assert(!strcmp(telephony_menu_label(m, 0), "SIM") && !strcmp(telephony_menu_label(m, 1), "Info"));
	assert(!telephony_menu_label(m, 2) && telephony_menu_select(m, 2, &text) == -EINVAL);
	assert(!telephony_menu_select(m, 1, &text) && !strcmp(text, "Text"));
	sem_wait(&woken);
	assert(telephony_menu_select(m, 1, &text) == -EBUSY);
	telephony_menu_done(m);
	sem_wait(&woken);
	assert(answered == 1);

	/* No polls without a card in use; then the one that is due. */
	ready = false;
	assert(telephony_toolkit_poll() == -1);
	assert(telephony_menu_open(&(struct telephony_menu *){0}) == -ENOTCONN);
	ready = true;
	usleep((unsigned)telephony_toolkit_poll() * 1000u + 20000u);
	wait = turn();
	assert(runs == 2 && polls == 1 && wait > 4000 && wait <= 4600);

	/* The card's menu goes, the open one stays until it is closed. */
	due = true;
	job = take_down;
	assert(turn() == -1 && runs == 3);
	assert(!strcmp(telephony_menu_label(m, 1), "Info"));
	telephony_menu_close(m);
	assert(telephony_menu_open(&m) == -ENOENT);
	return 0;
}
