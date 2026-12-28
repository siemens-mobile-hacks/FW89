/* SPDX-License-Identifier: MIT */
/*
 * The phone's state and its changes, for apps: battery, memory card, playback, settings
 * (doc/architecture.md section 6, "Messaging"). A thin layer over lib/bus: the services publish
 * on its topics, the UI thread receives them, and the SDK hands them to the apps that subscribed,
 * on the UI thread, as struct fw89_event. Apps never see the bus's own messages.
 *
 * Sources: the card from storaged (BUS_TOPIC_STORAGE); playback from audiod (BUS_TOPIC_PLAYBACK);
 * the library and the queue from mediad (BUS_TOPIC_MEDIA); battery and charger from powerd
 * (BUS_TOPIC_BATTERY, doc/powerd.md); the registration, the operator and the signal from
 * services/telephony (BUS_TOPIC_TELEPHONY, telephony builds only). "ui-status batt= /
 * charging=" still overrides powerd for tests; "ui-status signal= / operator=" fakes the
 * registration; output and state of the Java host (BUS_TOPIC_JAVA, fw89/java.h).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <fw89/app.h>
#include <fw89/audio.h>
#include <fw89/media.h>

enum fw89_event_type {
	FW89_EV_BATTERY = 1,
	FW89_EV_CARD,
	FW89_EV_PLAYBACK,
	FW89_EV_SETTING, /* a fw89_sys_set() setting changed (fw89/settings.h) */
	FW89_EV_MEDIA,   /* the library or the queue changed (fw89/media.h) */
	FW89_EV_TELEPHONY, /* the registration, the operator or the signal changed (below) */
	FW89_EV_PIN,       /* the SIM's answer to fw89_telephony_pin() (below) */
	FW89_EV_CALL,      /* the call changed: dialling, alerting, incoming, active, ended (below) */
	FW89_EV_JAVA,      /* the Java host printed output or changed state (fw89/java.h) */
	FW89_EV_SMS,       /* the record u.sms.id changed, refresh the list; 0: something beside it */
	FW89_EV_PUK,       /* the SIM's answer to fw89_telephony_unblock(), in u.pin (SDK 0.73) */
	FW89_EV_SIM_CODE,  /* the SIM's answer to fw89_telephony_sim_code() (SDK 0.79) */
	FW89_EV_SENDER,    /* fw89_sender_get() has something new (SDK 0.102) */
};

#define FW89_EV_MASK(type) (1u << (type))

enum fw89_card {
	FW89_CARD_NONE,
	FW89_CARD_MOUNTED,
	FW89_CARD_FAILED
};

#define FW89_NUMBER_MAX 32

/* A number may go on with tones for after the call's answer: "5550100p12pp3#". Each p, or w, is a
   pause of three seconds. fw89_dial() takes such a number, and the contacts, the call lists and the speed
   dial keep it; everything else takes only its first fw89_number_dialled() characters. (SDK 0.88) */
static inline size_t fw89_number_dialled(const char *number) {
	return strcspn(number, "pw");
}

/* The level of a phone whose battery FW89 can't read. */
#define FW89_BATTERY_UNKNOWN 255

#define FW89_STRUCT_V_STATUS 1
struct fw89_status {
	uint8_t battery; /* percent, or FW89_BATTERY_UNKNOWN */
	bool charging;
	uint8_t card;        /* enum fw89_card; mounted at FW89_DIR_CARD (fw89/fs.h) */
	bool locked;         /* the keypad */
	bool playing;        /* something is playing (the status bar's play icon) */
	bool queued;         /* something is queued, playing or paused */
	uint16_t battery_mv; /* the battery's voltage, 0 when unknown */
	uint8_t registration; /* enum fw89_registration */
	uint8_t signal;       /* 0 to 4, the status bar's bars from the serving cell's level; 0 when nothing is served */
	char operator[17];    /* the network's name or MCC-MNC; "" when the stack is off */
	char msisdn[31];      /* the SIM's own number ("+" or "0" and digits, as EF-MSISDN keeps 30 of
	                           * them); "" when the SIM has none or it is not read yet */
};

/* The registration as services/telephony reports it (telephony/telephony.h has the same). */
enum fw89_registration {
	FW89_REG_OFF = 0,      /* no usable SIM, or the stack is not running */
	FW89_REG_SEARCHING,    /* looking for a network */
	FW89_REG_UNREGISTERED, /* a cell, but no registration */
	FW89_REG_REGISTERED,   /* registered on the home network */
	FW89_REG_ROAMING,      /* registered on another network */
	FW89_REG_PIN_REQUIRED, /* the SIM asks for its PIN: fw89_telephony_pin() */
	FW89_REG_RADIO_OFF,    /* the user turned GSM off: fw89_telephony_radio() (SDK 0.20) */
};

/* FW89_EV_PIN: how the SIM took the last PIN, or how many attempts it has when it asks. */
enum fw89_pin_result {
	FW89_PIN_OK = 0,
	FW89_PIN_WRONG,   /* tries: left, as the card says; 0 when it does not */
	FW89_PIN_BLOCKED, /* the PUK is needed */
	FW89_PIN_ERROR,   /* no verdict: the card did not answer; it may have counted a try. tries as for
	                     WRONG; the user may give the PIN again */
	FW89_PIN_ASKED,   /* the SIM asks for its PIN; tries: left */
};

/* The call, as services/telephony reports it (FW89_EV_CALL, fw89_call_get()). The same values
   as telephony/telephony.h. */
enum fw89_call_state {
	FW89_CALL_NONE = 0,
	FW89_CALL_DIALING,  /* outgoing: the number is being called */
	FW89_CALL_ALERTING, /* outgoing: the other phone rings */
	FW89_CALL_INCOMING, /* the network offers a call */
	FW89_CALL_ACTIVE,   /* connected; with a cause: ended by the network, which still plays its
	                       announcement */
	FW89_CALL_HELD,     /* connected, on hold; with a cause: why the second number dialled
	                       meanwhile wasn't reached */
	FW89_CALL_ENDED,    /* over; cause says why (a GSM 04.08 cause value, 0 when none) */
	FW89_CALL_WAITING,      /* a second caller while the first call is active */
	FW89_CALL_WAITING_HELD, /* a second caller while the first call is held */
	FW89_CALL_TWO,          /* active call with another party held */
	FW89_CALL_JOINING,      /* waiting for a BuildMPTY result */
	FW89_CALL_CONFERENCE,   /* network confirmed both legs joined */
	FW89_CALL_LOST, /* connected, but without a radio link: the phone looks for a cell to go on in,
	                   for up to half a minute (SDK 0.86) */
	FW89_CALL_DIALING_HELD, /* a second number is being called while the first call is held (0.87) */
	FW89_CALL_ALERTING_HELD, /* the second number's phone rings; the first call is held (0.87) */
};

#define FW89_STRUCT_V_CALL 1
struct fw89_call {
	uint8_t state; /* enum fw89_call_state */
	uint8_t dir;   /* 0: outgoing, 1: incoming */
	uint8_t cause;
	char number[FW89_NUMBER_MAX + 1]; /* "+" or "0-" and the digits; "" when anonymous */
};

#define FW89_STRUCT_MIN_EVENT 1 /* version 2 has sim_code; the union grew no larger */
#define FW89_STRUCT_V_EVENT 2
struct fw89_event {
	uint8_t type; /* enum fw89_event_type */
	union {
		struct {
			uint8_t percent;
			bool charging;
		} battery;
		struct {
			uint8_t state;       /* enum fw89_card */
			uint32_t generation; /* changes with every card inserted */
		} card;
		/* The playback state: on every change, every second while playing, and with error set
		   when a file couldn't be played. */
		struct fw89_playback playback;
		struct {
			int id; /* enum fw89_sys_setting */
		} setting;
		struct {
			bool library; /* a new library: read the views again; else the queue changed */
			struct fw89_now now;
		} media;
		struct {
			uint8_t registration; /* enum fw89_registration */
			uint8_t signal;
			char operator[17];
			char msisdn[31];
		} telephony;
		struct {
			uint8_t result; /* enum fw89_pin_result */
			uint8_t tries;
		} pin;
		struct {
			uint8_t op;     /* enum fw89_sim_code */
			uint8_t result; /* enum fw89_pin_result, without FW89_PIN_ASKED */
			uint8_t tries;  /* left of the code given as now, 0: unknown or none */
		} sim_code;
		struct fw89_call call;
		struct {
			uint32_t id;
		} sms;
	} u;
};

/* The call now (0), or -ENOSYS without a telephony build. */
int fw89_call_get(struct fw89_call *out);

/* Voice calls, with the same errors as fw89_telephony_pin() (-EINVAL for a bad number):
   fw89_telephony_dial() starts one, answer() takes the incoming call, reject() refuses it,
   hangup() ends the one being dialled, alerting or active, call_clear() forgets an ended call
   once it was shown, dtmf() sends digits during a call. */
int fw89_telephony_dial(const char *number);
/* Calls number as the dialler does: the call screen comes at once, a code such as "*100#" is sent
   as USSD with its answer shown over the app, and the user is told why a call can't be made.
   A number's tones (fw89_number_dialled()) follow once the call is answered.
   (SDK 0.73) */
void fw89_dial(const char *number);
int fw89_telephony_answer(void);
int fw89_telephony_reject(void);
int fw89_telephony_hangup(void);
int fw89_telephony_call_clear(void);
int fw89_telephony_hold(void);
int fw89_telephony_retrieve(void);
/* Join the active and held calls after network confirmation. */
int fw89_telephony_join(void);
int fw89_telephony_dtmf(const char *digits);

/* Gives the SIM its PIN while fw89_status.registration is FW89_REG_PIN_REQUIRED: 4 to 8 digits.
   Returns 0 when the stack took it, -ENOSYS without a telephony build, -EINVAL for a bad PIN,
   -EBUSY when the SIM asks for none; the card's answer follows as FW89_EV_PIN. */
int fw89_telephony_pin(const char *pin);
/* Gives a SIM whose PIN is blocked its PUK, 8 digits, and the PIN that takes the old one's place.
   Every wrong PUK costs a try, and after the last (usually the tenth) the SIM is unusable for
   good: call it only for what the user typed, once. The errors are fw89_telephony_pin()'s, and
   -EPERM when the PIN isn't blocked or no try is left. The answer follows as FW89_EV_PUK:
   FW89_PIN_OK, FW89_PIN_WRONG (tries: PUK tries left, 0 unknown), FW89_PIN_BLOCKED (unusable for
   good) or FW89_PIN_ERROR (tries as well). FW89_PIN_ASKED tells the tries of a SIM that is blocked. (SDK 0.73) */
int fw89_telephony_unblock(const char *puk, const char *new_pin);

/* The SIM's codes, changed by the user on a SIM that asks for nothing (SDK 0.79). */
enum fw89_sim_code {
	FW89_SIM_CHANGE_PIN = 0,
	FW89_SIM_CHANGE_PIN2,
	FW89_SIM_UNBLOCK_PIN2, /* now: PUK2, 8 digits */
	FW89_SIM_PIN_ON,       /* the SIM asks for the PIN at every start */
	FW89_SIM_PIN_OFF,
	/* Only in FW89_EV_SIM_CODE: fw89_fdn_switch() and fw89_fdn_write(). */
	FW89_SIM_FDN_ON,
	FW89_SIM_FDN_OFF,
	FW89_SIM_FDN_WRITE,
};

/* now is the code the SIM knows, next the one that takes its place (4 to 8 digits; NULL for PIN_ON
   and PIN_OFF). A wrong one costs a try, so call it only for what the user typed, once. Returns 0
   when the SIM gets it: its answer follows as FW89_EV_SIM_CODE. -EINVAL: lengths or digits. -EBUSY:
   the SIM asks for its PIN, or another code is on its way. -EPERM: the SIM would refuse it whatever
   the code (the PIN is off or on already, no try left): fw89_telephony_sim_lock() tells. -ENODEV
   without a SIM, -ENETDOWN with GSM off, -ENOSYS without a telephony build. FW89_PIN_BLOCKED for the
   PIN makes the SIM ask for its PUK, as after a start. */
int fw89_telephony_sim_code(enum fw89_sim_code op, const char *now, const char *next);

/* What the SIM last told about its codes, -1 where it has not. */
#define FW89_STRUCT_V_SIM_LOCK 1
struct fw89_sim_lock {
	int8_t pin_on; /* 1: the SIM asks for the PIN at its start */
	int8_t pin_tries, puk_tries, pin2_tries, puk2_tries; /* left; 0: blocked */
	int8_t fdn; /* 1: fixed dialling is on: calls, SMS and codes only to the SIM's own list, others
	               are refused with -EACCES, and with -EAGAIN until the list is read */
};

/* 0, or an error of fw89_telephony_sim_code(). */
int fw89_telephony_sim_lock(struct fw89_sim_lock *out);

/* The network's name, whole (fw89_status.operator has room for 16 bytes): up to 24 characters, and the
   short one, if there is one, in place of a full name of more than 18. provider: the name of the SIM's
   service provider, when it belongs below the network's (the SIM says so, or the network isn't its
   own); else "". Both "" while there is no network. FW89_EV_TELEPHONY tells a change. Returns 0, or
   -ENOSYS without a telephony build. (SDK 0.79) */
#define FW89_NETWORK_NAME 73
int fw89_network_name(char name[FW89_NETWORK_NAME], char provider[FW89_NETWORK_NAME]);

/* Fixed dialling's list on the SIM: its places, taken or free, also while it is off (SDK 0.79).
   -EAGAIN: the SIM is still being read. -ENOTSUP: it has no fixed dialling. Or -EBUSY, -ENODEV,
   -ENETDOWN and -ENOSYS as for fw89_telephony_sim_code(). */
int fw89_fdn_count(void);
#define FW89_FDN_NAME   64 /* bytes of UTF-8, the end included; a longer name is cut */
#define FW89_FDN_NUMBER 42
/* Place 1 and up: 0, or 1 when the number's end is missing and the entry allows nothing. number: "+" in
   front of an international one, digits, * and #, and ? for any digit; "" when the place is free. All
   numbers that begin with it are allowed. -EINVAL: no such place. -EIO: the SIM couldn't tell. */
int fw89_fdn_get(unsigned place, char name[FW89_FDN_NAME], char number[FW89_FDN_NUMBER]);
/* Turn it on or off, and change a place ("" as number frees it). pin2, 4 to 8 digits, is what the user
   just typed: it goes to the SIM once, and a wrong one costs a try. The SIM remembers a right one until
   it is reset, so further changes can pass NULL. After 0, FW89_EV_SIM_CODE tells the end: FW89_PIN_OK;
   FW89_PIN_WRONG and FW89_PIN_BLOCKED with PIN2's tries, after NULL without one lost: ask for PIN2; or
   FW89_PIN_ERROR, the SIM refused or didn't answer, and the list is read again.
   -EINVAL: pin2, the place or the number. -EPERM: it is so already, or PIN2 is blocked. -EBUSY: another
   change is on its way. -E2BIG: more than 20 digits. -ENAMETOOLONG: no room for the name, whose size
   the SIM sets (often 14 Latin or 11 Cyrillic letters). Or an error of fw89_fdn_count(). */
int fw89_fdn_switch(bool on, const char *pin2);
int fw89_fdn_write(unsigned place, const char *name, const char *number, const char *pin2);

/* GSM on or off, as the user chooses it (kept over restarts, like flight mode): off stops the
   radio and the search, the registration becomes FW89_REG_RADIO_OFF and calls are refused; on
   starts the search again. Returns 0 once kept, -ENOSYS without a telephony build, -ENETDOWN
   (on) when the radio can't start. (SDK 0.20) */
int fw89_telephony_radio(bool on);

/* GSM transmit (decisions D38; SDK 0.48): whether this session transmits, and why not: */
enum fw89_transmit_refusal {
	FW89_TX_ALLOWED = 0,
	FW89_TX_NO_IMEI,        /* the phone's own IMEI was not read */
	FW89_TX_NO_CALIBRATION, /* the phone's transmit calibration is missing or fails its check */
};

#define FW89_STRUCT_V_TRANSMIT 1
struct fw89_transmit {
	bool setting;    /* kept: transmit from the next start */
	bool on;         /* this session transmits */
	uint8_t refused; /* enum fw89_transmit_refusal: why on was refused at this start */
};

/* What this session does. 0, or -ENOSYS without a telephony build. */
int fw89_telephony_transmit_get(struct fw89_transmit *out);
/* Nothing switches it off any more (SDK 0.65): -ENOTSUP, or -ENOSYS without a telephony build. */
int fw89_telephony_transmit_set(bool on, struct fw89_transmit *out);

typedef void (*fw89_event_fn)(const struct fw89_event *ev, void *ctx);

/* Calls fn for every event whose type is in mask (FW89_EV_MASK bits) until the app closes or
   fw89_unsubscribe. Returns an id > 0, or -ENOMEM. */
int fw89_subscribe(fw89_app *app, unsigned mask, fw89_event_fn fn, void *ctx);
void fw89_unsubscribe(int id);

/* The state now. */
void fw89_status_get(struct fw89_status *out);
