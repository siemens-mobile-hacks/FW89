/* SPDX-License-Identifier: MIT */
/*
 * The bus registry: endpoints, topics and message types. The numbers are stable: they are
 * append-only and never reused, so every value is written out. A message's payload layout is
 * defined next to its owner (for example services/mediad/include/mediad/msg.h); this file only
 * gives the numbers.
 *
 * Message types are grouped in blocks of 256, one per owner. A new owner takes the next free
 * block; an owner adds types inside its block. test/host/lib/test_bus.c checks that values are
 * unique and inside their owner's block.
 */
#ifndef FW89_BUS_TYPES_H
#define FW89_BUS_TYPES_H

/* clang-format off */

/* Endpoints: X(name, id, queue name). Each owns the queue "<prefix><queue name>". */
#define BUS_ENDPOINTS(X) \
	X(BUS_EP_UI,        1, "ui")        /* the UI thread, apps included */ \
	X(BUS_EP_AUDIOD,    2, "audiod")    \
	X(BUS_EP_MEDIAD,    3, "mediad")    \
	X(BUS_EP_POWERD,    4, "powerd")    \
	X(BUS_EP_SETTINGSD, 5, "settingsd") \
	X(BUS_EP_TIMED,     6, "timed")     \
	X(BUS_EP_STORAGED,  7, "storaged")  \
	X(BUS_EP_TELEPHONY, 8, "telephony") /* every FW89 build (telephony.h) */ \
	X(BUS_EP_JAVA,      9, "java")      /* javad: every FW89 build (java/java.h) */ \
	X(BUS_EP_BLUETOOTH, 10, "bluetooth") \
	/* 11-23: future services; 24-31: tests and debug tools */ \
	X(BUS_EP_TEST0,    24, "test0")     \
	X(BUS_EP_TEST1,    25, "test1")     \
	X(BUS_EP_TEST2,    26, "test2")     \
	X(BUS_EP_TEST3,    27, "test3")

/* Topics: X(name, id). Publishing on a topic sends to every endpoint subscribed to it. */
#define BUS_TOPICS(X) \
	X(BUS_TOPIC_BATTERY,  0) /* powerd: level, charger */ \
	X(BUS_TOPIC_PLAYBACK, 1) /* audiod: playing, paused, stopped, position, errors */ \
	X(BUS_TOPIC_SETTINGS, 2) /* lib/settings: SETTINGS_EVT_CHANGED */ \
	X(BUS_TOPIC_STORAGE,  3) /* storaged: card inserted, removed, mounted */ \
	X(BUS_TOPIC_MEDIA,    4) /* mediad: MEDIAD_EVT_LIBRARY, MEDIAD_EVT_NOW */ \
	X(BUS_TOPIC_TELEPHONY, 5) /* services/telephony: registration, operator, signal, PIN results */ \
	X(BUS_TOPIC_JAVA,     6) /* javad: output, the VM's state, a MIDlet's frame (java/java.h) */ \
	X(BUS_TOPIC_TIME,     7) /* the UI: the clock or the time zone changed */ \
	X(BUS_TOPIC_TEST,    31)

/*
 * Message types: X(name, value). Blocks:
 *   0x00xx lib/bus             0x01xx lib/settings       0x02xx powerd
 *   0x03xx mediad              0x04xx audiod      0x05xx decoders
 *   0x06xx storaged     0x07xx timed              0x08xx ui and the SDK
 *   0x09xx telephony           0x0Axx javad (J2ME)          0x0Bxx-0xEFxx free
 *   0xF0xx-0xFFxx tests
 */
#define BUS_TYPES(X) \
	X(BUS_REQ_PING,            0x0001) /* any endpoint may answer; payload echoed */ \
	X(SETTINGS_EVT_CHANGED,    0x0101) /* struct settings_changed (settings/settings.h) */ \
	X(POWERD_REQ_STATUS,       0x0201) /* payloads: powerd/powerd.h */ \
	X(POWERD_REQ_POWEROFF,     0x0202) \
	X(POWERD_REQ_ACTIVITY,     0x0203) \
	X(POWERD_REQ_GET,          0x0204) \
	X(POWERD_REQ_SET,          0x0205) \
	X(POWERD_REQ_INHIBIT,      0x0206) \
	X(POWERD_REQ_SWITCH_ON,    0x0207) \
	X(POWERD_REQ_FAKE,         0x0208) /* debug builds */ \
	X(POWERD_REQ_SCREEN_OFF,   0x0209) /* the backlight off now, as its timeout does */ \
	X(POWERD_REQ_RESTART,      0x020A) /* the clean switch-off, then a reset (one-way) */ \
	X(POWERD_REQ_CHARGE_DIAG,  0x020B) /* the charging diagnostics */ \
	X(POWERD_REQ_CHARGE_HISTORY, 0x020C) /* the charging state's last changes */ \
	X(POWERD_REQ_VIBRATE,      0x020D) \
	X(POWERD_REQ_UPDATE,       0x020E) /* writes a firmware update, then a reset */ \
	X(POWERD_REQ_SLIDER,       0x020F) /* the slider moved: struct powerd_req's value */ \
	X(POWERD_REQ_ALARM,        0x0210) /* an alarm rings in a phone that isn't on, or is over */ \
	X(POWERD_REQ_PATTERNS,     0x0211) /* the vibration patterns this phone offers */ \
	X(POWERD_REQ_MAIN,         0x0212) /* the idle screen is in front, or isn't any more */ \
	X(POWERD_REQ_UNSAVED,      0x0213) /* powerd's file writer to powerd: a setting wasn't saved */ \
	X(POWERD_EVT_CHARGER,      0x0240) /* BUS_TOPIC_BATTERY: platform/power.h power_charger_event */ \
	X(POWERD_EVT_BATTERY,      0x0241) /* BUS_TOPIC_BATTERY, with the rest of powerd's events */ \
	X(POWERD_EVT_SCREEN,       0x0242) \
	X(POWERD_EVT_AUTOLOCK,     0x0243) \
	X(POWERD_EVT_ALERT,        0x0244) \
	X(POWERD_EVT_MODE,         0x0245) \
	X(POWERD_EVT_SHUTDOWN,     0x0246) \
	X(POWERD_EVT_UNSAVED,      0x0247) \
	X(MEDIAD_REQ_STATUS,       0x0301) /* payloads: struct mediad_msg (mediad/msg.h) */ \
	X(MEDIAD_REQ_RESCAN,       0x0302) \
	X(MEDIAD_REQ_COUNT,        0x0303) \
	X(MEDIAD_REQ_PAGE,         0x0304) \
	X(MEDIAD_REQ_QUEUE_SET,    0x0305) \
	X(MEDIAD_REQ_QUEUE_ADD,    0x0306) \
	X(MEDIAD_REQ_QUEUE_REMOVE, 0x0307) \
	X(MEDIAD_REQ_QUEUE_CLEAR,  0x0308) \
	X(MEDIAD_REQ_QUEUE_JUMP,   0x0309) \
	X(MEDIAD_REQ_NEXT,         0x030A) \
	X(MEDIAD_REQ_PREV,         0x030B) \
	X(MEDIAD_REQ_SHUFFLE,      0x030C) \
	X(MEDIAD_REQ_REPEAT,       0x030D) \
	X(MEDIAD_REQ_NOW,          0x030E) \
	X(MEDIAD_REQ_QUEUE_SAVE,   0x030F) \
	X(MEDIAD_REQ_PLAY,         0x0310) /* resume the queue's track where it stopped */ \
	X(MEDIAD_REQ_LEGACY,       0x0311) /* the legacy encoding setting (mediad/daemon.h) */ \
	X(MEDIAD_REQ_STOP,         0x0312) /* stop where it is; MEDIAD_REQ_PLAY resumes there */ \
	X(MEDIAD_REQ_PATH,         0x0313) /* a part of the path for the next one */ \
	X(MEDIAD_REQ_PLAY_FILE,    0x0314) \
	X(MEDIAD_REQ_QUEUE_ADD_VIEW, 0x0315) /* u.query: view, parent; n: 1 for next */ \
	X(MEDIAD_EVT_LIBRARY,      0x0340) \
	X(MEDIAD_EVT_NOW,          0x0341) \
	X(AUDIOD_REQ_PATH,         0x0401) /* payloads: struct audiod_msg (audiod/audiod.h) */ \
	X(AUDIOD_REQ_OPEN,         0x0402) \
	X(AUDIOD_REQ_PLAY,         0x0403) \
	X(AUDIOD_REQ_PAUSE,        0x0404) \
	X(AUDIOD_REQ_STOP,         0x0405) \
	X(AUDIOD_REQ_SEEK,         0x0406) \
	X(AUDIOD_REQ_VOLUME,       0x0407) \
	X(AUDIOD_REQ_EQ,           0x0408) \
	X(AUDIOD_REQ_BEEP,         0x0409) \
	X(AUDIOD_REQ_STATUS,       0x040A) \
	X(AUDIOD_REQ_FOCUS,        0x040B) \
	X(AUDIOD_REQ_OPTIONS,      0x040C) \
	X(AUDIOD_REQ_TONE,         0x040D) \
	X(AUDIOD_REQ_MIDI,         0x040E) \
	X(AUDIOD_REQ_MIDI_LEVEL,   0x040F) \
	X(AUDIOD_REQ_FEED,         0x0410) \
	X(AUDIOD_REQ_CANCEL_NEXT,  0x0411) \
	X(AUDIOD_REQ_SRT,          0x0412) \
	X(AUDIOD_REQ_CAPTURE,      0x0413) \
	X(AUDIOD_REQ_CAPTURE_STOP, 0x0414) \
	X(AUDIOD_REQ_RING,         0x0415) \
	X(AUDIOD_REQ_CALL,         0x0416) \
	X(AUDIOD_EVT_STATE,        0x0440) \
	X(AUDIOD_EVT_TRACK,        0x0441) \
	X(AUDIOD_EVT_ERROR,        0x0442) \
	X(AUDIOD_EVT_END,          0x0443) \
	X(AUDIOD_EVT_VOLUME,       0x0444) /* u.value: the level a headset's own keys set */ \
	X(AUDIOD_EVT_BUTTON,       0x0445) /* u.value: the wired headset's button, enum audiod_button */ \
	X(AUDIOD_EVT_CALL,         0x0446) /* u.call: the call's loudspeaker or microphone switched */ \
	X(AUDIOD_EVT_SENDER,       0x0447) /* u.value: bt_sender_state(), from the Bluetooth worker */ \
	X(STORAGED_REQ_STATUS,     0x0601) /* payloads: struct storaged_card (storaged/storaged.h) */ \
	X(STORAGED_REQ_USB,        0x0602) /* reply: struct storaged_usb_status */ \
	X(STORAGED_REQ_USB_ACTION, 0x0603) /* uint8_t, enum storaged_usb_action; reply status 0 or -errno */ \
	X(STORAGED_REQ_FORMAT,     0x0604) /* a new file system for the card; reply status 0 (begun) or -errno */ \
	X(STORAGED_REQ_FORMAT_AT,  0x0605) /* reply: struct storaged_format */ \
	X(STORAGED_REQ_SPACE,      0x0606) /* reply: struct storaged_space */ \
	X(STORAGED_REQ_USB_UNSAVED, 0x0607) /* reply: char[STORAGED_USB_NAMES] */ \
	X(STORAGED_EVT_INSERTED,   0x0640) /* a usable card answered */ \
	X(STORAGED_EVT_MOUNTED,    0x0641) \
	X(STORAGED_EVT_REMOVED,    0x0642) /* /card is gone */ \
	X(STORAGED_EVT_FAILED,     0x0643) /* a card is in but can't be used or mounted */ \
	X(STORAGED_EVT_USB,        0x0644) /* struct storaged_usb_status */ \
	X(STORAGED_EVT_FILES,      0x0645) /* a PC changed files on the phone's own volumes */ \
	X(STORAGED_EVT_LEAVING,    0x0646) /* /card is about to go: close what is open on it */ \
	X(TIMED_EVT_CLOCK,         0x0740) /* BUS_TOPIC_TIME: struct ui_clock_moved (ui/ui.h) */ \
	X(TELEPHONY_EVT_STATUS,    0x0901) /* BUS_TOPIC_TELEPHONY: struct telephony_status (telephony/telephony.h) */ \
	X(TELEPHONY_REQ_PIN,       0x0902) /* to BUS_EP_TELEPHONY: char pin[9]; reply status 0 or -errno */ \
	X(TELEPHONY_EVT_PIN,       0x0903) /* BUS_TOPIC_TELEPHONY: struct telephony_pin_result */ \
	X(TELEPHONY_REQ_CALL,      0x0904) /* to BUS_EP_TELEPHONY: struct telephony_call_req; reply status 0 or -errno */ \
	X(TELEPHONY_EVT_CALL,      0x0905) /* BUS_TOPIC_TELEPHONY: struct telephony_call */ \
	X(TELEPHONY_REQ_RADIO,     0x0906) /* to BUS_EP_TELEPHONY: struct telephony_radio_req; reply status 0 or -errno */ \
	X(TELEPHONY_EVT_SMS,       0x0907) /* BUS_TOPIC_TELEPHONY: uint32_t changed message id */ \
	X(TELEPHONY_EVT_USSD,      0x0908) /* BUS_TOPIC_TELEPHONY: uint32_t session id */ \
	X(TELEPHONY_REQ_TRANSMIT,  0x0909) /* to BUS_EP_TELEPHONY: struct telephony_transmit_req; reply status 0 or -errno, struct telephony_transmit */ \
	X(TELEPHONY_REQ_UNBLOCK,   0x090A) /* to BUS_EP_TELEPHONY: struct telephony_unblock; reply status 0 or -errno */ \
	X(TELEPHONY_EVT_PUK,       0x090B) /* BUS_TOPIC_TELEPHONY: struct telephony_pin_result */ \
	X(TELEPHONY_EVT_TIME,      0x090C) /* BUS_TOPIC_TELEPHONY: struct telephony_time */ \
	X(TELEPHONY_REQ_SIM_CODE,  0x090D) /* to BUS_EP_TELEPHONY: struct telephony_sim_code; reply status 0 or -errno */ \
	X(TELEPHONY_EVT_SIM_CODE,  0x090E) /* BUS_TOPIC_TELEPHONY: struct telephony_sim_code_result */ \
	X(TELEPHONY_REQ_SIM_LOCK,  0x090F) /* to BUS_EP_TELEPHONY: no payload; reply status 0 or -errno, struct telephony_sim_lock */ \
	X(TELEPHONY_EVT_NETWORK,   0x0910) /* BUS_TOPIC_TELEPHONY: no payload, phone_networks() changed (fw89/system/phone.h) */ \
	X(TELEPHONY_EVT_SMS_LOST,  0x0911) /* BUS_TOPIC_TELEPHONY: no payload, a message that came couldn't be saved */ \
	X(JAVA_REQ_RUN,            0x0A01) /* to BUS_EP_JAVA: struct java_req (java/java.h); reply: status */ \
	X(JAVA_REQ_STOP,           0x0A02) /* reply once ended: status 0, -EINVAL or -ETIMEDOUT */ \
	X(JAVA_REQ_STATUS,         0x0A03) /* reply: struct java_status */ \
	X(JAVA_EVT_OUTPUT,         0x0A40) /* BUS_TOPIC_JAVA: output is waiting in javad's buffer */ \
	X(JAVA_EVT_STATE,          0x0A41) /* BUS_TOPIC_JAVA: struct java_status */ \
	X(JAVA_REQ_KEY,            0x0A04) /* to BUS_EP_JAVA, no reply: struct java_key (a key of the MIDlet's screen) */ \
	X(JAVA_EVT_FRAME,          0x0A42) /* BUS_TOPIC_JAVA: a MIDlet put a new frame in the frame buffer */ \
	X(JAVA_EVT_PROGRAMS,       0x0A43) /* BUS_TOPIC_JAVA: the list of Java programs changed (fw89/system/jars.h) */ \
	X(JAVA_EVT_LINK,           0x0A44) /* BUS_TOPIC_JAVA: the program wants something opened (java_link_take) */ \
	X(JAVA_REQ_SHOWN,          0x0A05) /* to BUS_EP_JAVA, no reply: struct java_shown (the run's screen in front or not) */ \
	X(JAVA_REQ_FRONT,          0x0A06) /* to BUS_EP_JAVA, no reply: struct java_shown (the user sees the MIDlet or not) */ \
	X(TEST_REQ_ECHO,           0xF001) \
	X(TEST_EVT_TICK,           0xF002) \
	X(TEST_CMD_NOTE,           0xF003)

/* The owner of each block, for the registry check and for logs. */
#define BUS_BLOCKS(X) \
	X(0x00, "bus")      \
	X(0x01, "settings") \
	X(0x02, "powerd")   \
	X(0x03, "mediad")   \
	X(0x04, "audiod")   \
	X(0x05, "decoders") \
	X(0x06, "storaged") \
	X(0x07, "timed")    \
	X(0x08, "ui")       \
	X(0x09, "telephony") \
	X(0x0A, "java")      \
	X(0xF0, "test")

#define BUS_ENUM_ENTRY(name, value)         name = value,
#define BUS_ENUM_ENTRY3(name, value, name_) name = value,

enum bus_endpoint {
	BUS_EP_NONE = 0,
	BUS_ENDPOINTS(BUS_ENUM_ENTRY3)
	BUS_EP_MAX = 32,
};

enum bus_topic {
	BUS_TOPICS(BUS_ENUM_ENTRY)
	BUS_TOPIC_MAX = 32,
};

enum bus_type {
	BUS_TYPES(BUS_ENUM_ENTRY)
};

#undef BUS_ENUM_ENTRY
#undef BUS_ENUM_ENTRY3

/* clang-format on */

#endif
