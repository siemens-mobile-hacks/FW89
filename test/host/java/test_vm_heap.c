/* SPDX-License-Identifier: MIT */
/* Model a best-fit heap with one large block, a second hole, and scattered small holes. */
#include "java_internal.h"
#include "vm_heap.h"
#include "../lib/check.h"

#define MIB (1024u * 1024u)
#define STACK (JAVA_VM_STACK_BYTES + 64u * 1024u)

static size_t total, large, second;

static struct java_heap_room probe(size_t bytes) {
	if (bytes > large)
		return (struct java_heap_room){0};
	size_t tail = large - bytes;
	return (struct java_heap_room){.free_bytes = total - bytes,
	        .largest = tail > second ? tail : second};
}

int main(void) {
	total = large = 10 * MIB;
	CHECK_INT(java_heap_capacity(0, probe), 6 * MIB);

	/* Even a nominal 6 MiB hole cannot hold PCSL's full chunk. */
	large = 6 * MIB;
	second = MIB;
	CHECK_INT(java_heap_capacity(0, probe), 5 * MIB);

	/* A native thread stack can split the block that looked big enough at launch. */
	large = 4 * MIB + 64 * 1024;
	CHECK_INT(java_heap_capacity(0, probe), 4 * MIB);
	large -= STACK;
	total -= STACK;
	CHECK_INT(java_heap_capacity(STACK, probe), 3 * MIB);

	/* The reserve can be scattered. Its largest hole must still fit the bitmap. */
	large = 2 * MIB + JAVA_HEAP_EXTRA;
	second = MIB / 16;
	CHECK_INT(java_heap_capacity(STACK, probe), 0);
	second = MIB / 4;
	CHECK_INT(java_heap_capacity(STACK, probe), 2 * MIB);

	/* The minimum receives the same reserve check as larger capacities.
	   The thread stack is charged to the reserve exactly once. */
	total = 2 * MIB + JAVA_HEAP_RESERVE_BYTES - STACK;
	CHECK_INT(java_heap_capacity(0, probe), 0);
	CHECK_INT(java_heap_capacity(STACK, probe), 2 * MIB);
	total--;
	CHECK_INT(java_heap_capacity(STACK, probe), 0);

	/* EL71 RAM boot after Back from the FLV: the free bytes are fragmented. */
	total = 5403008;
	large = 2370096;
	CHECK_INT(java_heap_capacity(STACK, probe), 2 * MIB);
	large = 2 * MIB;
	CHECK_INT(java_heap_capacity(STACK, probe), 0);
	total = 6 * MIB;
	large = 3 * MIB + JAVA_HEAP_EXTRA;
	CHECK_INT(java_heap_capacity(STACK, probe), 3 * MIB);
	large = 5 * MIB;
	CHECK_INT(java_heap_capacity(STACK, probe), 4 * MIB);
	return check_result("VM heap");
}
