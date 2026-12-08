/* SPDX-License-Identifier: MIT */
/* The SDK's Java calls (fw89/java.h) on javad's bus endpoint and output buffer. */
#include <errno.h>
#include <string.h>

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

int fw89_java_run(const char *jar, const char *main_class) {
	struct java_req req;

	if (!jar || !main_class || strlen(jar) > FW89_JAVA_NAME_MAX ||
	        strlen(main_class) > FW89_JAVA_MAIN_MAX || strchr(jar, '/'))
		return -EINVAL;
	memset(&req, 0, sizeof(req));
	strcpy(req.path, jar);
	strcpy(req.main, main_class);
	return call(JAVA_REQ_RUN, &req, NULL);
}

int fw89_java_stop(void) {
	return call(JAVA_REQ_STOP, NULL, NULL);
}

int fw89_java_status(struct fw89_java_status *out) {
	struct java_status st;
	int ret = call(JAVA_REQ_STATUS, NULL, &st);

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
