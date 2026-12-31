/* SPDX-License-Identifier: MIT */
/* What fs/sieffs/sieffs_vfs.c takes from NuttX, as far as test_binding.c runs it. */
#pragma once

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define CONFIG_FS_SIEFFS_LAYOUT     0
#define CONFIG_FS_SIEFFS_NAME       "FFS_0"
#define CONFIG_FS_SIEFFS_CHUNK_SIZE 2048
/* The S66 and SK65 volumes are written. */
#define CONFIG_PMB887X_SGOLD_FULL 1

#define FAR
#define CODE
#define OK 0
#define DTYPE_DIRECTORY DT_DIR
#define DTYPE_FILE      DT_REG
#define DTYPE_UNKNOWN   DT_UNKNOWN

#include <sched.h>
struct tcb_s {
	struct tcb_s *next; /* in the wait list, the most urgent first */
	void *waitobj;
	int sched_priority;
};
typedef struct {
	struct {
		pid_t holder; /* the thread that holds it, or 0 */
		struct {
			struct tcb_s *head;
		} waitlist;
	} sem;
} mutex_t;
#define SEM_WAITLIST(s)    (&(s)->waitlist)
#define dq_peek(q)         ((q)->head)
#define nxmutex_init(m)    (*(m) = (mutex_t){0})
#define nxmutex_destroy(m) ((void)(m))
int nxmutex_lock(mutex_t *m);
int nxmutex_trylock(mutex_t *m);
#define nxmutex_is_hold(m)    ((m)->sem.holder == nxsched_gettid())
#define nxmutex_get_holder(m) ((m)->sem.holder ? (m)->sem.holder : -1)
struct tcb_s *nxsched_get_tcb(pid_t pid);
#define sched_lock()   ((void)0)
#define sched_unlock() ((void)0)
int nxsched_get_param(pid_t pid, struct sched_param *p);
int nxsched_set_param(pid_t pid, const struct sched_param *p);
#define nxsched_usleep(us) ((void)(us))
typedef int irqstate_t;
#define enter_critical_section()  0
#define leave_critical_section(f) ((void)(f))
int nxmutex_unlock(mutex_t *m);
pid_t nxsched_gettid(void);

struct mtd_geometry_s {
	uint32_t blocksize, erasesize, neraseblocks;
};
struct mtd_dev_s {
	int unused;
};
#define _MTDIOC(n)      (0x100 + (n))
#define MTDIOC_GEOMETRY _MTDIOC(1)
ssize_t MTD_READ(struct mtd_dev_s *dev, off_t off, size_t n, uint8_t *buf);
ssize_t MTD_BWRITE(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf);
int MTD_ERASE(struct mtd_dev_s *dev, off_t block, size_t n);
int MTD_IOCTL(struct mtd_dev_s *dev, int cmd, unsigned long arg);

struct mountpt_operations;
struct inode {
	void *i_private;
	union {
		struct mtd_dev_s *i_mtd;
		const struct mountpt_operations *i_mops;
	} u;
};
#define INODE_IS_MTD(i)     ((void)(i), true)
#define INODE_IS_MOUNTPT(i) ((void)(i), true)

struct file {
	int f_oflags;
	off_t f_pos;
	struct inode *f_inode;
	void *f_priv;
};
struct fs_dirent_s {
	struct inode *fd_root;
};
struct stat;
struct statfs;
struct mountpt_operations {
	int (*open)(struct file *f, const char *path, int oflags, mode_t mode);
	int (*close)(struct file *f);
	ssize_t (*read)(struct file *f, char *buf, size_t n);
	ssize_t (*write)(struct file *f, const char *buf, size_t n);
	off_t (*seek)(struct file *f, off_t off, int whence);
	void *ioctl, *mmap;
	int (*truncate)(struct file *f, off_t size);
	void *poll, *readv, *writev;
	int (*sync)(struct file *f);
	int (*dup)(const struct file *from, struct file *to);
	int (*fstat)(const struct file *f, struct stat *st);
	void *fchstat;
	int (*opendir)(struct inode *mount, const char *path, struct fs_dirent_s **dir);
	int (*closedir)(struct inode *mount, struct fs_dirent_s *dir);
	int (*readdir)(struct inode *mount, struct fs_dirent_s *dir, struct dirent *entry);
	int (*rewinddir)(struct inode *mount, struct fs_dirent_s *dir);
	int (*bind)(struct inode *driver, const void *data, void **handle);
	int (*unbind)(void *handle, struct inode **driver, unsigned flags);
	int (*statfs)(struct inode *mount, struct statfs *st);
	int (*unlink)(struct inode *mount, const char *path);
	int (*mkdir)(struct inode *mount, const char *path, mode_t mode);
	int (*rmdir)(struct inode *mount, const char *path);
	int (*rename)(struct inode *mount, const char *from, const char *to);
	int (*stat)(struct inode *mount, const char *path, struct stat *st);
	int (*chstat)(struct inode *mount, const char *path, const struct stat *st, int flags);
};
extern const struct mountpt_operations g_sieffs_operations;

struct inode_search_s {
	struct inode *node;
};
#define SETUP_SEARCH(d, path, flag) ((void)(path), (d)->node = NULL)
#define RELEASE_SEARCH(d)           ((void)(d))
int inode_find(struct inode_search_s *d);
void inode_release(struct inode *node);
int file_get(int fd, struct file **f);
void file_put(struct file *f);
#define CH_STAT_MTIME 1
#define CH_STAT_MODE  2

void *fs_heap_malloc(size_t n);
void *fs_heap_zalloc(size_t n);
void fs_heap_free(void *p);
