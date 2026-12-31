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

#ifdef __cplusplus
extern "C" {
#endif

#include <fw89/fs.h>

#define FW89_PHONE_NUMBER_MAX 32

/* A number may go on with tones for after the call's answer: "5550100p12pp3#". Each p, or w, is a
   pause of three seconds. fw89_call_dial() takes such a number, and the contacts, the call lists and the speed
   dial keep it; everything else takes only its first fw89_phone_number_dialed_length() characters. (SDK 0.88) */
static inline size_t fw89_phone_number_dialed_length(const char *number) {
	return strcspn(number, "pw");
}

/* The level of a phone whose battery FW89 can't read. */
#define FW89_BATTERY_UNKNOWN 255



/* The registration as services/telephony reports it (telephony/telephony.h has the same). */
enum fw89_registration {
	FW89_REG_OFF = 0,      /* no usable SIM, or the stack is not running */
	FW89_REG_SEARCHING,    /* looking for a network */
	FW89_REG_UNREGISTERED, /* a cell, but no registration */
	FW89_REG_REGISTERED,   /* registered on the home network */
	FW89_REG_ROAMING,      /* registered on another network */
	FW89_REG_PIN_REQUIRED, /* the SIM asks for its PIN: fw89_sim_enter_pin() */
	FW89_REG_RADIO_OFF,    /* the user turned GSM off: fw89_network_set_radio_enabled() (SDK 0.20) */
};

/* FW89_SYSTEM_EVENT_SIM_PIN: how the SIM took the last PIN, or how many attempts it has when it asks. */
enum fw89_pin_result {
	FW89_PIN_OK = 0,
	FW89_PIN_WRONG,   /* tries: left, as the card says; 0 when it does not */
	FW89_PIN_BLOCKED, /* the PUK is needed */
	FW89_PIN_ERROR,   /* no verdict: the card did not answer; it may have counted a try. tries as for
	                     WRONG; the user may give the PIN again */
	FW89_PIN_ASKED,   /* the SIM asks for its PIN; tries: left */
};

/* The call, as services/telephony reports it (FW89_EVENT_CALL, fw89_call_get_status()). The same values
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
	FW89_CALL_WAITING_WITH_HELD, /* a second caller while the first call is held */
	FW89_CALL_ACTIVE_AND_HELD,          /* active call with another party held */
	FW89_CALL_JOINING,      /* waiting for a BuildMPTY result */
	FW89_CALL_CONFERENCE,   /* network confirmed both legs joined */
	FW89_CALL_RECONNECTING, /* connected, but without a radio link: the phone looks for a cell to go on in,
	                   for up to half a minute (SDK 0.86) */
	FW89_CALL_DIALING_WITH_HELD, /* a second number is being called while the first call is held (0.87) */
	FW89_CALL_ALERTING_WITH_HELD, /* the second number's phone rings; the first call is held (0.87) */
};

#define FW89_STRUCT_V_CALL_STATUS 1
struct fw89_call_status {
	uint8_t state;
	bool incoming;
};

/* Public status omits the phone number. */
int fw89_call_get_status(struct fw89_call_status *out);

/* Opens the system dialler. Only the user can confirm transmission. */
void fw89_call_dial(const char *number);

/* The SIM's codes, changed by the user on a SIM that asks for nothing (SDK 0.79). */
enum fw89_sim_code {
	FW89_SIM_CHANGE_PIN = 0,
	FW89_SIM_CHANGE_PIN2,
	FW89_SIM_UNBLOCK_PIN2, /* now: PUK2, 8 digits */
	FW89_SIM_PIN_ON,       /* the SIM asks for the PIN at every start */
	FW89_SIM_PIN_OFF,
	/* Only in FW89_SYSTEM_EVENT_SIM_CODE: fw89_sim_fixed_dialing_set_enabled() and fw89_sim_fixed_dialing_set_entry(). */
	FW89_SIM_FDN_ON,
	FW89_SIM_FDN_OFF,
	FW89_SIM_FDN_WRITE,
};

/* What the SIM last told about its codes, -1 where it has not. */


/* The network's name, whole (fw89_status.operator_name has room for 16 bytes): up to 24 characters, and the
   short one, if there is one, in place of a full name of more than 18. provider: the name of the SIM's
   service provider, when it belongs below the network's (the SIM says so, or the network isn't its
   own); else "". Both "" while there is no network. FW89_EVENT_NETWORK tells a change. Returns 0, or
   -ENOSYS without a telephony build. (SDK 0.79) */
#define FW89_NETWORK_NAME 73

#define FW89_FDN_NAME   64 /* bytes of UTF-8, the end included; a longer name is cut */
#define FW89_FDN_NUMBER 42

/* GSM transmit (decisions D38; SDK 0.48): whether this session transmits, and why not: */
enum fw89_transmit_refusal {
	FW89_TX_ALLOWED = 0,
	FW89_TX_NO_IMEI,        /* the phone's own IMEI was not read */
	FW89_TX_NO_CALIBRATION, /* the phone's transmit calibration is missing or fails its check */
};



#ifdef __cplusplus
}
#endif

#include <fw89/event.h>
