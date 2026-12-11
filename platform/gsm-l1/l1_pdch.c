/* SPDX-License-Identifier: MIT */
/*
 * The packet data channel (platform/gsm_l1.h PDCH_*): the serving cell's timeslot carries GPRS
 * blocks, four frames each, back to back but for the idle frame of every thirteen. A block is
 * the DSP's signalling coding (CS-1 is the SACCH's code and interleaving), received with CCH_RX
 * like the BCCH's blocks and sent with CCH_TX like the SDCCH's.
 *
 * The timing (frames are the air's; l1.fn at the interrupt). The channel's receive window
 * starts in the frame's last timeslot and ends 640 ticks into the next (l1_windows.c); the
 * DSP has a block decoded by the mid-frame step of its fourth burst's frame:
 *   B-1   the mid-frame step arms the decoder (CCH_RX) for the block at B, which the DSP takes
 *         at its next frame task
 *   B..B+3 its four bursts at the timeslot
 *   B+3   the mid-frame step, at tick 9850 with the channel on: the block is read and reported
 *         (a block not decoded by then is read at a later step, and the next arming waits)
 *   B+4   for the block before the idle frame (8 of the thirteen), the arming of the block
 *         after it (B+5); for the others, at B+7, of the block at B+8. The DSP finishes a block
 *         shortly after the frame task that would take a command for the block right after it,
 *         and a command then abandons the block (traced: a decoder reset, and a block of
 *         misaligned bursts); across the idle frame the next block starts a frame later, after
 *         that work. So the blocks at 0 and 8 of each thirteen frames are received, two of
 *         three, and the one at 4 never.
 *   U     an uplink block: its CCH_TX goes at the frame start of its first burst's frame;
 *         the DSP prepares each burst at the task of its CODON frame and takes no command
 *         there, so blocks go out every other block start at the most, and the block after one
 *         sent is not received. The upper layers name a block (RTS_IND, RTS_LEAD frames ahead):
 *         it goes out at the block start before the named one when that is free and still to
 *         come, else at the named one, else at the one after (the network's uplink is not tied
 *         to the frame for data and acknowledgements; traced: the cell takes a block at any
 *         block start). The RTS_IND's USF is the grant of the last block received when the named
 *         block could go out, and "free" otherwise, so the upper layers send data only for
 *         blocks this layer can take.
 * The uplink burst of timeslot 7 is three slots past its receive (l1_windows.c l1_win_tx_at()),
 * in the TPU frame after the air frame's (l1_pdch_frame_tx()).
 */
#include <string.h>

#include <hal/dsp.h>

#include "l1_internal.h"

#define BLOCK 4u
#define RTS_LEAD 10u /* frames between an RTS_IND's step and the block it names */
#define TX_SLOTS L1_PDCH_TX_SLOTS
#define USF_FREE 7u

/* UNK3-6 as the BCCH's blocks: a normal burst without stealing flags, as CS-1's. */
#define PDCH_CLASS L1_BLK_BCCH

/* Off, with nothing received or pending (l1_sched.c at the start and back in idle). */
void l1_pdch_reset(void) {
	l1.pdch_tn = GSM_L1_PDCH_NONE;
	l1.pdch_ul = false;
	l1.pdch_rx_bursts = 0;
	l1.pdch_armed_fn = 0;
	l1.pdch_rts_fn = 0;
	l1.pdch_release = 0;
	l1.pdch_release_frames = 0;
	for (unsigned int i = 0; i < TX_SLOTS; i++) {
		l1.pdch_tx[i].slot.pending = false;
		l1.pdch_tx[i].slot.active = false;
	}
	hal_tpu_mid_irq_tick(L1_MID_FRAME_TICKS);
}

static bool active(void) {
	return l1.pdch_tn != GSM_L1_PDCH_NONE;
}

bool l1_pdch_block_start(uint32_t fn) {
	unsigned int pos = fn % L1_PDCH_PERIOD;

	return pos < L1_PDCH_PERIOD - 1u && pos % BLOCK == 0u; /* the frame at 12 is idle */
}

/* The first block start at or after fn. */
static uint32_t transmit_block(uint32_t fn) {
	while (!l1_pdch_block_start(fn))
		fn++;
	return fn;
}

/* Whether fn is the block start that precedes the channel's idle frame (its last of thirteen). */
static bool before_idle(uint32_t fn) {
	return fn % L1_PDCH_PERIOD == L1_PDCH_PERIOD - 1u - BLOCK;
}

/* The block start at or after fn that precedes the channel's idle frame (its last block of
 * thirteen). */
static uint32_t block_before_idle(uint32_t fn) {
	while (fn % L1_PDCH_PERIOD != L1_PDCH_PERIOD - 1u - BLOCK)
		fn = transmit_block(fn + 1u);
	return fn;
}

/* The block start before fn. */
static uint32_t block_before(uint32_t fn) {
	do {
		fn--;
	} while (!l1_pdch_block_start(fn));
	return fn;
}

/*
 * Whether the block at fn can be commanded: the DSP takes its CCH_RX or CCH_TX at the frame
 * task of fn and prepares each transmitted burst at the task of its CODON frame (the four after
 * the block's start), and takes no command while a transmit block's bursts are being prepared
 * (traced: the fourth burst went out empty), so no uplink block may be pending or going out with
 * a burst frame at or before fn (within BLOCK of it), either way round: a block placed before
 * one already waiting would go out four frames after it. An uplink block keeps further from the
 * ones around it (2 * BLOCK more): the block start after one going out is not received, so with
 * blocks every other block start none would be, and the network's acknowledgement of them never
 * arrives (traced).
 */
static bool tx_free(uint32_t fn, uint32_t span) {
	if (!l1_pdch_block_start(fn))
		return false;
	for (unsigned int i = 0; i < TX_SLOTS; i++) {
		const struct l1_tx_slot *slot = &l1.pdch_tx[i].slot;
		uint32_t fn2 = l1.pdch_tx[i].fn;

		if ((slot->pending || slot->active) &&
		    ((uint32_t)(fn - fn2) <= span || (uint32_t)(fn2 - fn) <= span))
			return false;
	}
	return true;
}

/*
 * A control block's place at fn, taken from the data block waiting for it: the network polls for
 * the control block and the data block comes again on its nack. Whether fn is now free: it is
 * when nothing else is pending or going out around it.
 */
static bool take_from_data(uint32_t fn) {
	unsigned int taken = 0;

	for (unsigned int i = 0; i < TX_SLOTS; i++) {
		struct l1_tx_slot *slot = &l1.pdch_tx[i].slot;

		if (slot->pending && l1.pdch_tx[i].fn == fn && (slot->block[0] & 0xC0u) != 0x40u) {
			slot->pending = false;
			taken++;
		}
	}
	if (!taken)
		return false;
	if (!tx_free(fn, 3u * BLOCK)) {
		/* Taken for nothing: another block is around (the data block's loss is on the nack). */
		return false;
	}
	l1.pdch_stat.tx_preempted += taken;
	return true;
}


/* Arms the decoder for the block at fn: the channel runs, the decoder is free and the DSP
 * takes the command; the refusals are counted (gsm_l1_pdch_trace). */
static void arm(uint32_t fn) {
	unsigned int tsc = l1.pdch_tsc == 0xFFu ? l1.tsc : l1.pdch_tsc; /* 0xFF: the serving cell's */

	if (!active())
		return;
	if (l1.rx_bursts != 0 || l1.pdch_rx_bursts != 0) {
		l1.pdch_stat.arm_busy++;
		return;
	}
	if (!l1.dsp_ready) {
		l1.pdch_stat.arm_setup++;
		return;
	}
	if (l1_dsp_cch_rx(tsc, 0, PDCH_CLASS, fn) != 0) {
		l1.pdch_stat.arm_refused++;
		return;
	}
	hal_dsp_flags_clear(0x0002u);
	l1.pdch_rx_fn = fn;
	l1.pdch_armed_fn = fn;
	l1.pdch_late_read = false;
	l1.pdch_rx_bursts = BLOCK;
	l1.pdch_cmd_frames = 1;
	l1.pdch_stat.armed++;
}

/*
 * The CCH_RX's outcome: the DSP takes a command at its frame task, answering -ID, or rejects it
 * with 0 and the flag left set (the DSP's decoder still holds a block). A command not taken
 * within two frames is taken as rejected: the flag is cleared here, or nothing goes down the
 * pipe again.
 */
static void check_reply(void) {
	if (l1.pdch_cmd_frames == 0)
		return;
	if (l1_dsp_pending()) {
		if (++l1.pdch_cmd_frames < 3u)
			return;
		hal_dsp_flags_clear(0x0001u);
		l1.pdch_stat.rejected++;
		if (l1.pdch_rx_bursts != 0 && l1.fn < l1.pdch_rx_fn + BLOCK) {
			l1.pdch_rx_bursts = 0; /* nothing will be received */
			for (unsigned int i = 0; i < TX_SLOTS; i++)
				l1.pdch_tx[i].slot.pending = false; /* nor sent */
		}
	} else if (l1_dsp_reply() != 0) {
		l1.pdch_stat.rejected++;
	}
	l1.pdch_cmd_frames = 0;
}

/* Reads the block received and reports it. True when the DSP had it. */
static bool read_block(void) {
	struct gsm_l1_msg ind;
	unsigned int status;
	int16_t level;

	memset(&ind, 0, sizeof(ind));
	if (!l1_dsp_dl_block(ind.pdch_dl.block, &status)) {
		l1.pdch_stat.last_status = hal_dsp_shared_get(L1_W_DL_STATUS);
		return false;
	}
	l1.pdch_stat.read++;
	l1.pdch_stat.last_fn = l1.pdch_rx_fn;
	l1.pdch_stat.last_status = status;
	ind.type = GSM_L1_PDCH_DL_IND;
	ind.pdch_dl.tn = l1.pdch_tn;
	ind.pdch_dl.fn = l1.pdch_rx_fn;
	ind.pdch_dl.usf = ind.pdch_dl.block[0] & 7u; /* the first octet's last bits (44.060) */
	ind.pdch_dl.fire_crc = status & 0x02u ? GSM_L1_CRC_BAD : GSM_L1_CRC_OK; /* bit 1: the block's CRC */
	level = (int16_t)hal_dsp_shared_get(0x8Au);
	if (level > 0)
		l1.pdch_rxlev = l1_rxlev_of(level);
	ind.pdch_dl.rx_level = l1.pdch_rxlev;
	(void)l1_ring_put(&l1.ind, &ind);
	hal_dsp_flags_clear(0x0002u);
	l1.pdch_usf = ind.pdch_dl.usf;
	l1.block_read = true; /* the DSP is in its receive state, just after a block (l1_sched.c) */

	return true;
}

/*
 * The request to transmit the block at fn (an uplink TBF runs): every block start is named
 * once, at the step RTS_LEAD frames before it, which leaves the upper layers that long to answer
 * (they take a frame or two; the console must not slow them, l1.c); the network's polls name
 * any block start, and the control block they ask for goes out there. The USF is the grant of
 * the last block received only for the block before the idle frame, and only when the eight
 * frames before that block are clear: one data block a period. One modem both receives and
 * transmits, and a block sent less than about eight frames after another went out garbled
 * (traced: the cell never acknowledged the second of two a period). Granting it there, the
 * network's acknowledgement of the block is received too (gsm-l1-dsp.md fact 31); named
 * elsewhere, a final block's acknowledgement was lost and the TBF timed out (T3180, traced:
 * the browser over GPRS).
 */
static void request_to_transmit(uint32_t fn) {
	struct gsm_l1_msg rts;

	l1.pdch_rts_fn = fn; /* named */
	if (!l1.pdch_ul)
		return;
	memset(&rts, 0, sizeof(rts));
	rts.type = GSM_L1_PDCH_RTS_IND;
	rts.pdch_rts.tn = l1.pdch_tn;
	rts.pdch_rts.fn = fn;
	rts.pdch_rts.usf = before_idle(fn) && tx_free(block_before(fn), 2u * BLOCK) ? l1.pdch_usf : USF_FREE;
	l1.pdch_stat.rts++;
	(void)l1_ring_put(&l1.ind, &rts);
}

/*
 * The block being received: taken from the frame of its fourth burst on (the DSP also shows a
 * result after the first bursts, a partial one), given up eight frames after its first burst.
 */
static void finish_block(void) {
	if (l1.pdch_rx_bursts == 0 || l1.fn < l1.pdch_rx_fn + BLOCK - 1u)
		return;
	if (read_block()) {
		l1.pdch_stat.read_offset = l1.fn - l1.pdch_rx_fn;
		l1.pdch_rx_bursts = 0;
	} else if (l1.fn >= l1.pdch_rx_fn + 2u * BLOCK) {
		l1.pdch_stat.lost++;
		l1.pdch_stat.read_offset = l1.fn - l1.pdch_rx_fn;
		l1.pdch_rx_bursts = 0;
		l1.pdch_late_read = true;
	}
}

static struct l1_tx_slot *tx_running(uint32_t *fn, uint32_t *req_fn);

#define RELEASE_QUIET_STEPS 3u
#define RELEASE_MAX_STEPS   30u

/*
 * The release asked for (PDCH_REQ with no timeslot, l1_pdch_apply), one step at a time until the
 * DSP is clear of the channel: the block in flight is read or given up, a result it still holds
 * is taken (it writes a block's status at its result and again at the next frame task, gsm-l1-dsp
 * fact 28), a block going out is confirmed at its frame start, and the command pipe is idle.
 * Three steps with none of that end the release, thirty whatever came. Nothing is armed or
 * transmitted meanwhile, and the camp takes no block: its receive would come into a decoder that
 * still holds a result. Traced: released with a block in flight, the camp's first receive read
 * an empty block, and nothing was received or transmitted after it (the network's assignment of
 * the next downlink TBF on the CCCH was missed, and every access burst with it).
 */
/* A control block waiting for its frame (44.060's control MAC header: the top bits 01). */
static bool control_pending(void) {
	for (unsigned int i = 0; i < TX_SLOTS; i++) {
		if (l1.pdch_tx[i].slot.pending && (l1.pdch_tx[i].slot.block[0] & 0xC0u) == 0x40u)
			return true;
	}
	return false;
}

static void release_step(void) {
	uint32_t fn, req_fn;
	bool busy;

	if (l1.pdch_release_frames++ >= RELEASE_MAX_STEPS) {
		l1_pdch_reset();
		return;
	}
	if (l1.pdch_rx_bursts != 0) {
		finish_block();
		check_reply();
		return;
	}
	l1.pdch_late_read = false;
	busy = read_block();
	check_reply();
	busy = busy || tx_running(&fn, &req_fn) || l1_dsp_pending() || control_pending();
	l1.pdch_release = busy ? 0 : (uint8_t)(l1.pdch_release + 1u);
	if (l1.pdch_release < RELEASE_QUIET_STEPS)
		return;
	l1_pdch_reset();
}

/*
 * The mid-frame step (next: the frame published now): the block received in the frame before is
 * read and reported (with the RTS_IND), any result still unread is drained, and the block
 * starting in the next frame is armed when it is the channel's turn (the blocks at 0 and 8 of
 * the thirteen frames, so that the DSP is done with the one before by the frame task that takes
 * the command; not
 * when the camp takes the frame for the BCCH or the CCCH, camp_rx). The step runs at
 * L1_PDCH_TICK while the channel is on: after the DSP's decode, before the next frame's task.
 */
void l1_pdch_frame_step(uint32_t next, bool camp_rx) {
	if (!active())
		return;
	if (l1.pdch_release_frames != 0) {
		release_step();
		return;
	}
	if (l1.pdch_rx_bursts != 0) {
		finish_block();
	} else if (l1.pdch_late_read) {
		l1.pdch_late_read = false;
		(void)read_block(); /* a block the step gave up on may have arrived since */
	}
	check_reply();
	if (l1.pdch_ul) {
		uint32_t from = l1.fn + RTS_LEAD;

		/* Named at the step exactly RTS_LEAD frames before it (no sooner: a block received
		 * three frames after its first burst is reported at that step, and the poll it carries
		 * is for a block thirteen frames on, whose request the upper layers answer on this
		 * one's RTS_IND) */
		if (from == transmit_block(from) && from > l1.pdch_rts_fn)
			request_to_transmit(from);
	}
	if (l1.pdch_rx_bursts != 0 || !l1_pdch_block_start(next) || l1.rx_bursts != 0)
		return;
	if (camp_rx || !tx_free(next, BLOCK))
		return; /* no receive at the frame task of a transmit block's burst frames (its CODONs:
			 * the burst's preparation is lost) nor at the frame start of a block going out (the
			 * DSP takes one command a frame), and none while the camp takes the frame for the
			 * BCCH or the CCCH: one decoder */
	if (l1.pdch_armed_fn != 0 && next - l1.pdch_armed_fn <= BLOCK)
		return; /* the DSP finishes a block's decode with work at the frame task that would take
			 * the next block's command, and a command then costs that block (traced: every
			 * other one lost). Across the idle frame the next block starts a frame later, after
			 * that work: the block before the idle frame and the one after it are both
			 * received, two blocks of three */
	arm(next);
}

/* Whether the frame published now receives the channel: a block armed for it or in progress. */
bool l1_pdch_frame_rx(uint32_t next) {
	return l1.pdch_rx_bursts != 0 && (uint32_t)(next - l1.pdch_rx_fn) < BLOCK;
}

/* The slot whose block goes out: the one active. NULL when none does. */
static struct l1_tx_slot *tx_running(uint32_t *fn, uint32_t *req_fn) {
	for (unsigned int i = 0; i < TX_SLOTS; i++) {
		if (l1.pdch_tx[i].slot.active) {
			*fn = l1.pdch_tx[i].fn;
			*req_fn = l1.pdch_tx[i].req_fn;
			return &l1.pdch_tx[i].slot;
		}
	}
	return NULL;
}

/*
 * The frame start: INT1 at the channel's tick; the confirmation of a block whose four bursts are
 * out (the frame after the fourth's, when the DSP takes commands again); the CCH_TX of a pending
 * block of this frame, whose bursts go out in the four frames after (l1_pdch_frame_tx()).
 */
void l1_pdch_frame_start(void) {
	uint32_t tx_fn, req_fn;
	struct l1_tx_slot *run;

	if (!active())
		return;
	hal_tpu_mid_irq_tick(L1_PDCH_TICK);
	run = tx_running(&tx_fn, &req_fn);
	if (run && l1.fn > tx_fn + BLOCK) {
		struct gsm_l1_msg conf;

		memset(&conf, 0, sizeof(conf));
		conf.type = GSM_L1_PDCH_UL_CONF;
		conf.pdch_conf.tn = l1.pdch_tn;
		/* The frame the upper layers named, not the one sent at: they match a control
		 * block's confirmation against it (libosmo-gprs frees the TBF on it). */
		conf.pdch_conf.fn = req_fn;
		memcpy(conf.pdch_conf.block, run->block, GSM_L1_BLOCK_BYTES);
		run->active = false;
		(void)l1_ring_put(&l1.ind, &conf);
		run = NULL;
	}
	for (unsigned int i = 0; i < TX_SLOTS; i++) {
		struct l1_tx_slot *slot = &l1.pdch_tx[i].slot;

		if (!slot->pending || l1.pdch_tx[i].fn != l1.fn)
			continue;
		slot->pending = false; /* its frame start: now or never */
		if (run || !l1.dsp_ready) {
			l1.pdch_stat.tx_busy++;
			l1.pdch_stat.tx_busy_fn = l1.fn;
			continue;
		}
		/* The DSP prepares the block's k-th burst at the k-th frame task after the command's
		 * and sends it at that frame's CODON (the stock's SDCCH: the command's task, then four
		 * CODON frames): so the command goes at the frame start before the first burst's frame,
		 * the frame of the block itself on the packet channel. */
		l1_dsp_ul_block(slot->block);
		if (l1_dsp_cch_tx(l1.pdch_tsc == 0xFFu ? l1.tsc : l1.pdch_tsc, 0, l1.fn + 1u) != 0) {
			l1.pdch_stat.tx_fail++;
			continue;
		}
		slot->active = true;
		l1.pdch_stat.tx++;
		run = slot;
	}
}

/*
 * Whether the frame published now (a TPU frame) carries the channel's uplink burst: the
 * timeslot 0 window moved by the timeslot, which on timeslot 7 falls into the frame after the
 * air frame's (the emulator's cell credits the RACH of TPU frame R to frame R, and the window
 * of timeslot 7 of frame F is 7 x 1250 ticks on, past the frame's end).
 */
bool l1_pdch_frame_tx(uint32_t tpu_fn) {
	unsigned int tn = l1.pdch_tn;
	uint32_t air = tpu_fn - (tn + 3u >= 8u ? 1u : 0u);
	uint32_t tx_fn, req_fn;

	return tx_running(&tx_fn, &req_fn) != NULL && (uint32_t)(air - tx_fn) < BLOCK;
}

/* l1_sched.c: PDCH_REQ and PDCH_UL_REQ. */
void l1_pdch_apply(const struct gsm_l1_msg *m) {
	uint32_t fn;

	switch (m->type) {
	case GSM_L1_PDCH_REQ:
		if (m->pdch_req.tn == GSM_L1_PDCH_NONE) {
			if (active()) {
				/* The channel ends at the mid-frame step, once the DSP is clear of it
				 * (release_step). Data blocks waiting are dropped; a control block still goes:
				 * the final Packet Downlink Ack/Nack, which waits for the block before the idle
				 * frame, is asked for just before the upper layers let the channel go (T3192 of
				 * 0 ms), and without it the network keeps the TBF and addresses the next
				 * assignment to it (traced: the uplink then never came). */
				for (unsigned int i = 0; i < TX_SLOTS; i++) {
					if ((l1.pdch_tx[i].slot.block[0] & 0xC0u) != 0x40u)
						l1.pdch_tx[i].slot.pending = false;
				}
				l1.pdch_release = 0;
				l1.pdch_release_frames = 1;
			} else {
				l1_pdch_reset();
			}
			break;
		}
		l1.pdch_release_frames = 0; /* the channel again, or another one: a release still waiting is
		                              * called off */
		l1.pdch_tn = m->pdch_req.tn & 7u;
		l1.pdch_tsc = m->pdch_req.tsc;
		l1.pdch_ul = m->pdch_req.uplink != 0;
		break;
	case GSM_L1_PDCH_UL_REQ: {
		unsigned int idx = TX_SLOTS;

		l1.pdch_stat.ul_req++;
		if (l1.pdch_release_frames != 0) {
			l1.pdch_stat.tx_late++; /* the channel is going: too late for any block */
			break;
		}
		/* A block of a frame still to come (its CCH_TX goes at that frame's start): the block
		 * start before the one named when that is free and still to come (the network answers a
		 * block sent with the block after it, and the upper layers named the block RTS_LEAD
		 * frames on), else the named one, else the one after; the free slot is taken. */
		if (!active() || m->pdch_ul.tn != l1.pdch_tn || !l1_pdch_block_start(m->pdch_ul.fn))
			break;
		if (m->pdch_ul.block[0] == 0x7Fu) {
			l1.pdch_stat.tx_dummy++; /* the upper layers' filler on a grant: the network skips it */
			break;
		}
		for (unsigned int i = 0; i < TX_SLOTS; i++) {
			if (!l1.pdch_tx[i].slot.pending && !l1.pdch_tx[i].slot.active)
				idx = i;
		}
		if (idx == TX_SLOTS && (m->pdch_ul.block[0] & 0xC0u) == 0x40u) {
			/* No slot: a control block (44.060's control MAC header: payload type 0, the top
			 * bits 01) takes the place of a data block waiting for its frame: the network polls
			 * for the control block, and the data block comes again on its nack. */
			for (unsigned int i = 0; i < TX_SLOTS; i++) {
				if (l1.pdch_tx[i].slot.pending && (l1.pdch_tx[i].slot.block[0] & 0xC0u) != 0x40u)
					idx = i;
			}
			if (idx != TX_SLOTS)
				l1.pdch_stat.tx_preempted++;
		}
		if (idx == TX_SLOTS) {
			l1.pdch_stat.tx_full++;
			break;
		}
		fn = m->pdch_ul.fn;
		if ((m->pdch_ul.block[0] & 0xC0u) == 0x40u) {
			/* A control block goes out on the block before the idle frame when it can: the
			 * network answers a block with the one after it, and that is received only across
			 * the idle frame (five frames on; the block four frames after a transmit cannot be
			 * commanded: the DSP still prepares the transmit's last burst at that frame task).
			 * Traced: the assignment asked for by a control block there came through, one
			 * elsewhere never did, and the upper layers waited T3168. The network takes a
			 * control block at any block start: one that arrives after its block's frame start
			 * (the request names a frame ten ahead; the stack's answer can come later) goes at
			 * the next period's block before the idle frame, still answered readably. A data block
			 * waiting there gives way (take_from_data). */
			for (unsigned int i = 0; i < 2u; i++) {
				uint32_t at = block_before_idle(fn) + i * L1_PDCH_PERIOD;

				if (l1.fn < at && !tx_free(at, 3u * BLOCK))
					(void)take_from_data(at);
				if (l1.fn < at && tx_free(at, 3u * BLOCK)) {
					memcpy(l1.pdch_tx[idx].slot.block, m->pdch_ul.block, GSM_L1_BLOCK_BYTES);
					l1.pdch_tx[idx].slot.pending = true;
					l1.pdch_tx[idx].fn = at;
					l1.pdch_tx[idx].req_fn = m->pdch_ul.fn;
					l1.pdch_stat.tx_control++;
					break;
				}
			}
			if (l1.pdch_tx[idx].slot.pending)
				break;
			/* Neither free: the block goes where a data block would (below), unanswered in time. */
		}
		/* A data block goes out at the block named (before the idle frame: the grant is given
		 * only there, and its acknowledgement is received), else at the next period's, else at
		 * the block before the named one, whose acknowledgement does not come through (the block
		 * comes again on the nack). */
		for (unsigned int i = 0; i < 3u; i++) {
			uint32_t at = i == 0u ? fn : (i == 1u ? fn + L1_PDCH_PERIOD : block_before(fn));

			if (l1.fn < at && tx_free(at, 3u * BLOCK)) {
				memcpy(l1.pdch_tx[idx].slot.block, m->pdch_ul.block, GSM_L1_BLOCK_BYTES);
				l1.pdch_tx[idx].slot.pending = true;
				l1.pdch_tx[idx].fn = at;
				l1.pdch_tx[idx].req_fn = m->pdch_ul.fn;
				break;
			}
			if (i == 2u)
				l1.pdch_stat.tx_late++; /* nothing free: the request came after its block's frame start */
		}
		break;
	}

	default:
		break;
	}
}
