/* SPDX-License-Identifier: MIT */
/*
 * storaged (storaged/storaged.h): one thread waits for card-detect edges and re-probes, one
 * answers requests on the bus. The card's state is kept under one mutex; both threads publish
 * through the one endpoint, which lib/bus allows.
 */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <platform/board.h>
#include <platform/paging.h>
#include <platform/sd.h>

#include "storaged/storaged.h"

#define STACK_SIZE 8192

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct storaged_card g_card;
static struct bus *g_bus;

static const char *level(void) {
	return sd_cd_level() ? "high" : "low";
}

static void publish(uint16_t type) {
	if (g_bus)
		bus_publish(g_bus, BUS_TOPIC_STORAGE, type, &g_card, sizeof(g_card));
}

__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	fputs("storaged: ", stdout);
	vprintf(fmt, ap);
	fputc('\n', stdout);
	fflush(stdout);
	va_end(ap);
}

static void fail(int err) {
	g_card.state = STORAGED_FAILED;
	g_card.error = (int16_t)err;
	publish(STORAGED_EVT_FAILED);
}

/* Probes and mounts; g_lock held. forced: commands even with the detect saying empty. */
static void attach_probe(bool forced) {
	struct sd_info info;
	int ret = forced ? sd_probe_forced() : sd_probe();

	memset(&g_card, 0, sizeof(g_card));
	if (ret == -ENODEV) {
		/* -ENODEV: no card answered identification. The level is raw: low is a card on the
		   S65 and S66 (doc/hw/sgold-s66-card.md fact 16). */
		say("no card answered (cd %s)", level());
		return;
	}
	if (ret < 0) {
		say("card unusable %d (cd %s)", ret, level());
		fail(ret);
		return;
	}
	sd_get_info(&info);
	g_card.high_capacity = info.high_capacity;
	g_card.mmc = info.mmc;
	g_card.blocks = info.csd.blocks;
	g_card.generation = info.generation;
	g_card.clock_hz = info.clock_hz;
	say("card %lu blocks %lu MiB %s clock %lu cid %02X %s %s (cd %s)",
	        (unsigned long)info.csd.blocks, (unsigned long)(info.csd.blocks / 2048u),
	        sd_type_name(&info), (unsigned long)info.clock_hz, info.cid.mid, info.cid.oid,
	        info.cid.pnm, level());
	publish(STORAGED_EVT_INSERTED);

	ret = mount(STORAGED_DEVICE, STORAGED_MOUNTPOINT, "vfat", 0, NULL);
	if (ret < 0) {
		ret = -errno;
		say("mount failed %d", ret);
		fail(ret);
		return;
	}
	g_card.state = STORAGED_MOUNTED;
	say("mounted " STORAGED_MOUNTPOINT);
	publish(STORAGED_EVT_MOUNTED);
}

static void attach(void) {
	attach_probe(false);
}

/*
 * A RAM-boot image pages its big libraries from the payload on the card once it finds it there
 * (platform/paging.h, D89); every image calls this, flash images do nothing. Without g_lock: the
 * switch takes a second or two.
 */
static void tell_paging(void) {
	struct storaged_card card;

	storaged_get(&card);
	paging_card_attach(card.state == STORAGED_MOUNTED ? STORAGED_MOUNTPOINT "/fw89.img" : NULL);
}

/* g_lock held. why: the reason, for the log line. */
static void detach(const char *why) {
	paging_card_detach();
	if (g_card.state == STORAGED_MOUNTED) {
		if (umount2(STORAGED_MOUNTPOINT, MNT_FORCE) < 0)
			say("umount failed %d", -errno);
		say("removed " STORAGED_MOUNTPOINT " (%s)", why);
	}
	sd_release();
	memset(&g_card, 0, sizeof(g_card));
	publish(STORAGED_EVT_REMOVED);
}

/* After a card stopped answering: probes again at these seconds while none answers. */
static const unsigned int g_retry_s[] = {1, 3, 10};

/*
 * D25: any edge, either direction, means "look again". So does a card that stopped answering
 * during a transfer (sd_take_lost): it is unmounted and mounted again if it answers.
 */
static void *detect_thread(void *arg) {
	(void)arg;
	tell_paging();
	for (;;) {
		sd_wait_event(-1);
		bool lost = sd_take_lost();
		pthread_mutex_lock(&g_lock);
		if (lost)
			say("card stopped answering (cd %s)", level());
		else
			say("cd edge, level %s", level());
		bool again = false;
		if (!lost && g_card.state != STORAGED_NONE && sd_alive()) {
			say("card still there");
		} else {
			if (g_card.state != STORAGED_NONE)
				detach(lost ? "card stopped answering" : "card gone after a cd edge");
			attach();
			again = true;
		}
		pthread_mutex_unlock(&g_lock);
		for (unsigned int i = 0; lost && i < sizeof(g_retry_s) / sizeof(g_retry_s[0]); i++) {
			pthread_mutex_lock(&g_lock);
			bool none = g_card.state == STORAGED_NONE;
			pthread_mutex_unlock(&g_lock);
			if (!none)
				break;
			sleep(g_retry_s[i]);
			pthread_mutex_lock(&g_lock);
			if (g_card.state == STORAGED_NONE) {
				say("probe again after the loss (%u)", i + 1);
				attach();
			}
			pthread_mutex_unlock(&g_lock);
		}
		if (again)
			tell_paging();
	}
	return NULL;
}

static void *request_thread(void *arg) {
	struct bus_msg msg;

	(void)arg;
	for (;;) {
		if (bus_recv(g_bus, &msg, BUS_FOREVER) < 0)
			continue;
		if (msg.h.kind != BUS_K_REQUEST && msg.h.kind != BUS_K_CALL)
			continue;
		if (msg.h.type == STORAGED_REQ_STATUS) {
			struct storaged_card card;
			storaged_get(&card);
			bus_reply(g_bus, &msg, 0, &card, sizeof(card));
		} else {
			bus_reply(g_bus, &msg, -ENOSYS, NULL, 0);
		}
	}
	return NULL;
}

#ifdef FW89_SGOLD_FULL
#define WATCH_S       60u
#define WATCH_PROBE_S 20u

/* Unmounts a mounted card and probes again, the detect ignored. */
static void reprobe(void) {
	pthread_mutex_lock(&g_lock);
	if (g_card.state != STORAGED_NONE)
		detach("probe again");
	attach_probe(true);
	pthread_mutex_unlock(&g_lock);
	tell_paging();
}

/*
 * S65/S66 card bring-up (doc/hw/sgold-s66-card.md): these builds have no debug console, so for
 * WATCH_S seconds after the boot probe the controller's raw pin registers go to the log once a
 * second and, while no card is mounted, the card is probed again every WATCH_PROBE_S seconds
 * with commands sent whatever the detect says, in case it is wrong. An insertion at any time
 * is a detect edge, which probes again as usual (D25).
 */
static void *watch_thread(void *arg) {
	(void)arg;
	for (unsigned int s = 1; s <= WATCH_S; s++) {
		sleep(1);
		uint16_t regs[8], values[8];
		unsigned int n = sd_pins(regs, values, 8);
		char line[96];
		size_t len = 0;
		line[0] = 0;
		for (unsigned int i = 0; i < n && len < sizeof(line); i++)
			len += (size_t)snprintf(
			        line + len, sizeof(line) - len, " %04x=%04x", regs[i], values[i]);
		say("pins %u%s cd %s", s, n ? line : " none", level());
		if (s % WATCH_PROBE_S)
			continue;
		pthread_mutex_lock(&g_lock);
		bool none = g_card.state != STORAGED_MOUNTED;
		pthread_mutex_unlock(&g_lock);
		if (none) {
			say("probe again, detect ignored (%u s)", s);
			reprobe();
		}
	}
	return NULL;
}
#endif

static int spawn(void *(*fn)(void *)) {
	pthread_attr_t attr;
	pthread_t thread;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	int ret = pthread_create(&thread, &attr, fn, NULL);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_detach(thread);
	return -ret;
}

int storaged_start(void) {
	g_bus = bus_open(BUS_EP_STORAGED, 0);
	if (!g_bus)
		say("bus open failed %d", -errno);
	pthread_mutex_lock(&g_lock);
	attach();
	pthread_mutex_unlock(&g_lock);
	int ret = spawn(detect_thread);
	if (ret == 0 && g_bus)
		ret = spawn(request_thread);
#ifdef FW89_SGOLD_FULL
	struct platform_board_device dev;
	platform_board_device(&dev);
	if (ret == 0 && dev.has_card)
		ret = spawn(watch_thread);
#endif
	if (ret < 0)
		say("thread failed %d", ret);
	return ret;
}

void storaged_get(struct storaged_card *card) {
	pthread_mutex_lock(&g_lock);
	*card = g_card;
	if (card->state == STORAGED_MOUNTED) {
		/* An I/O error can lower the bus clock after insertion. */
		struct sd_info info;
		sd_get_info(&info);
		card->clock_hz = info.clock_hz;
	}
	pthread_mutex_unlock(&g_lock);
}
