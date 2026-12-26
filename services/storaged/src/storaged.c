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
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

#include <cardfat/cardfat.h>
#include <platform/board.h>
#include <platform/paging.h>
#include <platform/sd.h>

#include "storaged/storaged.h"
#include "usb_disk.h"

#define STACK_SIZE 8192

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
/* Acquire under g_lock. Only the slow paging switch keeps this after releasing
 * g_lock, so status requests stay responsive while the payload is checked. */
static pthread_mutex_t g_paging = PTHREAD_MUTEX_INITIALIZER;
static struct storaged_card g_card;
static bool g_leaving; /* STORAGED_USB or _FORMAT, but still mounted (leave) */
static struct storaged_format g_format;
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

static void mount_card(void) {
	if (mount(STORAGED_DEVICE, STORAGED_MOUNTPOINT, "vfat", 0, NULL) < 0) {
		int ret = -errno;
		say("mount failed %d", ret);
		fail(ret);
		return;
	}
	g_card.state = STORAGED_MOUNTED;
	say("mounted " STORAGED_MOUNTPOINT);
	publish(STORAGED_EVT_MOUNTED);
}

/* Everything its maker wrote into the card: no two have the same. */
static uint32_t card_id(const struct sd_info *info) {
	const struct sd_cid *c = &info->cid;
	const uint32_t parts[] = {c->mid, c->prv, c->psn, c->year, c->month, info->csd.blocks};
	uint32_t id = 2166136261u;
	for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
		id = (id ^ parts[i]) * 16777619u;
	for (const char *s = c->pnm; *s; s++)
		id = (id ^ (uint8_t)*s) * 16777619u;
	return id;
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
	g_card.id = card_id(&info);
	g_card.clock_hz = info.clock_hz;
	say("card %lu blocks %lu MiB %s clock %lu cid %02X %s %s (cd %s)",
	        (unsigned long)info.csd.blocks, (unsigned long)(info.csd.blocks / 2048u),
	        sd_type_name(&info), (unsigned long)info.clock_hz, info.cid.mid, info.cid.oid,
	        info.cid.pnm, level());
	publish(STORAGED_EVT_INSERTED);

	mount_card();
}

static void attach(void) {
	attach_probe(false);
}

/*
 * A RAM-boot image pages its big libraries from the payload on the card once it finds it there
 * (platform/paging.h, D89). Serialize the switch with detach and USB takeover.
 */
static void tell_paging(void) {
	pthread_mutex_lock(&g_lock);
	pthread_mutex_lock(&g_paging);
	bool mounted = g_card.state == STORAGED_MOUNTED;
	pthread_mutex_unlock(&g_lock);
	paging_card_attach(mounted ? STORAGED_MOUNTPOINT "/fw89.img" : NULL);
	pthread_mutex_unlock(&g_paging);
}

/* The files that keep the card here. The services and the apps are threads of this task. */
static unsigned open_files(bool log) {
	char line[160];
	unsigned n = 0;
	FILE *f = fopen("/proc/self/group/fd", "r");
	while (f && fgets(line, sizeof(line), f)) {
		const char *path = strstr(line, " " STORAGED_MOUNTPOINT "/");
		if (!path)
			continue;
		n++;
		if (log)
			say("open:%.*s", (int)strcspn(path, "\r\n"), path);
	}
	if (f)
		fclose(f);
	return n;
}

bool storaged_card_in_use(void) {
	return open_files(false) > 0;
}

/* g_lock held. Wait for any switch already in progress before deciding on writes past the file
 * system. */
static bool paging_uses_card(void) {
	struct paging_stats stats;
	pthread_mutex_lock(&g_paging);
	paging_get_stats(&stats);
	pthread_mutex_unlock(&g_paging);
	return stats.state == PAGING_CARD;
}

/* For what still reads the card when a PC or a format wants it. */
#define LEAVE_MS      3000
#define LEAVE_STEP_MS 25

/* g_lock held: the card didn't leave. */
static void still_mounted(void) {
	g_leaving = false;
	g_card.state = STORAGED_MOUNTED;
	publish(STORAGED_EVT_MOUNTED);
}

/* g_lock held, released while waiting. Takes the card from the file system: its state is STATE
 * then. An error leaves it mounted, or it is another card's now (-ENODEV). */
static int leave(uint8_t state) {
	uint32_t generation = g_card.generation;
	g_leaving = g_card.state == STORAGED_MOUNTED;
	g_card.state = state;
	if (g_leaving)
		publish(STORAGED_EVT_LEAVING);
	/* A scanner or player may still be closing its last file.
	 * Never force an unmount here: FAT would discard dirty buffers. */
	for (unsigned attempt = 0; g_leaving; attempt++) {
		if (umount2(STORAGED_MOUNTPOINT, 0) == 0)
			break;
		int err = -errno;
		if (err != -EBUSY || attempt == LEAVE_MS / LEAVE_STEP_MS) {
			open_files(true);
			still_mounted();
			return err;
		}
		pthread_mutex_unlock(&g_lock);
		nanosleep(&(struct timespec){.tv_nsec = LEAVE_STEP_MS * 1000000L}, NULL);
		pthread_mutex_lock(&g_lock);
		if (!g_leaving || g_card.generation != generation)
			return -ENODEV;
		if (paging_uses_card()) {
			still_mounted();
			return -ETXTBSY;
		}
	}
	g_leaving = false;
	publish(STORAGED_EVT_REMOVED);
	return 0;
}

#ifdef STORAGED_HAS_USB
static uint32_t usb_generation;

void usb_publish(const struct storaged_usb_status *status) {
	if (g_bus)
		bus_publish(g_bus, BUS_TOPIC_STORAGE, STORAGED_EVT_USB, status, sizeof(*status));
}

void usb_files_changed(void) {
	if (g_bus)
		bus_publish(g_bus, BUS_TOPIC_STORAGE, STORAGED_EVT_FILES, NULL, 0);
}

bool usb_card_changed(void) {
	pthread_mutex_lock(&g_lock);
	bool changed = !g_format.busy && g_card.generation != usb_generation;
	pthread_mutex_unlock(&g_lock);
	return changed;
}

static bool card_transfer(void *ctx, bool write, uint32_t lba, unsigned count, void *data) {
	(void)ctx;
	pthread_mutex_lock(&g_lock);
	bool ok = g_card.generation == usb_generation && (!write || g_card.state == STORAGED_USB);
	if (ok)
		ok = (write ? sd_write(lba, data, count) : sd_read(lba, data, count)) == 0;
	pthread_mutex_unlock(&g_lock);
	return ok;
}

static void card_release(void *ctx) {
	(void)ctx;
	pthread_mutex_lock(&g_lock);
	bool mount_again = g_card.generation == usb_generation && g_card.state == STORAGED_USB;
	if (mount_again)
		mount_card();
	pthread_mutex_unlock(&g_lock);
	if (mount_again)
		tell_paging();
}

void usb_card_open(struct usb_disk *disk) {
	pthread_mutex_lock(&g_lock);
	if (g_format.busy) {
		/* An empty slot for the PC until usb_card_changed. */
		usb_generation = g_card.generation - 1;
		disk->sectors = 0;
		pthread_mutex_unlock(&g_lock);
		return;
	}
	usb_generation = g_card.generation;
	disk->sectors = g_card.blocks;
	disk->transfer = card_transfer;
	disk->release = card_release;
	if (g_card.blocks) {
		if (paging_uses_card()) {
			say("USB card read-only: paging");
		} else {
			int err = leave(STORAGED_USB);
			if (err && err != -ENODEV && err != -ETXTBSY) {
				say("USB card read-only: unmount %d", err);
				usb_card_busy();
			}
			disk->writable = !err;
		}
	}
	pthread_mutex_unlock(&g_lock);
}
#endif

/* g_lock held. why: the reason, for the log line. */
static void detach(const char *why) {
	pthread_mutex_lock(&g_paging);
	paging_card_detach();
	pthread_mutex_unlock(&g_paging);
	if (g_card.state == STORAGED_MOUNTED || g_leaving) {
		g_leaving = false;
		if (umount2(STORAGED_MOUNTPOINT, MNT_FORCE) < 0)
			say("umount failed %d", -errno);
		say("removed " STORAGED_MOUNTPOINT " (%s)", why);
	}
	sd_release();
	memset(&g_card, 0, sizeof(g_card));
	publish(STORAGED_EVT_REMOVED);
}

static int spawn(void *(*fn)(void *), void *arg) {
	pthread_attr_t attr;
	pthread_t thread;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	int ret = pthread_create(&thread, &attr, fn, arg);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_detach(thread);
	return -ret;
}

/* --- Format --------------------------------------------------------------------------------- */

#define FORMAT_SECTORS 32u

static uint64_t ms(void) {
	struct timespec t;
	(void)clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static int format_write(void *ctx, uint32_t lba, const void *data, uint32_t count) {
	const uint32_t *generation = ctx;
	pthread_mutex_lock(&g_lock);
	/* Another card may be in the slot by now. */
	int ret = g_card.state == STORAGED_FORMAT && g_card.generation == *generation
	                  ? sd_write(lba, data, count)
	                  : -ENODEV;
	pthread_mutex_unlock(&g_lock);
	return ret;
}

static void format_progress(void *ctx, unsigned percent) {
	(void)ctx;
	pthread_mutex_lock(&g_lock);
	g_format.percent = (uint8_t)percent;
	pthread_mutex_unlock(&g_lock);
}

/* g_lock held. */
static int format_refused(void) {
	struct sd_info info;
	sd_get_info(&info);
	if (g_card.state == STORAGED_USB || paging_uses_card())
		return -EBUSY;
	if (g_card.state == STORAGED_NONE || !g_card.blocks)
		return -ENODEV;
	return info.write_protected ? -EROFS : 0;
}

static void *format_thread(void *arg) {
	void *buf = arg;
	uint64_t start = ms();
	struct cardfat fat;
	pthread_mutex_lock(&g_lock);
	uint32_t generation = g_card.generation, blocks = g_card.blocks;
	int ret = format_refused();
	if (ret == 0)
		ret = cardfat_plan(&fat, blocks, (uint32_t)time(NULL));
	if (ret == 0)
		ret = leave(STORAGED_FORMAT);
	pthread_mutex_unlock(&g_lock);
	bool ours = ret == 0;
	if (ours) {
		say("formatting FAT%u, %lu clusters of %u KiB", fat.bits, (unsigned long)fat.clusters,
		        fat.cluster / 2u);
		struct cardfat_ops ops = {&generation, format_write, format_progress};
		ret = cardfat_write(&fat, &ops, buf, FORMAT_SECTORS);
	}
	free(buf);
	if (ret)
		say("format failed %d", ret);
	else
		say("formatted %lu ms", (unsigned long)(ms() - start));
	pthread_mutex_lock(&g_lock);
	if (ours && g_card.state == STORAGED_FORMAT && g_card.generation == generation) {
		if (ret)
			fail(ret);
		else
			mount_card();
		if (!ret && g_card.state == STORAGED_FAILED)
			ret = g_card.error;
	}
	g_format = (struct storaged_format){.error = (int16_t)ret};
	pthread_mutex_unlock(&g_lock);
	tell_paging();
	return NULL;
}

int storaged_format(void) {
#ifdef STORAGED_HAS_USB
	struct storaged_usb_status usb;
	storaged_usb_get(&usb);
	if (usb.phase != STORAGED_USB_OFF && usb.phase != STORAGED_USB_DISCONNECTED)
		return -EBUSY;
#endif
	pthread_mutex_lock(&g_lock);
	int ret = g_format.busy ? -EBUSY : format_refused();
	if (ret == 0) {
		void *buf = malloc(FORMAT_SECTORS * CARDFAT_SECTOR);
		ret = buf ? spawn(format_thread, buf) : -ENOMEM;
		if (ret)
			free(buf);
		else
			g_format = (struct storaged_format){.busy = true};
	}
	pthread_mutex_unlock(&g_lock);
	return ret;
}

void storaged_format_get(struct storaged_format *out) {
	pthread_mutex_lock(&g_lock);
	*out = g_format;
	pthread_mutex_unlock(&g_lock);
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

static int space(struct storaged_space *out) {
	struct statfs st;
	if (statfs("/data", &st))
		return -errno;
	uint64_t kib = (uint64_t)st.f_bavail * st.f_bsize / 1024;
	*out = (struct storaged_space){.free_kib = kib > UINT32_MAX ? UINT32_MAX : (uint32_t)kib,
	        .read_only = st.f_fsid.val[1] == 1};
	return 0;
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
		} else if (msg.h.type == STORAGED_REQ_SPACE) {
			struct storaged_space room = {0};
			int ret = space(&room);
			bus_reply(g_bus, &msg, ret, &room, sizeof(room));
		} else if (msg.h.type == STORAGED_REQ_FORMAT) {
			bus_reply(g_bus, &msg, storaged_format(), NULL, 0);
		} else if (msg.h.type == STORAGED_REQ_FORMAT_AT) {
			struct storaged_format format;
			storaged_format_get(&format);
			bus_reply(g_bus, &msg, 0, &format, sizeof(format));
#ifdef STORAGED_HAS_USB
		} else if (msg.h.type == STORAGED_REQ_USB) {
			struct storaged_usb_status usb;
			storaged_usb_get(&usb);
			bus_reply(g_bus, &msg, 0, &usb, sizeof(usb));
		} else if (msg.h.type == STORAGED_REQ_USB_ACTION) {
			bus_reply(g_bus, &msg, storaged_usb_action(msg.data[0]), NULL, 0);
#endif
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

int storaged_start(void) {
	g_bus = bus_open(BUS_EP_STORAGED, 0);
	if (!g_bus)
		say("bus open failed %d", -errno);
	pthread_mutex_lock(&g_lock);
	attach();
	pthread_mutex_unlock(&g_lock);
	int ret = spawn(detect_thread, NULL);
	if (ret == 0 && g_bus)
		ret = spawn(request_thread, NULL);
#ifdef FW89_SGOLD_FULL
	struct platform_board_device dev;
	platform_board_device(&dev);
	if (ret == 0 && dev.has_card)
		ret = spawn(watch_thread, NULL);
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
