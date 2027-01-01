/* SPDX-License-Identifier: MIT */
/*
 * /app, the installed packages (platform/appfs.h, D111): a read-only NuttX file system whose
 * directories and files the store gives. Registered with NuttX's mount table as "fw89app"
 * (os/nuttx/patches/0012-fw89-appfs.patch) and mounted at start-up.
 */
#include <nuttx/config.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/kmalloc.h>

#include <platform/appfs.h>

#define APPFS_MAGIC 0x46383941u

static const struct appfs_ops *g_ops;
static const char *const g_top[] = {"bin", "lib", "packages", "share"};
#define NTOP (sizeof(g_top) / sizeof(g_top[0]))

void appfs_register(const struct appfs_ops *ops) {
	g_ops = ops;
}

struct appfs_file {
	char path[2 * APPFS_NAME_MAX + 8];
	void *state; /* a made file's (appfs_ops.read) */
};

struct appfs_dir {
	struct fs_dirent_s base;
	char path[APPFS_NAME_MAX + 8];
	unsigned index;
};

static bool is_top(const char *p) {
	for (unsigned i = 0; i < NTOP; i++)
		if (!strcmp(p, g_top[i]))
			return true;
	return false;
}

/* A directory: "", a top one, or share/<bundle> with at least one file. */
static bool is_dir(const char *p) {
	if (!*p || is_top(p))
		return true;
	struct appfs_entry e;
	if (strncmp(p, "share/", 6) || strchr(p + 6, '/') || !g_ops)
		return false;
	if (!g_ops->hold(true))
		return false;
	int ret = g_ops->list(p, 0, &e);
	g_ops->hold(false);
	return ret == 0;
}

static int lookup(const char *p, struct appfs_entry *e) {
	if (!g_ops)
		return -ENOENT;
	if (!g_ops->hold(true))
		return -EBUSY;
	int ret = g_ops->lookup(p, e);
	g_ops->hold(false);
	return ret;
}

static int appfs_open(struct file *filep, const char *relpath, int oflags, mode_t mode) {
	(void)mode;
	struct appfs_entry e;
	if ((oflags & O_ACCMODE) != O_RDONLY)
		return -EROFS;
	if (strlen(relpath) >= sizeof(((struct appfs_file *)0)->path))
		return -ENAMETOOLONG;
	if (is_dir(relpath))
		return -EISDIR;
	int ret = lookup(relpath, &e);
	if (ret)
		return ret;
	struct appfs_file *f = kmm_zalloc(sizeof(*f));
	if (!f)
		return -ENOMEM;
	strcpy(f->path, relpath);
	filep->f_priv = f;
	return 0;
}

static int appfs_close(struct file *filep) {
	struct appfs_file *f = filep->f_priv;
	if (f->state && g_ops)
		g_ops->release(f->state);
	kmm_free(f);
	return 0;
}

/* The entry is looked up for every read: the store may have moved it meanwhile. */
static ssize_t appfs_read(struct file *filep, char *buf, size_t len) {
	struct appfs_file *f = filep->f_priv;
	struct appfs_entry e;
	if (!g_ops)
		return -EIO;
	if (!g_ops->hold(true))
		return -EBUSY;
	ssize_t n = g_ops->lookup(f->path, &e) ? -EIO : 0;
	if (!n && !e.data) {
		g_ops->hold(false);
		/* Once some of it is read, READ tells the end from a file that is another one now. */
		if (!f->state && filep->f_pos >= (off_t)e.size)
			return 0;
		n = g_ops->read(f->path, &f->state, (uint32_t)filep->f_pos, buf,
		        len > UINT32_MAX ? UINT32_MAX : (uint32_t)len);
		if (n > 0)
			filep->f_pos += n;
		return n;
	}
	if (!n && filep->f_pos < (off_t)e.size) {
		n = (ssize_t)(e.size - filep->f_pos) < (ssize_t)len ? (ssize_t)(e.size - filep->f_pos)
		                                                     : (ssize_t)len;
		memcpy(buf, e.data + filep->f_pos, (size_t)n);
		filep->f_pos += n;
	}
	g_ops->hold(false);
	return n;
}

static off_t appfs_seek(struct file *filep, off_t offset, int whence) {
	struct appfs_file *f = filep->f_priv;
	struct appfs_entry e;
	off_t pos;
	int ret = lookup(f->path, &e);
	if (ret)
		return ret;
	pos = whence == SEEK_SET ? offset
	    : whence == SEEK_CUR ? filep->f_pos + offset
	    : whence == SEEK_END ? (off_t)e.size + offset
	                         : -1;
	if (pos < 0)
		return -EINVAL;
	filep->f_pos = pos;
	return pos;
}

static void fill_stat(struct stat *st, bool dir, uint32_t size) {
	memset(st, 0, sizeof(*st));
	st->st_mode = dir ? S_IFDIR | 0555 : S_IFREG | 0444;
	st->st_size = size;
	st->st_blksize = 4096;
	st->st_blocks = (size + 511) / 512;
}

static int appfs_dup(const struct file *oldp, struct file *newp) {
	struct appfs_file *f = kmm_malloc(sizeof(*f));
	if (!f)
		return -ENOMEM;
	memcpy(f, oldp->f_priv, sizeof(*f));
	f->state = NULL;
	newp->f_priv = f;
	return 0;
}

static int appfs_fstat(const struct file *filep, struct stat *st) {
	struct appfs_file *f = filep->f_priv;
	struct appfs_entry e;
	int ret = lookup(f->path, &e);
	if (!ret)
		fill_stat(st, false, e.size);
	return ret;
}

static int appfs_opendir(struct inode *mountpt, const char *relpath, struct fs_dirent_s **dir) {
	(void)mountpt;
	if (strlen(relpath) >= sizeof(((struct appfs_dir *)0)->path) || !is_dir(relpath))
		return -ENOENT;
	struct appfs_dir *d = kmm_zalloc(sizeof(*d));
	if (!d)
		return -ENOMEM;
	strcpy(d->path, relpath);
	*dir = &d->base;
	return 0;
}

static int appfs_closedir(struct inode *mountpt, struct fs_dirent_s *dir) {
	(void)mountpt;
	kmm_free(dir);
	return 0;
}

static int appfs_readdir(struct inode *mountpt, struct fs_dirent_s *dir, struct dirent *entry) {
	(void)mountpt;
	struct appfs_dir *d = (struct appfs_dir *)dir;
	if (!d->path[0]) {
		if (d->index >= NTOP)
			return -ENOENT;
		entry->d_type = DTYPE_DIRECTORY;
		strlcpy(entry->d_name, g_top[d->index++], sizeof(entry->d_name));
		return 0;
	}
	struct appfs_entry e;
	if (!g_ops)
		return -ENOENT;
	/* -ENOENT is the end of the directory: a list cut short would look whole. */
	if (!g_ops->hold(true))
		return -EBUSY;
	int ret = g_ops->list(d->path, d->index, &e);
	g_ops->hold(false);
	if (ret)
		return -ENOENT;
	d->index++;
	entry->d_type = e.dir ? DTYPE_DIRECTORY : DTYPE_FILE;
	strlcpy(entry->d_name, e.name, sizeof(entry->d_name));
	return 0;
}

static int appfs_rewinddir(struct inode *mountpt, struct fs_dirent_s *dir) {
	(void)mountpt;
	((struct appfs_dir *)dir)->index = 0;
	return 0;
}

static int appfs_bind(struct inode *driver, const void *data, void **handle) {
	(void)driver;
	(void)data;
	*handle = (void *)1;
	return 0;
}

static int appfs_unbind(void *handle, struct inode **driver, unsigned int flags) {
	(void)handle;
	(void)driver;
	(void)flags;
	return 0;
}

static int appfs_statfs(struct inode *mountpt, struct statfs *buf) {
	(void)mountpt;
	memset(buf, 0, sizeof(*buf));
	buf->f_type = APPFS_MAGIC;
	buf->f_bsize = 4096;
	buf->f_namelen = APPFS_NAME_MAX;
	if (g_ops) {
		uint32_t total, avail;
		g_ops->space(&total, &avail);
		buf->f_blocks = total / 4096;
		buf->f_bfree = buf->f_bavail = avail / 4096;
	}
	return 0;
}

static int appfs_stat(struct inode *mountpt, const char *relpath, struct stat *st) {
	(void)mountpt;
	struct appfs_entry e;
	if (is_dir(relpath)) {
		fill_stat(st, true, 0);
		return 0;
	}
	int ret = lookup(relpath, &e);
	if (!ret)
		fill_stat(st, false, e.size);
	return ret;
}

const struct mountpt_operations g_fw89_appfs_operations = {
        .open = appfs_open,
        .close = appfs_close,
        .read = appfs_read,
        .seek = appfs_seek,
        .dup = appfs_dup,
        .fstat = appfs_fstat,
        .opendir = appfs_opendir,
        .closedir = appfs_closedir,
        .readdir = appfs_readdir,
        .rewinddir = appfs_rewinddir,
        .bind = appfs_bind,
        .unbind = appfs_unbind,
        .statfs = appfs_statfs,
        .stat = appfs_stat,
};

int fw89_appfs_mount(void) {
	int ret = mount(NULL, "/app", "fw89app", MS_RDONLY, NULL);
	if (ret < 0)
		syslog(LOG_WARNING, "app: /app not mounted: %d\n", errno);
	return ret;
}
