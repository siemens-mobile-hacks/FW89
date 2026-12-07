/* SPDX-License-Identifier: MIT */
/*
 * GSM layer 1 as the upper layers see it: a small set of messages over two queues. The thread
 * side (gsm_l1_start(), gsm_l1_request(), gsm_l1_work()) runs in the telephony task; the frame
 * scheduler behind it runs from the TPU frame interrupt and drives the RF chip, the DSP's GSM
 * firmware and the AFC (doc/hw/gsm-l1*.md). One user: services/telephony.
 *
 * The channel, block and frame vocabulary is L1CTL's (OsmocomBB l1ctl_proto.h), so that the
 * bridge to OsmocomBB's layer23 is a translation and not a conversion.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GSM_L1_BLOCK_BYTES 23u
#define GSM_L1_PM_MAX      12u /* measurements in one PM_IND */
#define GSM_L1_NEIGH_MAX   12u /* neighbour cells in one NEIGH_PM_REQ */
#define GSM_L1_KEY_BYTES   16u
#define GSM_L1_QUEUE_DEPTH 16u /* requests waiting for the scheduler */

/* Bands, in the order of the RF scan table (hal/rf.h). */
enum gsm_l1_band {
	GSM_L1_BAND_GSM900 = 0,
	GSM_L1_BAND_DCS1800 = 1,
	GSM_L1_BAND_PCS1900 = 2,
	GSM_L1_BAND_GSM850 = 3,
};
#define GSM_L1_BAND_ANY 0xFFu /* a power scan over all bands */

/* CCCH mode, as L1CTL_CCCH_MODE_*: no CCCH, non-combined, or combined with SDCCH/4. */
enum gsm_l1_ccch_mode {
	GSM_L1_CCCH_NONE = 0,
	GSM_L1_CCCH_NON_COMBINED = 1,
	GSM_L1_CCCH_COMBINED = 2,
};

/* chan_nr as L1CTL has it (the 08.58 channel numbers on timeslot 0): BCCH, CCCH (PCH + AGCH),
 * SDCCH/4 sub-channel s, SDCCH/8 s. */
#define GSM_L1_CHAN_BCCH    0x80u
#define GSM_L1_CHAN_CCCH    0x90u
#define GSM_L1_CHAN_SDCCH4(s) (0x20u | (s))
#define GSM_L1_CHAN_SDCCH8(s) (0x40u | (s))
#define GSM_L1_LINK_SACCH   0x40u /* link_id bit: the slow associated control channel */

/* What a DATA_IND's fire_crc says: 0 the block passed, 1 the DSP flagged it. */
#define GSM_L1_CRC_OK   0u
#define GSM_L1_CRC_BAD  1u

/* FBSB_CONF results. */
enum gsm_l1_fbsb_result {
	GSM_L1_FBSB_OK = 0,
	GSM_L1_FBSB_NOT_FOUND = 1, /* no FCCH on the channel */
	GSM_L1_FBSB_BAD_SCH = 2,   /* FCCH found, the SCH did not decode */
	GSM_L1_FBSB_TIMEOUT = 3,   /* the request's frame budget ran out */
};

enum gsm_l1_msg_type {
	/* requests (thread side to the scheduler) */
	GSM_L1_RESET_REQ,
	GSM_L1_PM_REQ,
	GSM_L1_FBSB_REQ,
	GSM_L1_CCCH_MODE_REQ,
	GSM_L1_RACH_REQ,
	GSM_L1_DM_EST_REQ,
	GSM_L1_DM_REL_REQ,
	GSM_L1_DATA_REQ,
	GSM_L1_PARAM_REQ,
	GSM_L1_CRYPTO_REQ,
	GSM_L1_NEIGH_PM_REQ,
	/* confirmations and indications (the scheduler to the thread side) */
	GSM_L1_RESET_CONF,
	GSM_L1_PM_IND,
	GSM_L1_FBSB_CONF,
	GSM_L1_RACH_CONF,
	GSM_L1_DATA_CONF,
	GSM_L1_DATA_IND,
	GSM_L1_NEIGH_PM_IND,
};

struct gsm_l1_channel {
	uint8_t band; /* enum gsm_l1_band */
	uint16_t arfcn;
};

struct gsm_l1_meas {
	struct gsm_l1_channel c;
	uint8_t rxlev; /* 0..63, RXLEV */
};

struct gsm_l1_neigh {
	struct gsm_l1_channel c;
	uint8_t tn;
	uint8_t rxlev;
};

/* The last of a series of indications (PM_IND). */
#define GSM_L1_F_LAST 0x01u

struct gsm_l1_msg {
	uint8_t type; /* enum gsm_l1_msg_type */
	uint8_t flags;
	union {
		/* PM_REQ: channels from..to (inclusive) of the band, or of every band with
		 * GSM_L1_BAND_ANY (from and to ignored). Answered by PM_INDs, the last flagged. */
		struct {
			uint8_t band;
			uint16_t from, to;
		} pm_req;
		struct {
			uint8_t n;
			struct gsm_l1_meas m[GSM_L1_PM_MAX];
		} pm_ind;
		/* FBSB_REQ: find the cell's FCCH and SCH and camp on it. timeout_frames bounds the
		 * search (0: the scheduler's default). */
		struct {
			struct gsm_l1_channel cell;
			uint8_t ccch_mode;
			uint16_t timeout_frames;
		} fbsb_req;
		struct {
			struct gsm_l1_channel cell;
			uint8_t result; /* enum gsm_l1_fbsb_result */
			uint8_t bsic;
			uint32_t fn; /* of the frame after the SCH burst */
			int16_t freq_err; /* Hz / 10, from the FCCH result */
		} fbsb_conf;
		struct {
			uint8_t mode; /* enum gsm_l1_ccch_mode */
		} ccch_mode;
		/* RACH_REQ: an access burst with ra in the frame now + offset (L1CTL's convention:
		 * the frame that is starting when the scheduler takes the request, plus offset).
		 * combined: the channel is in combined configuration. */
		struct {
			uint8_t ra;
			uint16_t offset;
			uint8_t combined;
		} rach_req;
		struct {
			uint32_t fn; /* the frame the burst went out in */
			uint8_t combined;
		} rach_conf;
		/* DM_EST_REQ: a dedicated channel on the serving cell from the next block boundary.
		 * chan_nr names it (SDCCH/4 or SDCCH/8 sub-channel), tsc its training sequence. */
		struct {
			uint8_t chan_nr;
			uint8_t tsc;
			uint8_t tch_mode; /* L1CTL_TCH_MODE_*; only L1CTL_TCH_MODE_SIGN is run */
			uint8_t cipher;   /* 0: off, else the A5 algorithm number */
			uint8_t key[GSM_L1_KEY_BYTES];
			uint8_t key_len;  /* bytes of key that count (8 for A5/1, A5/3) */
		} dm_est;
		struct {
			uint8_t chan_nr;
		} dm_rel;
		/* DATA_REQ: an uplink block for the channel; link_id bit GSM_L1_LINK_SACCH picks the
		 * SACCH. DATA_CONF follows once it went out. */
		struct {
			uint8_t chan_nr;
			uint8_t link_id;
			uint8_t block[GSM_L1_BLOCK_BYTES];
		} data_req;
		struct {
			uint8_t chan_nr;
			uint8_t link_id;
		} data_conf;
		struct {
			uint8_t chan_nr;
			uint8_t link_id;
			struct gsm_l1_channel cell; /* arfcn 0: the serving cell */
			uint32_t fn; /* the block's first burst */
			uint8_t rx_level;
			uint8_t snr;       /* the equaliser's metric, as the DSP reports it */
			uint8_t num_biterr;
			uint8_t fire_crc; /* GSM_L1_CRC_* */
			uint8_t block[GSM_L1_BLOCK_BYTES];
		} data_ind;
		/* PARAM_REQ: timing advance (0..63) and power in dBm for the uplink bursts. */
		struct {
			uint8_t timing_advance;
			uint8_t tx_power;
		} param;
		/* CRYPTO_REQ: ciphering on the dedicated channel. */
		struct {
			uint8_t chan_nr;
			uint8_t algo; /* 0: off, else the A5 algorithm number */
			uint8_t key[GSM_L1_KEY_BYTES];
			uint8_t key_len;
		} crypto;
		struct {
			uint8_t n;
			struct gsm_l1_neigh n_cells[GSM_L1_NEIGH_MAX];
		} neigh_pm_req;
		struct {
			uint8_t n;
			struct gsm_l1_neigh cells[GSM_L1_NEIGH_MAX];
		} neigh_pm_ind;
	};
};

typedef void (*gsm_l1_indication_t)(void *ctx, const struct gsm_l1_msg *ind);

/*
 * Boots a session: the RF pins and rails, the AFC, the TPU with its frame interrupt and the
 * DSP's GSM set-up (the scheduler idle). cb gets the indications, from gsm_l1_work(). 0 or a
 * negative errno; -EBUSY when a session is already up.
 */
int gsm_l1_start(gsm_l1_indication_t cb, void *ctx);
/* Ends the session: the scheduler stops, the receiver and the DSP go off. Requests queued are
 * dropped. */
void gsm_l1_stop(void);

/*
 * Queues a request; the scheduler takes it at a frame start. RESET_REQ puts the scheduler back
 * to idle and is answered by RESET_CONF, the others by their own confirmations. 0, -ENOTCONN
 * before gsm_l1_start(), -ENOBUFS when the queue is full, -EINVAL for an unknown type.
 */
int gsm_l1_request(const struct gsm_l1_msg *req);
/* Waits up to timeout_ms for indications and passes each to the callback: how many. */
unsigned int gsm_l1_work(unsigned timeout_ms);

/*
 * Whether a power measurement can be asked of the channel: PM_REQ scans from..to of one band
 * and reports only the channels of its table, so a caller that must account for every ARFCN of
 * a range (L1CTL has layer23 wait for each) asks this first and answers the rest itself.
 */
bool gsm_l1_pm_channel(const struct gsm_l1_channel *c);

/*
 * The last search's attempts, for diagnostics: the FCCH result's start word and the frame cut
 * it caused (the tick, the TPU counter at the cut, whether the cut had to go to the next frame),
 * then the SCH's: the frames waited, the result reads, the result words, and how the attempt
 * ended (enum gsm_l1_fbsb_result; 0xFF while it runs). attempt counts from 0: false when the
 * search did not get that far.
 */
struct gsm_l1_fbsb_trace {
	uint16_t start;
	uint16_t tick;
	uint16_t counter;
	uint8_t late;
	uint8_t count;
	uint8_t reads;
	uint16_t result[4];
	int16_t position;
	uint8_t outcome;
};
bool gsm_l1_fbsb_trace(unsigned int attempt, struct gsm_l1_fbsb_trace *out);

/*
 * The SIM: one command APDU (T=0 on hal/sim's line, platform/sim) and its answer. The card is
 * started at the first command; one that fails on the line stops it. Returns the answer's length
 * including SW1 SW2, or a negative errno (-ETIMEDOUT, -EIO, -EINVAL). Blocking; not to be called
 * from gsm_l1_work().
 */
int gsm_l1_sim(const uint8_t *apdu, size_t len, uint8_t *resp, size_t max);
