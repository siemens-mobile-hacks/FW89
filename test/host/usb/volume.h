/* SPDX-License-Identifier: MIT */
/* usb_files.c's file calls on a sieffs volume at /data, as sieffs_vfs.c with NuttX patch 0016. */
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

extern bool phone; /* who is calling */

int vol_open(const char *name, int flags, ...);
int vol_close(int fd);
ssize_t vol_read(int fd, void *p, size_t n);
ssize_t vol_write(int fd, const void *p, size_t n);
off_t vol_lseek(int fd, off_t pos, int whence);
int vol_ftruncate(int fd, off_t size);
int vol_fsync(int fd);
int vol_fstat(int fd, struct stat *st);
int vol_stat(const char *name, struct stat *st);
int vol_rename(const char *from, const char *to);
int vol_unlink(const char *name);
int vol_mkdir(const char *name, mode_t mode);
int vol_rmdir(const char *name);
int vol_access(const char *name, int mode);
int vol_statfs(const char *name, struct statfs *st);
DIR *vol_opendir(const char *name);
struct dirent *vol_readdir(DIR *dir);
int vol_closedir(DIR *dir);
int vol_dirfd(DIR *dir);

#ifndef VOLUME_IMPL
#define open(...)      vol_open(__VA_ARGS__)
#define close(...)     vol_close(__VA_ARGS__)
#define read(...)      vol_read(__VA_ARGS__)
#define write(...)     vol_write(__VA_ARGS__)
#define lseek(...)     vol_lseek(__VA_ARGS__)
#define ftruncate(...) vol_ftruncate(__VA_ARGS__)
#define fsync(...)     vol_fsync(__VA_ARGS__)
#define fstat(...)     vol_fstat(__VA_ARGS__)
#define stat(...)      vol_stat(__VA_ARGS__)
#define rename(...)    vol_rename(__VA_ARGS__)
#define unlink(...)    vol_unlink(__VA_ARGS__)
#define mkdir(...)     vol_mkdir(__VA_ARGS__)
#define rmdir(...)     vol_rmdir(__VA_ARGS__)
#define access(...)    vol_access(__VA_ARGS__)
#define statfs(...)    vol_statfs(__VA_ARGS__)
#define opendir(...)   vol_opendir(__VA_ARGS__)
#define readdir(...)   vol_readdir(__VA_ARGS__)
#define closedir(...)  vol_closedir(__VA_ARGS__)
#define dirfd(...)     vol_dirfd(__VA_ARGS__)
#endif
