/* SPDX-License-Identifier: MIT */
/*
 * FW89's init task (CONFIG_INIT_ENTRYPOINT). It prints its banner, checks lib/bus on the target's
 * message queues with a call between two threads, and starts the services and the UI
 * (doc/architecture.md section 5, step 8). Then it idles; debug builds read debug commands from the
 * console instead (debug_cmd.h).
 *
 * It also boots the DSP (platform/dsp.h); a refused stream is logged and the rest goes on. Before
 * the bus check it starts storaged, which mounts the memory card at /card and logs
 * "storaged: ..." lines (storaged/storaged.h). After the bus check it starts powerd
 * (powerd/powerd.h), which brings the display up and decides the start mode. The UI starts next,
 * with the boot screen (or, in charge-only mode, the charging screen; the rest of the start then
 * waits on its own thread until END is held, and the debug console runs meanwhile). The rest: the
 * DSP, audiod (services/audiod), then mediad (services/mediad: the library of /card and
 * /data/music, the play queue); then ui_started() closes the boot screen.
 *
 * Serial lines, matched by test/emu/nuttx_nsh.py and test/emu/dsp_test.py:
 *   fw89_main: start board=<board> build=<release|debug>
 *   fw89_main: bus OK
 *   fw89_main: bus FAIL <step> <errno>
 *   fw89_main: midp <k> KiB in /rom | midp FAIL <-errno>   (builds with Java: the image's MIDP
 *              classes, JAVA_MIDP_JAR, on the board's read-only /rom; D68)
 *   fw89_main: javad <0|-errno>
 *   fw89_main: powerd <0 normal|1 charge|-errno>
 *   fw89_main: dsp <0|-errno|deferred>
 *   fw89_main: audiod <0|-errno>
 *   fw89_main: mediad <0|-errno>
 *   fw89_main: ui <0|-errno>   (ui_start's result, printed once the start is done; in charge-only
 *                               mode right after powerd's line)
 * Telephony builds (FW89_TELEPHONY) then start services/telephony.
 */
#include <errno.h>
#include <platform/sgold_sim.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <bus/bus.h>
#include <ui/ui.h>
#include <ui/port.h>
#include <platform/accessory.h>
#include <platform/board.h>
#include <platform/dsp.h>
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
#include <platform/sgold_storage.h>
#endif
#include <obexd/obexd.h>
#include <powerd/powerd.h>
#include <storaged/storaged.h>
#ifdef FW89_JAVA
#include <java/java.h>
#endif

#include "audiod/service.h"
#include "mediad/daemon.h"
#include "mediad/folder.h"
#ifdef FW89_BLUETOOTH
#include <audiod/headset.h>
#include <audiod/feed.h>
#include <tags/tags.h>
#include <bluetooth/service.h>
#include <bluetooth/audio.h>
#include <audiod/audiod.h>
#endif

#include "debug_cmd.h"

/* The DSP stream loader and audiod_start() run here after charge-only mode. */
#define REST_STACK_SIZE 16384

#ifdef FW89_TELEPHONY
#include <telephony/telephony.h>
#endif

#ifdef FW89_DEBUG
#define BUILD_TYPE "debug"
#else
#define BUILD_TYPE "release"
#endif

int fw89_main(int argc, char *argv[]);

/* Answers one TEST_REQ_ECHO call with its payload. */
static void *echo_server(void *arg) {
	struct bus *b = arg;
	struct bus_msg msg;
	int n = bus_recv(b, &msg, 5000);

	if (n >= 0 && msg.h.type == TEST_REQ_ECHO)
		bus_reply(b, &msg, 0, msg.data, (size_t)n);
	return NULL;
}

static int bus_fail(const char *step, int err) {
	printf("fw89_main: bus FAIL %s %d\n", step, err < 0 ? -err : err);
	return -1;
}

static int bus_check(void) {
	struct bus *client = bus_open(BUS_EP_TEST0, 0);
	struct bus *server = bus_open(BUS_EP_TEST1, 0);
	uint8_t payload[BUS_PAYLOAD_MAX];
	struct bus_msg reply;
	pthread_t thread;
	int ret = -1, n;

	if (!client || !server) {
		bus_fail("open", errno);
		goto out;
	}
	for (size_t i = 0; i < sizeof(payload); i++)
		payload[i] = (uint8_t)(i * 7 + 1);
	if ((n = pthread_create(&thread, NULL, echo_server, server)) != 0) {
		bus_fail("thread", n);
		goto out;
	}
	n = bus_call(client, BUS_EP_TEST1, TEST_REQ_ECHO, payload, sizeof(payload), &reply, 5000);
	pthread_join(thread, NULL);
	if (n < 0)
		bus_fail("call", n);
	else if (n != (int)sizeof(payload) || reply.h.status != 0 ||
	         memcmp(reply.data, payload, sizeof(payload)) != 0)
		bus_fail("reply", EBADMSG);
	else
		ret = 0;
out:
	if (client)
		bus_close(client);
	if (server)
		bus_close(server);
	return ret;
}

#if defined(FW89_TELEPHONY) && defined(FW89_DEBUG)
static bool debug_call_active(void) {
	return debug_audio_call() || telephony_call_active();
}
#endif

#ifdef FW89_BLUETOOTH
static void speaker_state(uint32_t track, uint8_t state) {
	bt_sender_output(track, state == AUDIOD_PLAYING ? BT_OUTPUT_PLAYING :
	        state == AUDIOD_PAUSED ? BT_OUTPUT_PAUSED : BT_OUTPUT_STOPPED);
}
#endif

static void start_audiod(void) {
	struct audiod_config cfg;
	int err = audiod_platform_config(&cfg);

#ifdef FW89_TELEPHONY
#ifdef FW89_DEBUG
	cfg.call_active = debug_call_active;
#else
	cfg.call_active = telephony_call_active;
#endif
	cfg.call_live = telephony_call_live;
#endif
#ifdef FW89_BLUETOOTH
	cfg.sink_returns = audiod_headset_returns;
	cfg.volume = bt_volume_level;
	cfg.state = speaker_state;
#endif
	if (!err)
		err = audiod_start(&cfg);
	printf("fw89_main: audiod %d\n", err);
	fflush(stdout);
}

/* Below the UI (100): a scan never delays a key. */
#define MEDIAD_PRIORITY 90

static bool card_away(void) {
	struct storaged_card card;
	storaged_get(&card);
	return card.state == STORAGED_USB;
}

static bool ui_busy(void) {
	return ui_port_busy(100);
}

static void start_mediad(void) {
	struct mediad_daemon_config cfg = {
	        .roots = {
	                MEDIAD_ROOT_CARD,
	                MEDIAD_ROOT_DATA, MEDIAD_ROOT_SOUNDS},
	        .cache_dir = MEDIAD_CACHE_DIR,
	        .playlist_dir = MEDIAD_PLAYLIST_DIR,
	        .priority = MEDIAD_PRIORITY,
	        .card_away = card_away,
	        .card_in_use = storaged_card_in_use,
	        .ui_busy = ui_busy,
	};
	ui_cover_sizes(cfg.thumb_sizes, &cfg.thumb_bg);
	printf("fw89_main: mediad %d\n", mediad_start(&cfg));
	fflush(stdout);
}

#ifdef FW89_BLUETOOTH
/* AVRCP runs on the H4 thread. Queue controls without waiting for the player. */
static struct bus *media_bus(void) {
	static struct bus *bus;
	if (!bus)
		bus = bus_open(BUS_EP_BLUETOOTH, 1);
	return bus;
}

/* A live feed owns only its own track. Ending it lets audiod drain the last
 * packet and cannot stop another app that has already replaced the feed. */
static int speaker_write(unsigned rate, unsigned channels, const int16_t *pcm, size_t frames) {
	static struct audiod_feed *feed;
	if (!rate) {
		if (feed) {
			audiod_feed_end(feed);
			audiod_feed_unref(feed);
			feed = NULL;
		}
		return 0;
	}
	if (feed)
		return audiod_feed_put(feed, NULL, 0, pcm, frames * channels * 2);

	struct bus *bus = media_bus();
	if (!bus)
		return -ENODEV;
	struct audiod_feed_info info = {
	        .format = TAGS_FMT_WAV, .channels = (uint8_t)channels, .sample_rate = rate};
	feed = audiod_feed_create(AUDIOD_FEED_BACK + 32768, &info);
	if (!feed)
		return -ENOMEM;
	uint8_t header[44];
	audiod_feed_pcm_header(header, rate, channels);
	audiod_feed_put(feed, header, sizeof(header), pcm, frames * channels * 2);
	struct audiod_msg m = {.u.feed = {.feed = (uintptr_t)feed, .play = 1}};
	struct audiod_status st;
	int rc = audiod_client_call(bus, AUDIOD_REQ_FEED, &m, sizeof(m.u.feed), &st, 1000);
	if (rc) {
		printf("bluetooth: speaker feed error %d\n", rc);
		audiod_feed_abort(feed);
		audiod_feed_unref(feed);
		feed = NULL;
		return -EPIPE;
	}
	bt_sender_took(st.track);
	printf("bluetooth: speaker SBC rate=%u channels=%u\n", rate, channels);
	return 0;
}

static void sender_changed(void) {
	struct bus *bus = media_bus();
	uint32_t state = (uint32_t)bt_sender_state();
	if (bus)
		bus_publish(bus, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_SENDER, &state, sizeof(state));
}

static int media_volume(unsigned level) {
	struct bus *bus = media_bus();
	struct audiod_msg m = {.u.volume = {.level = (int)level, .remote = 1}};
	return bus ? bus_send(bus, BUS_EP_AUDIOD, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume)) : -1;
}

static unsigned media_song_count(void) {
	return mediad_song_count();
}

static bool media_song(struct bt_song *out) {
	static struct mediad_song song; /* off the radio thread's stack */
	struct mediad_place place;
	if (!mediad_song_now(&song, &place))
		return false;
	bool placed = place.pos != MDX_NONE;
	*out = (struct bt_song){.title = song.title, .artist = song.artist, .album = song.album,
	        .genre = song.genre, .duration_ms = song.duration_ms, .place = placed ? place.pos + 1 : 0,
	        .songs = placed ? place.len : 0};
	return true;
}

static const struct bt_songs media_songs = {media_song_count, media_song};

static int media_button(enum bt_media_key key) {
	struct bus *bus = media_bus();
	if (!bus)
		return -1;
	switch (key) {
	case BT_NEXT: case BT_PREVIOUS:
		return bus_send(bus, BUS_EP_MEDIAD, key == BT_NEXT ? MEDIAD_REQ_NEXT : MEDIAD_REQ_PREV, NULL, 0);
	case BT_VOLUME_UP: case BT_VOLUME_DOWN: {
		struct audiod_msg m = {.u.volume = {.level = -1, .delta = key == BT_VOLUME_UP ? 1 : -1, .remote = 1}};
		return bus_send(bus, BUS_EP_AUDIOD, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume));
	}
	default:
		return bus_send(bus, BUS_EP_AUDIOD, key == BT_PLAY ? AUDIOD_REQ_PLAY :
		        key == BT_PAUSE ? AUDIOD_REQ_PAUSE : AUDIOD_REQ_STOP, NULL, 0);
	}
}
#endif

static void start_sound(void) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	/* Preserve the cable clock and keypad setup until sound is requested. */
	puts("fw89_main: dsp deferred");
	start_audiod();
#else
	int dsp = dsp_init();
	printf("fw89_main: dsp %d\n", dsp);
	fflush(stdout);
	if (!dsp)
		start_audiod();
#endif
#ifdef FW89_SGOLD_FULL
	accessory_init(); /* audiod's elsewhere */
#endif
}

static void start_rest(void) {
	start_mediad();
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	sgold_sim_start();
#endif
#ifdef FW89_BLUETOOTH
	bt_media_handler(media_button);
	bt_volume_handler(media_volume);
	bt_song_handler(&media_songs);
#ifdef FW89_SGOLD_FULL
	bt_speaker_handler(speaker_write, true);
#else
	bt_speaker_handler(speaker_write, false);
#endif
	bt_sender_handler(sender_changed);
	bluetooth_restore();
#endif
}

#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
/* Started by the charger or the RTC's alarm: an alarm needs the sound, and only the user's yes the
   rest (doc/powerd.md, "Start modes"). */
static void *start_later(void *arg) {
	(void)arg;
	powerd_wait_sound();
	start_sound();
	powerd_wait_normal();
	start_rest();
	ui_started();
#ifdef FW89_TELEPHONY
	telephony_start();
#endif
	return NULL;
}

#endif

int fw89_main(int argc, char *argv[]) {
	(void)argc;
	(void)argv;

	printf("fw89_main: start board=%s build=%s\n", platform_board_name(), BUILD_TYPE);
	fflush(stdout);
#ifndef FW89_SGOLD_FULL
	storaged_start();
#endif
	if (bus_check() == 0)
		printf("fw89_main: bus OK\n");
	fflush(stdout);
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	/* No clients of internal storage while the setup screen owns the device. */
	enum fw89_storage_state state = fw89_storage_state();
	if (state != FW89_STORAGE_STOCK && state != FW89_STORAGE_POOLED && state != FW89_STORAGE_RAM) {
		printf("fw89_main: storage setup %d\n", state);
		printf("fw89_main: powerd %d\n", powerd_start_setup());
		printf("fw89_main: setup UI %d\n", ui_start());
		fflush(stdout);
		for (;;)
			pause();
	}
#endif
#ifdef FW89_JAVA
#ifndef FW89_JAVA_PACKAGE
	struct stat midp;
	if (stat(JAVA_MIDP_JAR, &midp) == 0)
		printf("fw89_main: midp %lu KiB in " JAVA_MIDP_DIR "\n", (unsigned long)(midp.st_size >> 10));
	else
		printf("fw89_main: midp FAIL %d\n", -errno);
#endif
	printf("fw89_main: javad %d\n", javad_start());
	fflush(stdout);
#endif
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
	int mode = powerd_start();
	printf("fw89_main: powerd %d\n", mode);
#endif
	fflush(stdout);
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
	if (mode == POWERD_MODE_CHARGE || mode == POWERD_MODE_ALARM) {
		printf("fw89_main: ui %d\n", ui_start());
		fflush(stdout);
#ifdef FW89_SGOLD_FULL
		storaged_start();
#endif
		pthread_attr_t attr;
		pthread_t th;
		pthread_attr_init(&attr);
		pthread_attr_setstacksize(&attr, REST_STACK_SIZE);
		int ret = pthread_create(&th, &attr, start_later, NULL);
		pthread_attr_destroy(&attr);
		if (ret == 0)
			pthread_detach(th);
		else
			printf("fw89_main: start thread %d\n", -ret);
	} else
#endif
	{
		int ui = ui_start();
#ifdef FW89_SGOLD_FULL
		/* The S66 card is behind the display bridge, which ui_start brings up. */
		storaged_start();
#endif
		start_sound();
		start_rest();
		ui_started();
		printf("fw89_main: ui %d\n", ui);
		fflush(stdout);
#ifdef FW89_TELEPHONY
		telephony_start();
#endif
	}
#ifndef FW89_RAMBOOT
	storaged_usb_start();
#endif
	int obex = obexd_init(platform_board_name());
	if (obex < 0)
		printf("fw89_main: obexd %d\n", obex);
#ifdef FW89_DEBUG
#ifndef FW89_SGOLD_FULL
	tone_keys_start();
#endif
	debug_cmd_loop();
#else
	if (obex == 0)
		obexd_start_thread();
#endif
	for (;;)
		pause();
	return 0;
}
