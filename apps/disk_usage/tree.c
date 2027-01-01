/* SPDX-License-Identifier: MIT */
#include "tree.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <fw89/fs.h>

#define HEAP_OVERHEAD 16

static size_t cost(const char *name) {
	return sizeof(struct tree_node) + strlen(name) + 1 + HEAP_OVERHEAD;
}

static struct tree_node *node_new(struct tree_scan *w, struct tree_node *parent, const char *name) {
	size_t len = strlen(name) + 1;
	struct tree_node *n = calloc(1, sizeof(*n) + len);
	if (!n)
		return NULL;
	memcpy(n->name, name, len);
	w->used += cost(name);
	if (parent) {
		n->parent = parent;
		n->next = parent->kids;
		parent->kids = n;
	}
	return n;
}

/* Without recursion: folders nest deeper than a thread's stack goes. Returns the bytes freed. */
static size_t free_all(struct tree_node *top) {
	size_t freed = 0;
	for (struct tree_node *n = top; n;) {
		if (n->kids) {
			struct tree_node *kid = n->kids;
			n->kids = kid->next;
			kid->next = NULL;
			kid->parent = n;
			n = kid;
			continue;
		}
		struct tree_node *up = n == top ? NULL : n->parent;
		freed += cost(n->name);
		free(n);
		n = up;
	}
	return freed;
}

void tree_free(struct tree_node *n) {
	free_all(n);
}

static void unlink_node(struct tree_node *n) {
	struct tree_node **at = &n->parent->kids;
	while (*at != n)
		at = &(*at)->next;
	*at = n->next;
}

/* The node after n in the tree under root, below n only if into. */
static struct tree_node *after(struct tree_node *n, const struct tree_node *root, bool into) {
	if (into && n->kids)
		return n->kids;
	while (n != root && !n->next)
		n = n->parent;
	return n == root ? NULL : n->next;
}

static void fold_small(struct tree_scan *w, struct tree_node *root) {
	for (struct tree_node *n = root->kids; n;) {
		if (n->busy || n->size >= w->small) {
			n = after(n, root, true);
			continue;
		}
		struct tree_node *next = after(n, root, false);
		n->parent->rest_bytes += n->size;
		n->parent->rest_files += n->files;
		unlink_node(n);
		w->used -= free_all(n);
		n = next;
	}
}

static void fit(struct tree_scan *w, struct tree_node *root) {
	while (w->used > w->limit / 4 * 3 && w->small <= UINT64_MAX / 4) {
		w->small *= 2;
		fold_small(w, root);
	}
}

static bool cancelled(struct tree_scan *w) {
	pthread_mutex_lock(&w->lock);
	bool c = w->cancel;
	pthread_mutex_unlock(&w->lock);
	return c;
}

static void add_file(struct tree_scan *w, struct tree_node *n, const char *name, uint64_t size) {
	n->files++;
	n->size += size;
	struct tree_node *f = size >= w->small ? node_new(w, n, name) : NULL;
	if (f) {
		f->size = size;
		f->files = 1;
	} else {
		n->rest_files++;
		n->rest_bytes += size;
	}
	pthread_mutex_lock(&w->lock);
	w->files++;
	if (w->post && !(w->files % 32))
		w->post(w->signal);
	w->bytes += size;
	pthread_mutex_unlock(&w->lock);
}

/* The entries of n, whose path is path; folders are left busy, to be read later. */
static int read_folder(struct tree_scan *w, struct tree_node *root, struct tree_node *n, char *path) {
	size_t len = strlen(path);
	pthread_mutex_lock(&w->lock);
	snprintf(w->at, sizeof(w->at), "%s", fw89_path_file_name(path));
	pthread_mutex_unlock(&w->lock);
	DIR *d = opendir(path);
	if (!d) {
		n->partial = true;
		return n == root ? -errno : 0;
	}
	int err = 0;
	for (;;) {
		if (cancelled(w)) {
			err = -ECANCELED;
			break;
		}
		errno = 0;
		struct dirent *e = readdir(d);
		if (!e) {
			n->partial |= errno != 0;
			break;
		}
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (len + 1 + strlen(e->d_name) >= TREE_PATH_MAX) {
			n->partial = true;
			continue;
		}
		/* stat() searches the folder again on FAT: not for what is known to be a folder. */
		bool dir = e->d_type == DT_DIR;
		struct stat st = {0};
		if (!dir) {
			sprintf(path + len, "/%s", e->d_name);
			int r = lstat(path, &st);
			int why = errno;
			path[len] = '\0';
			if (r != 0) {
				n->partial |= why != ENOENT;
				continue;
			}
			dir = S_ISDIR(st.st_mode);
		}
		if (dir) {
			struct tree_node *k = w->used < w->limit ? node_new(w, n, e->d_name) : NULL;
			if (k)
				k->dir = k->busy = true;
			else
				n->partial = true;
		} else if (S_ISREG(st.st_mode)) {
			add_file(w, n, e->d_name, (uint64_t)st.st_size);
		}
		if (w->used > w->limit)
			fit(w, root);
	}
	closedir(d);
	return err;
}

static struct tree_node *next_busy(struct tree_node *n) {
	while (n && !n->busy)
		n = n->next;
	return n;
}

void tree_scan_init(struct tree_scan *w) {
	memset(w, 0, sizeof(*w));
	w->limit = TREE_LIMIT;
	w->small = TREE_SMALL;
	pthread_mutex_init(&w->lock, NULL);
}

void tree_scan_cancel(struct tree_scan *w) {
	pthread_mutex_lock(&w->lock);
	w->cancel = true;
	pthread_mutex_unlock(&w->lock);
}

int tree_scan(struct tree_scan *w, const char *drive, struct tree_node **out) {
	char path[TREE_PATH_MAX];
	*out = NULL;
	if (strlen(drive) >= sizeof(path))
		return -ENAMETOOLONG;
	strcpy(path, drive);
	struct tree_node *root = node_new(w, NULL, drive);
	if (!root)
		return -ENOMEM;
	root->dir = root->busy = true;
	int err = read_folder(w, root, root, path);
	for (struct tree_node *n = root, *next = next_busy(root->kids); !err;) {
		if (next) {
			n = next;
			sprintf(path + strlen(path), "/%s", n->name);
			err = read_folder(w, root, n, path);
			next = next_busy(n->kids);
			continue;
		}
		n->busy = false;
		if (n == root)
			break;
		n->parent->size += n->size;
		n->parent->files += n->files;
		n->parent->partial |= n->partial;
		*strrchr(path, '/') = '\0';
		next = next_busy(n->next);
		n = n->parent;
	}
	if (err) {
		free_all(root);
		return err;
	}
	*out = root;
	return 0;
}

void tree_remove(struct tree_node *n) {
	for (struct tree_node *p = n->parent; p; p = p->parent) {
		p->size -= n->size;
		p->files -= n->files;
	}
	unlink_node(n);
	free_all(n);
}

bool tree_path(const struct tree_node *n, char *out, size_t len) {
	size_t need = 0;
	for (const struct tree_node *p = n; p; p = p->parent)
		need += strlen(p->name) + 1;
	if (need > len)
		return false;
	char *at = out + need - 1;
	*at = '\0';
	for (const struct tree_node *p = n; p; p = p->parent) {
		size_t l = strlen(p->name);
		at -= l;
		memcpy(at, p->name, l);
		if (p->parent)
			*--at = '/';
	}
	return true;
}

static int larger(const void *a, const void *b) {
	const struct tree_node *x = *(struct tree_node *const *)a, *y = *(struct tree_node *const *)b;
	if (x->size != y->size)
		return x->size > y->size ? -1 : 1;
	return strcmp(x->name, y->name);
}

struct tree_node **tree_sorted(const struct tree_node *n, unsigned *count) {
	unsigned c = 0;
	for (const struct tree_node *k = n->kids; k; k = k->next)
		c++;
	*count = 0;
	struct tree_node **v = c ? malloc(c * sizeof(*v)) : NULL;
	if (!v)
		return NULL;
	for (struct tree_node *k = n->kids; k; k = k->next)
		v[(*count)++] = k;
	qsort(v, c, sizeof(*v), larger);
	return v;
}
