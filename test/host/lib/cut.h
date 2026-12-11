/* SPDX-License-Identifier: MIT */
/*
 * Simulated power cuts for the host tests of code that updates files on /data (D28).
 *
 * A test links cut.c and wraps the calls that change files:
 *   -Wl,--wrap=write,--wrap=pwrite,--wrap=fsync,--wrap=rename,--wrap=unlink
 * Each such call is one step; rename() is done the way NuttX does it (fs/vfs/fs_rename.c): an
 * existing target is unlinked in a step of its own before the rename. cut_run() runs a function
 * in a child process with a cut armed before step n: the child then dies there (CUT_STOP, after
 * writing half of a write's bytes with CUT_HALF) and the files stay as the cut left them, or the
 * step fails with EIO and the child goes on (CUT_FAIL; a rename then fails after removing the
 * target). The parent checks what a reader finds afterwards. Calling cut_run() with n = 1, 2, ...
 * until it reports CUT_NOT_REACHED covers every step.
 */
#ifndef FW89_TEST_CUT_H
#define FW89_TEST_CUT_H

enum cut_mode {
	CUT_STOP,
	CUT_HALF,
	CUT_FAIL,
	CUT_FAIL_ALL,  /* step n and every one after it fail */
	CUT_FAIL_ROFS, /* as CUT_FAIL_ALL, with EROFS: a read-only file system */
};

enum cut_result {
	CUT_NOT_REACHED, /* fn returned before step n */
	CUT_CUT,         /* the child died at step n */
	CUT_FAILED,      /* step n failed (CUT_FAIL) and fn returned */
	CUT_ERROR,       /* the child crashed or couldn't be started */
};

/* Arms a cut before the n-th step from now in this process (0: none). For CUT_FAIL(_ALL). */
void cut_arm(unsigned n, enum cut_mode mode);

/*
 * Runs fn(ctx) in a child process with the cut armed before its step n (1-based). *ret, if not
 * NULL, receives fn's return value (0..63) when fn returned.
 */
enum cut_result cut_run(unsigned n, enum cut_mode mode, int (*fn)(void *ctx), void *ctx, int *ret);

#endif
