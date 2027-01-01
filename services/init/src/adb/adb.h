// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

#define ADB_MAX     4096
#define ADB_STREAMS 5
struct adb_io {
	void *ctx;
	// Read at most n bytes. Zero on timeout, negative on disconnect.
	int (*read)(void *, void *, size_t, int);
	bool (*write)(void *, const void *, size_t);
	bool auth;
	const char *model;
};
struct adb_job {
	int input, output, error;
	pid_t pid;
};
void adb_usb_init(void);
// False once the session is over: what is left of its last packet belongs to no other.
bool adb_usb_poll(const struct adb_io *io);
int adb_run(struct adb_io io);
bool adb_spawn(struct adb_job *, const char *service);
void adb_stop(struct adb_job *);
int adb_service(const char *service);
int adb_internet(void);
int adb_sync(void);
void adb_files_changed(void);
int adb_command(char *line);
int adb_logs(bool follow);
bool adb_token(uint8_t token[20]);
bool adb_verify(uint8_t token[20], const uint8_t sig[256]);
int adb_exit_code(struct adb_job *);
int adb_keyevent(const char *name);
int adb_display(void);
int adb_install_ram(bool raw);
int adb_screenshot(void);
int adb_control(int argc, char **argv);
const char *adb_model(void);
void adb_serial(int fd, const uint32_t *rates, size_t count);
bool adb_signature(const uint8_t modulus[256], const uint8_t token[20], const uint8_t sig[256]);
int adb_listener_command(int argc, char **argv);
