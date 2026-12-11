/* SPDX-License-Identifier: MIT */
/* The SDK's Java calls (fw89/java.h) on javad's bus endpoint and the buffers of java/java.h. */
#include <assert.h>
#include <errno.h>
#include <string.h>

#include <fw89/input.h>
#include <fw89/java.h>

#include "bus/bus.h"
#include "java/java.h"

#include "sdk_port.h"

#define TIMEOUT_MS 500

static int call(uint16_t type, const struct java_req *req, struct java_status *out) {
	struct bus *bus = sdk_port_bus();
	struct bus_msg reply;
	int n;

	if (!bus)
		return -ENOENT;
	n = bus_call(bus, BUS_EP_JAVA, type, req, req ? sizeof(*req) : 0, &reply, TIMEOUT_MS);
	if (n < 0)
		return n == -ETIMEDOUT ? -EBUSY : n;
	if (out) {
		memset(out, 0, sizeof(*out));
		if ((size_t)n >= sizeof(*out))
			memcpy(out, reply.data, sizeof(*out));
	}
	return reply.h.status;
}

/* An empty main class means a MIDlet suite (java/java.h). */
int fw89_java_run(const char *jar, const char *main_class) {
	struct java_req req;

	static_assert(FW89_JAVA_PATH_MAX == JAVA_PATH_MAX, "fw89/java.h follows java/java.h");
	if (!jar || !main_class || strlen(main_class) > FW89_JAVA_MAIN_MAX)
		return -EINVAL;
	memset(&req, 0, sizeof(req));
	if (jar[0] == '/') {
		/* A jar anywhere: the path is longer than a bus message, javad takes it staged. */
		int ret = java_run_path_set(jar);
		if (ret < 0)
			return ret;
		strcpy(req.path, JAVA_REQ_PATH);
	} else {
		if (strlen(jar) > FW89_JAVA_NAME_MAX || strchr(jar, '/'))
			return -EINVAL;
		strcpy(req.path, jar);
	}
	strcpy(req.main, main_class);
	return call(JAVA_REQ_RUN, &req, NULL);
}

int fw89_java_run_midlet(const char *jar) {
	return fw89_java_run(jar, "");
}

int fw89_java_stop(void) {
	return call(JAVA_REQ_STOP, NULL, NULL);
}

int fw89_java_status(struct fw89_java_status *out) {
	struct java_status st;
	int ret = call(JAVA_REQ_STATUS, NULL, &st);

	static_assert((int)FW89_JAVA_STUCK == (int)JAVA_STUCK, "fw89/java.h follows java/java.h");
	if (ret < 0)
		return ret;
	out->state = st.state;
	out->code = st.code;
	out->ms = st.ms;
	return 0;
}

int fw89_java_output(char *buf, size_t len) {
	return (int)java_output_read(buf, len);
}

int fw89_java_key(const struct fw89_key *key) {
	struct bus *bus = sdk_port_bus();
	struct java_key k;

	if (!bus || !key)
		return -ENOENT;
	static_assert(FW89_KEY_PRESS == 1 && FW89_KEY_RELEASE == 2 && FW89_KEY_REPEAT == 3 &&
	        FW89_KEY_LONG == 4, "java/java.h's event types follow enum fw89_key_type");
	memset(&k, 0, sizeof(k));
	/* The event's type is the MIDP launcher's (java/java.h): a long press is the phone's
	 * gesture, not a fourth kind of key event. */
	k.type = key->type == FW89_KEY_LONG ? 0 : key->type;
	k.game = (uint8_t)fw89_key_game(key);
	/* 0-9, 100 for *, 101 for # (java/java.h); 255 when the key is none of them. */
	k.digit = key->code >= FW89_KC_NUM0 && key->code <= FW89_KC_NUM9 ?
	        (uint8_t)(key->code - FW89_KC_NUM0) : key->code == FW89_KC_STAR ? 100 :
	        key->code == FW89_KC_HASH ? 101 : 255;
	k.role = key->role;
	k.code = key->code;
	return bus_send(bus, BUS_EP_JAVA, JAVA_REQ_KEY, &k, sizeof(k));
}

int fw89_java_frame_size(int *w, int *h) {
	return java_frame_size(w, h);
}

int fw89_java_frame(uint16_t *dst, int stride) {
	return java_frame_read(dst, stride);
}
