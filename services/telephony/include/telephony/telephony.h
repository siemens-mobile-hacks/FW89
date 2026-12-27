/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Starts the telephony stack in its own thread. Returns 0 or a negative errno. */
int telephony_start(void);
/* Connected speech only. False before startup, on hold and with the radio off. */
bool telephony_call_active(void);
/* There is a call: dialled, ringing, connected or on hold. */
bool telephony_call_live(void);

/* fw89 radio off|on (the debug console): layer 1 stopped under the running stack, the status
 * "off" and calls refused; or started again, and the stack searches for the network. 0 or a
 * negative errno (-ENOTCONN: layer 1 never started). Not kept: the setting below is the user's. */
int telephony_radio(bool on);
/* Keeps the channels of the networks used last for the next start (doc/gsm.md), if they changed. At a
 * switch-off: they change with almost every cell. */
void telephony_channels_keep(void);
/* For a switch-off: off for good, a restart of the DSP doesn't turn it on again. The network gets
 * at most detach_ms (up to 5000) to answer the detach; returns within detach_ms + 2 s whatever
 * layer 1 does: 0, or -EIO when it didn't stop. */
int telephony_radio_off(uint32_t detach_ms);
/* Layer 1 runs (the radio is on). */
bool telephony_radio_on(void);
void telephony_radio_timing(void);
/*
 * fw89 radio tx on|off (debug builds' console, a bench switch; decisions D38, amended 2026-12-21):
 * "receive_only" of the settings namespace "telephony", read at the next start. Release builds
 * always transmit. On is kept only when the phone's transmit calibration passes its check and its
 * own IMEI was read, else -EPERM and nothing changes.
 */
int telephony_transmit_user(bool on);
/* Transmitting allowed in this session (the setting and the checks at the start). */
bool telephony_transmit_on(void);

/* Why transmitting was refused: the phone's own IMEI not read, or its transmit calibration
 * missing or failing its check. */
enum telephony_transmit_refusal {
	TELEPHONY_TX_ALLOWED = 0,
	TELEPHONY_TX_NO_IMEI,
	TELEPHONY_TX_NO_CALIBRATION,
};

/* TELEPHONY_REQ_TRANSMIT: op 0 reads what this session does. The ops that switched it (Developer →
 * GSM transmit, removed 2026-12-21) answer -ENOTSUP. */
enum telephony_transmit_op {
	TELEPHONY_TX_GET = 0,
	TELEPHONY_TX_SET_OFF,
	TELEPHONY_TX_SET_ON,
};

struct telephony_transmit_req {
	uint8_t op; /* enum telephony_transmit_op */
};

struct telephony_transmit {
	uint8_t setting; /* the kept setting, for the next start */
	uint8_t on;      /* this session transmits (telephony_transmit_on()) */
	uint8_t refused; /* enum telephony_transmit_refusal: at this start */
};

/* The request's work (status.c answers it on the bus). 0 or -errno, *out filled either way. */
int telephony_transmit_request(uint8_t op, struct telephony_transmit *out);
/* fw89 telephony report: the service's counters on the console now (the heap, layer 1's
 * requests and indications, the in-process transport), ending with "telephony: l1ctl ...".
 * The service also logs it by itself after the events that matter (a failed location update or
 * GPRS attach, a lost camp, a search with no cell, a refused request or transmitter), with its
 * state line before it: "telephony: event ..." and "telephony: state ..." (telephony.c). */
void telephony_report(void);
/* fw89 telephony report SECONDS|off: the same report every SECONDS, or (0) none. 0, or -ENOTCONN
 * when the service's stack never started. */
int telephony_report_every(unsigned seconds);
/* fw89 telephony subrange up|down (E71): moves the Bright 6PLA's sub-range one step as the camp's
 * watch does, saved into EEFULL 5436 and taken at the next radio start (D130, amended
 * 2026-12-18). 0, -ERANGE at the range's end, -ENODEV without the sub-range. */
int telephony_subrange_step(int dir);
/* fw89 telephony afc learn: the AFC learning takes a sample at the next idle camp update without
 * its hold-off and conditions, written into EEFULL 5439 +0x34 as a sample is (D132): a test of that
 * write. 0, -ENODEV when the learning didn't load 5439. */
int telephony_afc_learn(void);
/* An offset added to the AFC's correction for the cell searches from now on, 0 to end it: a
   hardware test of the receiver's frequency (gsm_l1_afc_trial). 0, or -ENOTCONN without layer 1. */
int telephony_afc_trial(long offset);
/* fw89 sim atr: the SIM started now unless it is up (platform/sim's three attempts); a card that
 * answers is handed to the stack if it has none. 0 or the start's negative errno. The telephony
 * service also does this by itself every 60 s while the stack has no card. */
int telephony_sim_probe(void);

/*
 * The registration, for the UI and apps: services/telephony publishes it on
 * BUS_TOPIC_TELEPHONY as TELEPHONY_EVT_STATUS whenever it changes.
 */
/* The same values as the Osmocom port's enum l23_registration. */
enum telephony_registration {
	TELEPHONY_OFF = 0,      /* no usable SIM, or the stack is not running */
	TELEPHONY_SEARCHING,    /* looking for a network */
	TELEPHONY_UNREGISTERED, /* a cell, but no registration (limited service, or registering) */
	TELEPHONY_REGISTERED,   /* registered on the home network */
	TELEPHONY_ROAMING,      /* registered on another network */
	TELEPHONY_PIN_REQUIRED, /* the SIM asks for its PIN before anything else */
	TELEPHONY_RADIO_OFF,    /* FW89's own: the user turned GSM off (TELEPHONY_REQ_RADIO) */
};

/*
 * TELEPHONY_REQ_RADIO: GSM on or off, as the user chose it (the idle screen's Phone menu). Kept in
 * the settings namespace "telephony" (key "radio") and read at start: with GSM off layer 1 never
 * starts, the stack runs without it and the status is TELEPHONY_RADIO_OFF. The reply is 0 once
 * the choice is kept and the layer is told (it switches within a work turn), or -errno: the
 * setting could not be written, or (on) layer 1 never started.
 */
struct telephony_radio_req {
	uint8_t on;
};

/* While TELEPHONY_UNREGISTERED: why there is no registration on the cell camped on, for the UI
 * (doc/ui/README.md, "Status bar") and the dialler's answer. */
enum telephony_limit {
	TELEPHONY_LIMIT_NONE = 0,    /* not camped without a registration */
	TELEPHONY_LIMIT_REGISTERING, /* the location update goes on; none has failed yet */
	TELEPHONY_LIMIT_FAILED,      /* an update failed or was rejected: limited service */
	TELEPHONY_LIMIT_NO_TRANSMIT, /* this session doesn't transmit (D38): it can't register */
};

struct telephony_status {
	uint8_t registration; /* enum telephony_registration */
	uint8_t signal;       /* 0 (nothing) to 4 (excellent): the bars, from the serving cell's level */
	char operator[17];    /* the network's name (doc/gsm.md), else its MCC-MNC, else "" */
	char msisdn[31];      /* the SIM's own number (EF-MSISDN): "+" or "0" and the digits; "" when the SIM has none
	                       * or it is not read yet */
	uint8_t limit;        /* enum telephony_limit */
};

/* TELEPHONY_REQ_PIN (services/telephony): the PIN the user typed, 4 to 8 digits. The reply is
 * 0 (queued) or -errno (-ENOTCONN, -EINVAL, -EBUSY when the SIM asks for no PIN); the card's
 * answer follows as TELEPHONY_EVT_PIN. */
struct telephony_pin {
	char pin[9];
};

/* TELEPHONY_EVT_PIN: how the card took the last PIN (its VERIFY CHV status word, seen by the
 * L1CTL bridge), or the attempts left when the card asks for it. */
enum telephony_pin_result_code {
	TELEPHONY_PIN_OK = 0,     /* the SIM reads on; the registration follows */
	TELEPHONY_PIN_WRONG = 1,  /* try again; tries: left as the card says, 0 when it does not */
	TELEPHONY_PIN_BLOCKED = 2, /* the PUK is needed: TELEPHONY_EVT_PUK follows */
	TELEPHONY_PIN_ERROR = 3,  /* no verdict: the card did not answer; tries as for WRONG, because it
	                             may have counted one. The next entry is the user's */
	TELEPHONY_PIN_ASKED = 4   /* PIN_REQUIRED begins; tries: left. Not sent when unknown */
};

struct telephony_pin_result {
	uint8_t result; /* enum telephony_pin_result_code */
	uint8_t tries;
};

/* TELEPHONY_REQ_UNBLOCK: the PUK (8 digits) and the new PIN (4 to 8) the user typed. The reply is
 * TELEPHONY_REQ_PIN's, and -EPERM when the PIN is not blocked or no PUK try is left. The card's
 * answer follows as TELEPHONY_EVT_PUK. Nothing sends a PUK again by itself. */
struct telephony_unblock {
	char puk[9];
	char pin[9];
};

/*
 * TELEPHONY_EVT_PUK carries struct telephony_pin_result too, about the PUK: TELEPHONY_PIN_OK, the
 * PIN is the new one; _WRONG with the tries left (0 unknown); _BLOCKED, no try is left and the SIM
 * is unusable for good; _ERROR, no verdict; _ASKED when the PIN is found or becomes blocked, with
 * the tries left (0 unknown).
 */

/*
 * TELEPHONY_REQ_SIM_CODE: the SIM's codes changed by the user, on a SIM that is read and asks for
 * nothing. now is the code the SIM knows, next the one that takes its place ("" for PIN_ON and
 * PIN_OFF). Each costs a try when now is wrong, so it goes to the card once, only as the user typed
 * it. The reply is 0 (queued), -EINVAL (lengths, digits), -EBUSY (the SIM asks for its PIN, or
 * another one is on its way), -ENODEV (no SIM), -ENETDOWN (GSM off), or -EPERM: the SIM would refuse
 * it whatever the code (the PIN off or on already, no try left); telephony_sim_lock tells which.
 * After 0 one TELEPHONY_EVT_SIM_CODE follows. When the PIN's last try goes here, the registration
 * becomes PIN_REQUIRED and TELEPHONY_EVT_PUK asks, as at a start.
 */
enum telephony_sim_code_op {
	TELEPHONY_SIM_CHANGE_PIN = 0,
	TELEPHONY_SIM_CHANGE_PIN2,
	TELEPHONY_SIM_UNBLOCK_PIN2, /* now: PUK2, 8 digits */
	TELEPHONY_SIM_PIN_ON,       /* the SIM asks for the PIN at every start */
	TELEPHONY_SIM_PIN_OFF,
	/* Only in the result: telephony_fdn_switch() and telephony_fdn_write(). */
	TELEPHONY_SIM_FDN_ON,
	TELEPHONY_SIM_FDN_OFF,
	TELEPHONY_SIM_FDN_WRITE,
};

struct telephony_sim_code {
	uint8_t op; /* enum telephony_sim_code_op */
	char now[9], next[9];
};

struct telephony_sim_code_result {
	uint8_t op;     /* enum telephony_sim_code_op */
	uint8_t result; /* enum telephony_pin_result_code, _ASKED never */
	uint8_t tries;  /* left of the code in now, 0 unknown or none */
};

/* TELEPHONY_REQ_SIM_LOCK: what the card last told, -1 where it has not. */
struct telephony_sim_lock {
	int8_t pin_on; /* 1: the SIM asks for the PIN at its start */
	int8_t pin_tries, puk_tries, pin2_tries, puk2_tries;
	int8_t fdn; /* 1: fixed dialling is on, only the numbers of the SIM's list pass */
};

/* fw89_network_name(): the names of the TELEPHONY_EVT_STATUS published last, whole. A change of theirs
 * publishes the status again. Any thread. */
#define TELEPHONY_NETWORK_NAME 73
int telephony_network_name(char name[TELEPHONY_NETWORK_NAME], char provider[TELEPHONY_NETWORK_NAME]);

/* Fixed dialling's list on the SIM and its switch, from any thread: fw89_fdn_count() and the others in
 * fw89/bus.h. The results are TELEPHONY_EVT_SIM_CODE. */
#define TELEPHONY_FDN_NAME   64
#define TELEPHONY_FDN_NUMBER 42
int telephony_fdn_count(void);
int telephony_fdn_get(unsigned place, char name[TELEPHONY_FDN_NAME], char number[TELEPHONY_FDN_NUMBER]);
int telephony_fdn_switch(bool on, const char *pin2);
int telephony_fdn_write(unsigned place, const char *name, const char *number, const char *pin2);

/* A code that TS 22.030 6.6.2 gives the phone for the SIM's PINs (**04, **042, **05, **052),
 * complete or not: it holds a PIN and never leaves the phone, neither as USSD nor as a call. */
static inline bool telephony_sim_code_text(const char *text) {
	return !strncmp(text, "**04", 4) || !strncmp(text, "**05", 4);
}

/* TELEPHONY_EVT_TIME: the time and the zone as the network told them, not judged. */
struct telephony_time {
	int64_t utc;     /* seconds since 1970 at mono_ms */
	int64_t mono_ms; /* CLOCK_MONOTONIC when the message came */
	int16_t zone_min; /* local time less UTC, daylight saving included */
	uint8_t has_utc, has_zone;
};

/* TELEPHONY_REQ_CALL: what to do with a call. text is the number to dial or the DTMF digits.
 * The reply is 0 (queued for the stack) or -errno (-ENOTCONN when the stack is not running,
 * -EINVAL for a bad number); the call's progress follows as TELEPHONY_EVT_CALL. */
enum telephony_call_op {
	TELEPHONY_CALL_DIAL = 0,
	TELEPHONY_CALL_ANSWER,  /* the incoming call */
	TELEPHONY_CALL_HANGUP,  /* the call being dialled, alerting or active */
	TELEPHONY_CALL_REJECT,  /* the incoming call */
	TELEPHONY_CALL_CLEAR,   /* the UI showed how the call ended: back to TELEPHONY_CALL_NONE */
	TELEPHONY_CALL_DTMF,
	TELEPHONY_CALL_HOLD,
	TELEPHONY_CALL_RETRIEVE,
	TELEPHONY_CALL_JOIN,
};

#define TELEPHONY_NUMBER_MAX 32

struct telephony_call_req {
	uint8_t op; /* enum telephony_call_op */
	char text[TELEPHONY_NUMBER_MAX + 1];
};

/* The call as the stack reports it (TELEPHONY_EVT_CALL whenever it changes). */
enum telephony_call_state {
	TELEPHONY_CALL_NONE = 0,
	TELEPHONY_CALL_DIALING,  /* outgoing: the number is being called */
	TELEPHONY_CALL_ALERTING, /* outgoing: the other phone rings */
	TELEPHONY_CALL_INCOMING, /* the network offers a call */
	TELEPHONY_CALL_ACTIVE,   /* connected; the UI counts the time from this event. With a cause:
	                          * the network ended the call and plays its announcement */
	TELEPHONY_CALL_HELD,     /* connected, on hold; with a cause: why the second number dialled
	                          * meanwhile wasn't reached */
	TELEPHONY_CALL_ENDED,    /* over; cause says why, the UI clears it when it showed it */
	TELEPHONY_CALL_WAITING,      /* a second caller while the first call is active */
	TELEPHONY_CALL_WAITING_HELD, /* a second caller while the first call is held */
	TELEPHONY_CALL_TWO,          /* active call with another party held */
	TELEPHONY_CALL_JOINING,      /* waiting for a BuildMPTY result */
	TELEPHONY_CALL_CONFERENCE,   /* network confirmed both legs joined */
	TELEPHONY_CALL_LOST, /* the radio link failed; ACTIVE, HELD, TWO or CONFERENCE again once it is
	                      * re-established, else ENDED */
	TELEPHONY_CALL_DIALING_HELD, /* a second number is being called while the first call is held */
	TELEPHONY_CALL_ALERTING_HELD, /* the second number's phone rings; the first call is held */
};

struct telephony_call {
	uint8_t state; /* enum telephony_call_state */
	uint8_t dir;   /* 0: outgoing, 1: incoming */
	uint8_t cause; /* of an ended call: the GSM 04.08 cause value, 0 when none */
	char number[TELEPHONY_NUMBER_MAX + 1]; /* "+" or "0-" and the digits; "" when anonymous */
	uint8_t inband;                        /* ALERTING, ALERTING_HELD: the network sends the ringing tone itself */
};

/* The registration now. Returns 0, or -ENOTCONN when the stack is not running. */
int telephony_status(struct telephony_status *out);
