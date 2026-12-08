/* SPDX-License-Identifier: MIT */
/*
 * services/telephony: layer 1 as OsmocomBB's layer23 sees it, on the in-process L1CTL
 * transport. layer23's requests arrive on its own thread through osmo_l1ctl_inproc's sink and
 * go to platform/gsm-l1 as gsm_l1 requests; the layer's indications come back on the layer's
 * worker thread and are turned into L1CTL messages. The worker thread boots the layer and
 * runs its indications loop.
 *
 * Only what the layer runs is translated: the circuit-switched signalling of the mobile app
 * (reset, power measurement, cell search, CCCH mode, RACH, dedicated channel with its blocks
 * and ciphering, neighbour measurements, the SIM). Frequency hopping, traffic channels, GPRS
 * and the burst indications are logged and dropped.
 *
 * A scheduler reset (L1CTL_RES_T_SCHED, sent before every dedicated channel is established)
 * keeps the cell's sync and is only confirmed; a full reset goes to the layer.
 *
 * Serial lines:
 *   telephony: l1 start <0|-errno>
 *   telephony: l1 requests reset=<n> pm=<n> fbsb=<n> ccch_mode=<n> rach=<n> dm_est=<n> dm_rel=<n>
 *              data=<n> param=<n> crypto=<n> neigh_pm=<n> sim=<n> sched_resets=<n> | indications
 *              reset=<n> pm=<n> fbsb=<n> rach=<n> data_conf=<n> data_ind=<n> neigh_pm=<n>
 *   telephony: l1 unsupported <type>, once per type
 */
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <l1ctl_proto.h>
#include <osmo_l1ctl_inproc.h>
#include <platform/gsm_l1.h>

#include "l1.h"
#include "status.h"

#define MSG_MAX 512
#define ARFCN_PCS 0x8000u /* layer23's flag on the PCS 1900 channels */
#define WORK_MS 1000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static int started; /* 0 booting, 1 up, negative errno when the boot failed */
static uint32_t unsupported[64 / 32];
static uint32_t dropped;
static uint8_t dm_chan_nr; /* the dedicated channel, for the requests that don't name it */
static unsigned int pm_parts; /* power scan parts in flight: layer23 is told "done" at the end */
/* The traffic with layer23, by message, for the report. */
static uint32_t reqs[11], inds[7], sims;
static unsigned pin_fails; /* wrong PINs since the SIM last asked */
static uint8_t reset_type; /* the reset type layer23 last asked for, echoed in the confirmation */
static uint32_t sched_resets; /* scheduler resets, confirmed without touching the layer */

/* ---- to layer23 ---- */

static void send_l23(uint8_t type, uint8_t flags, const void *data, size_t len) {
	uint8_t msg[sizeof(struct l1ctl_hdr) + MSG_MAX];
	struct l1ctl_hdr *h = (struct l1ctl_hdr *)msg;

	if (len > MSG_MAX)
		return;
	memset(h, 0, sizeof(*h));
	h->msg_type = type;
	h->flags = flags;
	memcpy(h->data, data, len);
	osmo_l1ctl_inproc_rx(msg, sizeof(*h) + len);
}

static void send_dl(uint8_t type, const struct gsm_l1_msg *ind) {
	struct {
		struct l1ctl_info_dl dl;
		uint8_t data[GSM_L1_BLOCK_BYTES];
	} __attribute__((packed)) m;

	memset(&m, 0, sizeof(m));
	m.dl.chan_nr = ind->data_ind.chan_nr;
	m.dl.link_id = ind->data_ind.link_id;
	m.dl.band_arfcn = htons(ind->data_ind.cell.arfcn |
	                        (ind->data_ind.cell.band == GSM_L1_BAND_PCS1900 ? ARFCN_PCS : 0));
	m.dl.frame_nr = htonl(ind->data_ind.fn);
	m.dl.rx_level = ind->data_ind.rx_level;
	m.dl.snr = ind->data_ind.snr;
	m.dl.num_biterr = ind->data_ind.num_biterr;
	m.dl.fire_crc = ind->data_ind.fire_crc;
	if (type == L1CTL_DATA_IND)
		memcpy(m.dl.payload, ind->data_ind.block, GSM_L1_BLOCK_BYTES);
	send_l23(type, 0, &m, type == L1CTL_DATA_IND ? sizeof(m) : sizeof(m.dl));
}

static uint16_t band_arfcn_of(uint8_t band, uint16_t arfcn) {
	return arfcn | (band == GSM_L1_BAND_PCS1900 ? ARFCN_PCS : 0);
}

static void on_ind(void *ctx, const struct gsm_l1_msg *ind) {
	(void)ctx;
	if ((unsigned int)(ind->type - GSM_L1_RESET_CONF) < sizeof(inds) / sizeof(inds[0]))
		inds[ind->type - GSM_L1_RESET_CONF]++;
	switch (ind->type) {
	case GSM_L1_RESET_CONF: {
		struct l1ctl_reset res = {.type = reset_type};

		send_l23(L1CTL_RESET_CONF, 0, &res, sizeof(res));
		break;
	}
	case GSM_L1_PM_IND:
		if (ind->flags & GSM_L1_F_LAST && pm_parts > 0)
			pm_parts--;
		for (unsigned int i = 0; i < ind->pm_ind.n; i++) {
			struct l1ctl_pm_conf pm;

			pm.band_arfcn = htons(band_arfcn_of(ind->pm_ind.m[i].c.band, ind->pm_ind.m[i].c.arfcn));
			pm.pm[0] = pm.pm[1] = ind->pm_ind.m[i].rxlev;
			send_l23(L1CTL_PM_CONF, pm_parts == 0 && (ind->flags & GSM_L1_F_LAST) &&
			         i + 1u == ind->pm_ind.n ? L1CTL_F_DONE : 0, &pm, sizeof(pm));
		}
		break;
	case GSM_L1_FBSB_CONF: {
		struct {
			struct l1ctl_info_dl dl;
			struct l1ctl_fbsb_conf sb;
		} __attribute__((packed)) m;

		memset(&m, 0, sizeof(m));
		m.dl.band_arfcn = htons(band_arfcn_of(ind->fbsb_conf.cell.band, ind->fbsb_conf.cell.arfcn));
		m.dl.frame_nr = htonl(ind->fbsb_conf.fn);
		/* Hz / 10 from the layer, Hz to layer23, clamped to what the field carries */
		m.sb.initial_freq_err = htons(ind->fbsb_conf.freq_err > 3200 ? 3200 :
		                             ind->fbsb_conf.freq_err < -3200 ? -3200 : ind->fbsb_conf.freq_err * 10);
		m.sb.result = ind->fbsb_conf.result == GSM_L1_FBSB_OK ? 0 :
		              ind->fbsb_conf.result == GSM_L1_FBSB_NOT_FOUND ? 1 : 2;
		m.sb.bsic = ind->fbsb_conf.bsic;
		send_l23(L1CTL_FBSB_CONF, 0, &m, sizeof(m));
		break;
	}
	case GSM_L1_RACH_CONF: {
		struct l1ctl_info_dl dl;

		memset(&dl, 0, sizeof(dl));
		dl.frame_nr = htonl(ind->rach_conf.fn);
		send_l23(L1CTL_RACH_CONF, 0, &dl, sizeof(dl));
		break;
	}
	case GSM_L1_DATA_CONF:
		send_dl(L1CTL_DATA_CONF, ind);
		break;
	case GSM_L1_DATA_IND:
		send_dl(L1CTL_DATA_IND, ind);
		break;
	case GSM_L1_NEIGH_PM_IND:
		for (unsigned int i = 0; i < ind->neigh_pm_ind.n; i++) {
			struct l1ctl_neigh_pm_ind pm;

			pm.band_arfcn = htons(band_arfcn_of(ind->neigh_pm_ind.cells[i].c.band,
			                                    ind->neigh_pm_ind.cells[i].c.arfcn));
			pm.pm[0] = pm.pm[1] = ind->neigh_pm_ind.cells[i].rxlev;
			pm.tn = ind->neigh_pm_ind.cells[i].tn;
			pm.padding = 0;
			send_l23(L1CTL_NEIGH_PM_IND, 0, &pm, sizeof(pm));
		}
		break;
	default:
		break;
	}
}

/* ---- from layer23 ---- */

/*
 * L1CTL's band_arfcn to the layer's band and ARFCN: the PCS 1900 channels carry bit 15, the
 * other bands are told apart by their ranges (GSM 900 0-124, GSM 850 128-251, DCS 1800 512-885).
 */
static bool channel_of(uint16_t band_arfcn, struct gsm_l1_channel *c) {
	if (band_arfcn & ARFCN_PCS) {
		c->band = GSM_L1_BAND_PCS1900;
		c->arfcn = band_arfcn & ~ARFCN_PCS;
		return c->arfcn >= 512u && c->arfcn <= 810u;
	}
	c->arfcn = band_arfcn;
	if (band_arfcn <= 124u)
		c->band = GSM_L1_BAND_GSM900;
	else if (band_arfcn >= 128u && band_arfcn <= 251u)
		c->band = GSM_L1_BAND_GSM850;
	else if (band_arfcn >= 512u && band_arfcn <= 885u)
		c->band = GSM_L1_BAND_DCS1800;
	else
		return false;
	return true;
}

static void note_unsupported(uint8_t type) {
	if (type < 64 && (unsupported[type / 32] & (1u << (type % 32))) == 0) {
		unsupported[type / 32] |= 1u << (type % 32);
		printf("telephony: l1 unsupported %u\n", type);
	}
}

static int queue(const struct gsm_l1_msg *req) {
	int ret = gsm_l1_request(req);

	if (ret == 0 && req->type < sizeof(reqs) / sizeof(reqs[0]))
		reqs[req->type]++;
	if (ret == -ENOBUFS)
		dropped++;
	return ret;
}

/* L1CTL's index space: the PCS 1900 channels follow ARFCN 1023. */
static uint16_t index2arfcn(unsigned int index) {
	return index < 1024u ? (uint16_t)index : (uint16_t)((index - 1024u + 512u) | ARFCN_PCS);
}

static unsigned int arfcn2index(uint16_t band_arfcn) {
	return band_arfcn & ARFCN_PCS ? (band_arfcn & ~ARFCN_PCS) + 512u : band_arfcn;
}

static bool measurable(uint16_t band_arfcn, struct gsm_l1_channel *c) {
	return channel_of(band_arfcn, c) && gsm_l1_pm_channel(c);
}

/*
 * A power scan over layer23's range, which is contiguous in its index space: the channels the
 * layer can measure go to it in runs of one band (each run is answered by its own indications),
 * the others are answered here at once with no signal, so that every ARFCN of the range is
 * accounted for. The "done" flag goes with the last result: the last run's, or the last of the
 * answers here when there is no run.
 */
static unsigned int pm_runs(unsigned int i, unsigned int end) {
	unsigned int runs = 0;
	struct gsm_l1_channel c, next;

	while (i <= end) {
		if (!measurable(index2arfcn(i), &c)) {
			i++;
			continue;
		}
		runs++;
		while (i < end && measurable(index2arfcn(i + 1u), &next) && next.band == c.band)
			i++;
		i++;
	}
	return runs;
}

static void pm_scan(uint16_t from, uint16_t to) {
	unsigned int i = arfcn2index(from), end = arfcn2index(to);
	unsigned int parts = pm_runs(i, end);
	struct gsm_l1_channel c, next;

	if (end < i)
		return;
	while (i <= end) {
		uint16_t arfcn = index2arfcn(i);
		struct l1ctl_pm_conf pm;
		struct gsm_l1_msg m;

		if (!measurable(arfcn, &c)) {
			pm.band_arfcn = htons(arfcn);
			pm.pm[0] = pm.pm[1] = 0;
			send_l23(L1CTL_PM_CONF, parts == 0 && i == end ? L1CTL_F_DONE : 0, &pm, sizeof(pm));
			i++;
			continue;
		}
		memset(&m, 0, sizeof(m));
		m.type = GSM_L1_PM_REQ;
		m.pm_req.band = c.band;
		m.pm_req.from = c.arfcn;
		m.pm_req.to = c.arfcn;
		while (i < end && measurable(index2arfcn(i + 1u), &next) && next.band == c.band) {
			i++;
			m.pm_req.to = next.arfcn;
		}
		i++;
		if (queue(&m) == 0)
			pm_parts++;
	}
}

static int from_l23(void *data, const uint8_t *msg, size_t len) {
	const struct l1ctl_hdr *h = (const struct l1ctl_hdr *)msg;
	const uint8_t *p = h->data;
	size_t n = len - sizeof(*h);
	struct gsm_l1_msg m;

	(void)data;
	pthread_mutex_lock(&lock);
	while (started == 0)
		pthread_cond_wait(&ready, &lock);
	pthread_mutex_unlock(&lock);
	if (started < 0)
		return -ENOTCONN;
	memset(&m, 0, sizeof(m));
	m.type = 0xFF;
	switch (h->msg_type) {
	case L1CTL_RESET_REQ: {
		const struct l1ctl_reset *req;

		if (n < sizeof(*req))
			return -EINVAL;
		req = (const struct l1ctl_reset *)p;
		reset_type = req->type;
		/* The scheduler reset keeps the sync: the layer's frame schedule is the layer's own,
		 * so there is nothing to reset but to confirm. */
		if (req->type == L1CTL_RES_T_SCHED) {
			sched_resets++;
			send_l23(L1CTL_RESET_CONF, 0, req, sizeof(*req));
			return 0;
		}
		m.type = GSM_L1_RESET_REQ;
		break;
	}
	case L1CTL_PM_REQ:
		if (n < sizeof(struct l1ctl_pm_req))
			return -EINVAL;
		pm_scan(ntohs(((const struct l1ctl_pm_req *)p)->range.band_arfcn_from),
		        ntohs(((const struct l1ctl_pm_req *)p)->range.band_arfcn_to));
		return 0;
	case L1CTL_FBSB_REQ: {
		const struct l1ctl_fbsb_req *req = (const struct l1ctl_fbsb_req *)p;

		if (n < sizeof(*req) || !channel_of(ntohs(req->band_arfcn), &m.fbsb_req.cell))
			return -EINVAL;
		m.type = GSM_L1_FBSB_REQ;
		m.fbsb_req.ccch_mode = req->ccch_mode;
		m.fbsb_req.timeout_frames = ntohs(req->timeout);
		break;
	}
	case L1CTL_CCCH_MODE_REQ:
		if (n < sizeof(struct l1ctl_ccch_mode_req))
			return -EINVAL;
		m.type = GSM_L1_CCCH_MODE_REQ;
		m.ccch_mode.mode = ((const struct l1ctl_ccch_mode_req *)p)->ccch_mode;
		queue(&m);
		send_l23(L1CTL_CCCH_MODE_CONF, 0, p, sizeof(struct l1ctl_ccch_mode_conf));
		return 0;
	case L1CTL_RACH_REQ:
		if (n < sizeof(struct l1ctl_info_ul) + sizeof(struct l1ctl_rach_req))
			return -EINVAL;
		p += sizeof(struct l1ctl_info_ul);
		m.type = GSM_L1_RACH_REQ;
		m.rach_req.ra = ((const struct l1ctl_rach_req *)p)->ra;
		m.rach_req.offset = ntohs(((const struct l1ctl_rach_req *)p)->offset);
		m.rach_req.combined = ((const struct l1ctl_rach_req *)p)->combined;
		break;
	case L1CTL_DM_EST_REQ: {
		const struct l1ctl_dm_est_req *req;

		if (n < sizeof(struct l1ctl_info_ul) + sizeof(*req))
			return -EINVAL;
		dm_chan_nr = ((const struct l1ctl_info_ul *)p)->chan_nr;
		req = (const struct l1ctl_dm_est_req *)(p + sizeof(struct l1ctl_info_ul));
		if (req->h != 0) {
			note_unsupported(h->msg_type);
			return -ENOTSUP;
		}
		m.type = GSM_L1_DM_EST_REQ;
		m.dm_est.chan_nr = dm_chan_nr;
		m.dm_est.tsc = req->tsc;
		m.dm_est.tch_mode = req->tch_mode;
		break;
	}
	case L1CTL_DM_REL_REQ:
		if (n < sizeof(struct l1ctl_info_ul))
			return -EINVAL;
		m.type = GSM_L1_DM_REL_REQ;
		m.dm_rel.chan_nr = ((const struct l1ctl_info_ul *)p)->chan_nr;
		break;
	case L1CTL_DATA_REQ:
		if (n < sizeof(struct l1ctl_info_ul) + GSM_L1_BLOCK_BYTES)
			return -EINVAL;
		m.type = GSM_L1_DATA_REQ;
		m.data_req.chan_nr = ((const struct l1ctl_info_ul *)p)->chan_nr;
		m.data_req.link_id = ((const struct l1ctl_info_ul *)p)->link_id;
		memcpy(m.data_req.block, p + sizeof(struct l1ctl_info_ul), GSM_L1_BLOCK_BYTES);
		break;
	case L1CTL_PARAM_REQ:
		if (n < sizeof(struct l1ctl_par_req))
			return -EINVAL;
		m.type = GSM_L1_PARAM_REQ;
		m.param.timing_advance = ((const struct l1ctl_par_req *)p)->ta & 0x3Fu;
		m.param.tx_power = ((const struct l1ctl_par_req *)p)->tx_power;
		break;
	case L1CTL_CRYPTO_REQ: {
		const struct l1ctl_crypto_req *req = (const struct l1ctl_crypto_req *)p;

		if (n < sizeof(*req) || req->key_len > GSM_L1_KEY_BYTES)
			return -EINVAL;
		m.type = GSM_L1_CRYPTO_REQ;
		m.crypto.chan_nr = dm_chan_nr;
		m.crypto.algo = req->algo;
		m.crypto.key_len = req->key_len;
		memcpy(m.crypto.key, req->key, req->key_len);
		break;
	}
	case L1CTL_NEIGH_PM_REQ: {
		const struct l1ctl_neigh_pm_req *req = (const struct l1ctl_neigh_pm_req *)p;
		unsigned int at = 0;

		if (n < sizeof(*req))
			return -EINVAL;
		/* The layer takes a dozen cells at a time; each part is answered by itself. */
		while (at < req->n) {
			struct gsm_l1_msg part;

			memset(&part, 0, sizeof(part));
			part.type = GSM_L1_NEIGH_PM_REQ;
			for (; part.neigh_pm_req.n < GSM_L1_NEIGH_MAX && at < req->n; at++) {
				struct gsm_l1_channel c;

				if (!channel_of(ntohs(req->band_arfcn[at]), &c))
					continue;
				part.neigh_pm_req.n_cells[part.neigh_pm_req.n].c = c;
				part.neigh_pm_req.n_cells[part.neigh_pm_req.n].tn = req->tn[at];
				part.neigh_pm_req.n++;
			}
			if (part.neigh_pm_req.n > 0)
				queue(&part);
		}
		return 0;
	}
	case L1CTL_SIM_REQ: {
		uint8_t resp[MSG_MAX];
		int r;

		sims++;
		r = gsm_l1_sim(p, n, resp, sizeof(resp));

		/* The card's answer to the user's PIN (TELEPHONY_EVT_PIN): VERIFY CHV1 is
		 * A0 20 00 01, and its status word ends the response. The card does not say how
		 * many tries are left (11.11's "no access" is flat), so they are counted as
		 * layer23 does: three per PIN request, less one for every wrong one. */
		if (n >= 5 && p[0] == 0xA0 && p[1] == 0x20 && p[2] == 0x00 && p[3] == 0x01 && r >= 2) {
			uint8_t sw1 = resp[r - 2], sw2 = resp[r - 1];
			uint8_t result, tries = 0;

			if (sw1 == 0x90) {
				pin_fails = 0;
				result = TELEPHONY_PIN_OK;
			} else if (sw1 == 0x98 && sw2 == 0x40) {
				result = TELEPHONY_PIN_BLOCKED;
			} else {
				if (pin_fails < 3)
					pin_fails++;
				tries = (uint8_t)(3u - pin_fails);
				result = TELEPHONY_PIN_WRONG;
			}
			telephony_pin_result(result, tries);
		}
		send_l23(L1CTL_SIM_CONF, 0, resp, r > 0 ? (size_t)r : 0);
		return r > 0 ? 0 : r;
	}
	case L1CTL_TCH_MODE_REQ:
		/* Answered as asked: the layer runs signalling only, which is what the
		 * mobile app asks for until a call comes. */
		if (n < sizeof(struct l1ctl_tch_mode_req))
			return -EINVAL;
		send_l23(L1CTL_TCH_MODE_CONF, 0, p, sizeof(struct l1ctl_tch_mode_conf));
		return 0;
	case L1CTL_DM_FREQ_REQ:
	case L1CTL_TRAFFIC_REQ:
	case L1CTL_GPRS_UL_TBF_CFG_REQ:
	case L1CTL_GPRS_DL_TBF_CFG_REQ:
	case L1CTL_GPRS_UL_BLOCK_REQ:
	case L1CTL_EXT_RACH_REQ:
		note_unsupported(h->msg_type);
		return -ENOTSUP;
	default:
		note_unsupported(h->msg_type);
		return -EINVAL;
	}
	return queue(&m);
}

/* ---- the worker ---- */

static volatile bool stopping; /* l1_stop() seen by the worker */

static void *worker(void *arg) {
	int ret = gsm_l1_start(on_ind, NULL);

	(void)arg;
	pthread_mutex_lock(&lock);
	started = ret == 0 ? 1 : ret;
	pthread_cond_broadcast(&ready);
	pthread_mutex_unlock(&lock);
	printf("telephony: l1 start %d\n", ret);
	fflush(stdout);
	if (ret != 0)
		return NULL;
	while (!stopping)
		gsm_l1_work(WORK_MS);
	gsm_l1_stop();
	printf("telephony: l1 stop\n");
	fflush(stdout);
	return NULL;
}

void l1_stop(void) {
	stopping = true;
}

int l1_start(void) {
	pthread_t tid;
	int ret;

	osmo_l1ctl_inproc_set_sink(from_l23, NULL);
	ret = -pthread_create(&tid, NULL, worker, NULL);
	if (ret == 0)
		pthread_detach(tid);
	return ret;
}

uint32_t l1_dropped(void) {
	return dropped;
}

void l1_report(void) {
	static const char *const req_names[] = {"reset", "pm", "fbsb", "ccch_mode", "rach", "dm_est",
	                                        "dm_rel", "data", "param", "crypto", "neigh_pm"};
	static const char *const ind_names[] = {"reset", "pm", "fbsb", "rach", "data_conf", "data_ind",
	                                        "neigh_pm"};

	printf("telephony: l1 requests");
	for (unsigned int i = 0; i < sizeof(reqs) / sizeof(reqs[0]); i++)
		printf(" %s=%lu", req_names[i], (unsigned long)reqs[i]);
	printf(" sim=%lu sched_resets=%lu | indications", (unsigned long)sims, (unsigned long)sched_resets);
	for (unsigned int i = 0; i < sizeof(inds) / sizeof(inds[0]); i++)
		printf(" %s=%lu", ind_names[i], (unsigned long)inds[i]);
	printf("\n");
}
