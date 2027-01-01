/* SPDX-License-Identifier: MIT */
#include "port.h"
#include <fw89/bluetooth.h>
#include <fw89/device.h>
#include <string.h>

static void address(char *out, const char *in) {
	while (*in) {
		if (*in != ':' && *in != '-')
			*out++ = *in;
		in++;
	}
	*out = 0;
}

/* SDK device queries run on the UI thread. The VM reads only the snapshots. */
void nano_update(struct game *g) {
	unsigned mv = fw89_battery_millivolts();
	pthread_mutex_lock(&g->mutex);
	g->mv = mv;
	bool scan = g->scan;
	g->scan = false;
	pthread_mutex_unlock(&g->mutex);
	if (!g->bluetooth || !fw89_bluetooth_is_supported())
		return;
	struct fw89_bluetooth_status bt;
	fw89_bluetooth_get_status(&bt);
	if (scan && bt.state == FW89_BLUETOOTH_READY)
		fw89_bluetooth_start_search();
	static struct fw89_bluetooth_device found[8];
	int count = fw89_bluetooth_get_found_devices(found, 8);
	nj_bt_local local = {0};
	if (bt.state == FW89_BLUETOOTH_READY || bt.state == FW89_BLUETOOTH_SEARCHING) {
		address(local.address, bt.address);
		fw89_bluetooth_get_name(local.name, sizeof(local.name));
		local.discoverable = fw89_bluetooth_is_visible() ? 0x9e8b33 : 0x9e8b00;
	}
	pthread_mutex_lock(&g->mutex);
	g->local = local;
	g->peers = count < 0 ? 0 : count > 8 ? 8 : count;
	for (int i = 0; i < g->peers; i++) {
		address(g->peer[i].address, found[i].address);
		strcpy(g->peer[i].name, found[i].name);
	}
	pthread_mutex_unlock(&g->mutex);
}

static nj_status local_device(void *arg, nj_bt_local *out) {
	struct game *g = arg;
	pthread_mutex_lock(&g->mutex);
	*out = g->local;
	pthread_mutex_unlock(&g->mutex);
	return *out->address ? NJ_OK : NJ_ERR_UNSUPPORTED;
}
static int inquiry(void *arg, nj_bt_device *out, int max, nj_u4 duration) {
	struct game *g = arg;
	pthread_mutex_lock(&g->mutex);
	nj_u4 now = nano_ms(g);
	if (duration && (!g->last_scan || now - g->last_scan > 12000)) {
		g->scan = true;
		g->last_scan = now;
	}
	int n = max < g->peers ? max : g->peers;
	if (n > 0)
		memcpy(out, g->peer, n * sizeof(*out));
	pthread_mutex_unlock(&g->mutex);
	return n;
}
static const nj_sensor_desc voltage = {.url = "sensor:voltage;context=device;model=battery",
        .quantity = "voltage",
        .context = "device",
        .model = "battery",
        .channels = 1,
        .channel_names = {"voltage"},
        .units = {"V"},
        .min_values = {0},
        .max_values = {6},
        .resolutions = {0.001},
        .max_rate_hz = 1};
static int sensors(void *arg, nj_sensor_desc *out, int max) {
	struct game *g = arg;
	pthread_mutex_lock(&g->mutex);
	bool available = g->mv != 0;
	pthread_mutex_unlock(&g->mutex);
	if (!available || (out && max <= 0))
		return 0;
	if (out)
		*out = voltage;
	return 1;
}
static void *open_sensor(void *arg, const char *url, nj_u4 ms) {
	(void)ms;
	return !strcmp(url, voltage.url) ? arg : NULL;
}
static int sample(void *arg, void *handle, double *values, int max) {
	(void)handle;
	struct game *g = arg;
	pthread_mutex_lock(&g->mutex);
	unsigned mv = g->mv;
	pthread_mutex_unlock(&g->mutex);
	if (!mv || max < 1)
		return 0;
	values[0] = mv / 1000.0;
	return 1;
}
static void close_sensor(void *arg, void *handle) {
	(void)arg;
	(void)handle;
}
void nano_device(nj_port *p) {
	struct game *g = p->ud;
	p->sensor_list = sensors;
	p->sensor_open = open_sensor;
	p->sensor_read = sample;
	p->sensor_close = close_sensor;
	if (g->bluetooth) {
		p->bt_local = local_device;
		p->bt_inquiry = inquiry;
	}
}
