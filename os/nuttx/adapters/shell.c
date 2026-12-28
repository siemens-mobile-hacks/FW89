/* SPDX-License-Identifier: MIT */
/*
 * The debug console's shell (platform/shell.h): one NSH session from apps/nshlib, fed line by
 * line by the console's reader (services/init), which keeps the port's AT and OBEX traffic and
 * FW89's own commands. nsh_system() would end the calling task with exit(), so the session is
 * made once and its lines go straight to nsh_parse(); "exit" is not built (CONFIG_NSH_DISABLE_EXIT).
 */
#include <nuttx/config.h>

#include <errno.h>
#include <pthread.h>

#include <nuttx/arch.h>
#include <nuttx/sched.h>

#include <platform/shell.h>

/* procfs holds a critical section over the whole stack scan. The caller's own stack
 * stays live across preemption, so let the radio interrupts run during the scan. */
int platform_shell_stack(size_t *size, size_t *used, void **base) {
#ifdef CONFIG_STACK_COLORATION
	struct tcb_s *self = nxsched_self();

	*base = self->stack_base_ptr;
	*size = self->adj_stack_size;
	*used = up_check_tcbstack(self, *size);
	return 0;
#else
	(void)size;
	(void)used;
	(void)base;
	return -ENOSYS;
#endif
}

#ifdef CONFIG_NSH_LIBRARY
#include "nsh.h"
#include "nsh_console.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static FAR struct console_stdio_s *session;

int platform_shell_run(char *line) {
	int ret;

	pthread_mutex_lock(&lock);
	if (!session)
		session = nsh_newconsole(false);
	ret = session ? nsh_parse(&session->cn_vtbl, line) : -ENOMEM;
	pthread_mutex_unlock(&lock);
	return ret;
}
#else
int platform_shell_run(char *line) {
	(void)line;
	return -ENOSYS;
}
#endif
