/* SPDX-License-Identifier: MIT */
/* The parts of NuttX's VFS that fs/fat uses; mountpt_operations has the order of the real one. */
#pragma once
#include <nuttx/config.h>

#define FIOC_FILEPATH   1
#define FIOC_FATEXTENTS 2

struct inode;

struct geometry {
	bool geo_available, geo_mediachanged, geo_writeenabled;
	uint32_t geo_nsectors;
	uint16_t geo_sectorsize;
};

struct file {
	int f_oflags;
	off_t f_pos;
	struct inode *f_inode;
	void *f_priv;
};

struct fs_dirent_s {
	struct inode *fd_root;
};

struct block_operations {
	int (*open)(struct inode *);
	int (*close)(struct inode *);
	ssize_t (*read)(struct inode *, unsigned char *, off_t, unsigned);
	ssize_t (*write)(struct inode *, const unsigned char *, off_t, unsigned);
	int (*geometry)(struct inode *, struct geometry *);
};

struct inode {
	void *i_private;
	union {
		const struct block_operations *i_bops;
	} u;
};

struct mountpt_operations {
	int (*open)(struct file *, const char *, int, mode_t);
	int (*close)(struct file *);
	ssize_t (*read)(struct file *, char *, size_t);
	ssize_t (*write)(struct file *, const char *, size_t);
	off_t (*seek)(struct file *, off_t, int);
	int (*ioctl)(struct file *, int, unsigned long);
	void *mmap;
	int (*truncate)(struct file *, off_t);
	void *poll, *readv, *writev;
	int (*sync)(struct file *);
	int (*dup)(const struct file *, struct file *);
	int (*fstat)(const struct file *, struct stat *);
	void *fchstat;
	int (*opendir)(struct inode *, const char *, struct fs_dirent_s **);
	int (*closedir)(struct inode *, struct fs_dirent_s *);
	int (*readdir)(struct inode *, struct fs_dirent_s *, struct dirent *);
	int (*rewinddir)(struct inode *, struct fs_dirent_s *);
	int (*bind)(struct inode *, const void *, void **);
	int (*unbind)(void *, struct inode **, unsigned);
	int (*statfs)(struct inode *, struct statfs *);
	int (*unlink)(struct inode *, const char *);
	int (*mkdir)(struct inode *, const char *, mode_t);
	int (*rmdir)(struct inode *, const char *);
	int (*rename)(struct inode *, const char *, const char *);
	int (*stat)(struct inode *, const char *, struct stat *);
	void *chstat;
};

static inline int inode_getpath(struct inode *inode, char *path, size_t len) {
	(void)inode;
	if (len)
		*path = 0;
	return 0;
}
