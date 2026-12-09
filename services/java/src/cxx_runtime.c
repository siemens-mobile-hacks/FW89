/* SPDX-License-Identifier: MIT */
/*
 * What the VM's C++ needs of a runtime (it is built without exceptions and RTTI, and has no
 * libstdc++): the guards of function-local statics. The VM runs on one thread of the host, so
 * an initializer is never run twice.
 */
int __cxa_guard_acquire(int *guard) {
	if (*guard)
		return 0;
	*guard = 1;
	return 1;
}

void __cxa_guard_release(int *guard) {
	(void)guard;
}

void __cxa_guard_abort(int *guard) {
	*guard = 0;
}
