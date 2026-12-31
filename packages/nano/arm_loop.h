// SPDX-License-Identifier: MIT
/* Included after Nano's loop decoder. ARM state, ARMv5TE. A block takes
 * (locals, iterations) and returns a branch ID and the iterations left. No calls,
 * safepoints, embedded heap addresses or branches to Java-supplied addresses. */
#include "port.h"
#include <fw89/runtime.h>

struct arm_loop {
	unsigned length, locals, stack, cost, guards;
	nj_u1 bytes[LOOP_BYTES + 3];
	nj_u4 branches[40];
	struct {
		nj_u1 slot, kind, depth;
		nj_u2 index;
	} receivers[20];
	nj_u4 code[8 + 1 + 20 * 12 + 2 + 8 + 3];
};

struct arm_regs {
	unsigned count;
	nj_u1 slots[8];
};

static unsigned arm_slot(struct arm_regs *regs, unsigned slot) {
	/* Leave r9 (platform register), r12 and r2 (scratch) alone. */
	static const unsigned numbers[] = {3, 4, 5, 6, 7, 8, 10, 11};
	unsigned i = 0;
	while (i < regs->count && regs->slots[i] != slot)
		++i;
	if (i == 8)
		return 0;
	if (i == regs->count)
		regs->slots[regs->count++] = slot;
	return numbers[i];
}

/* Internal branches use a bytecode budget in r1. Check it at the top and
 * at each backward destination. Between checks a path can traverse at most
 * the linear instruction count. Charge only completed statements so a
 * failed bounds check can replay the current expression. */
static int arm_emit(
        struct arm_loop *block, const nj_loop_plan *plan, unsigned locals, unsigned cost) {
	struct arm_regs regs = {0};
	nj_u4 *out = block->code;
	unsigned written = 0, exit_count = 0;
	nj_u2 exits[40], labels[20], jumps[20] = {0};
	/* Reserve one load per register. Unused words become NOPs. */
	*out++ = 0xe92d0df0; // push {r4-r8,r10,r11}
	nj_u4 *loads = out;
	out += 8;
	nj_u4 *top = out;
	int committed = 0;
	for (unsigned i = 0; i < plan->count; i++) {
		const nj_loop_op *u = plan->ops + i;
		int test = u->op >= LOOP_EQ && u->op <= LOOP_LEZ;
		int jump = u->op == LOOP_JUMP;
		int store = u->op == LOOP_IASTORE || u->op == LOOP_BASTORE;
		unsigned d = test || jump ? 0 : arm_slot(&regs, u->dst);
		unsigned a = arm_slot(&regs, u->a), b = arm_slot(&regs, u->b);
		if (!a || !b || (!test && !jump && !d))
			return 0;
		static const unsigned cond[] = {0, 1, 11, 10, 12, 13};
		unsigned charge = 0;
		labels[i] = out - block->code;
		if (plan->flow) {
			nj_loop_origin origin = plan->origin[i];
			unsigned next = i + 1 < plan->count ? plan->origin[i + 1].insns : cost - 1;
			charge = next - origin.insns;
			if (!i || (plan->back_targets & (1u << i))) {
				*out++ = 0xe3510000 | cost; // cmp r1,#cost
				block->branches[exit_count] = origin.at;
				*out++ = 0x33811400 | (exit_count + 1); // orrlo
				exits[exit_count++] = out - block->code;
				*out++ = 0x3a000000; // blo
			}
		}
		if (test || jump) {
			if (!plan->flow && (committed || u->dst || jump))
				return 0;
			if (charge)
				*out++ = 0xe2411000 | charge; // sub r1,r1,#charge
			unsigned cc = 0xe0000000;
			if (test) {
				*out++ = (u->op >= LOOP_EQZ ? 0xe3500000 : (0xe1500000 | b)) | a << 16;
				cc = cond[(u->op - LOOP_EQ) % 6] << 28;
			}
			if (u->dst) {
				jumps[i] = out - block->code;
			} else {
				block->branches[exit_count] = u->value;
				*out++ = cc | 0x03811400 | (exit_count + 1);
				exits[exit_count++] = out - block->code;
			}
			*out++ = cc | 0x0a000000;
			continue;
		}
		switch (u->op) {
			case LOOP_SELECT: {
				unsigned op = plan->condition;
				*out++ = (op >= LOOP_EQZ ? 0xe3500000 : (0xe1500000 | b)) | a << 16;
				*out++ = 0xe59f0004 | d << 12; // ldr d,[pc,#4]
				*out++ = cond[(op - LOOP_EQ) % 6] << 28 | 0x059f0004 | d << 12;
				*out++ = 0xea000001; // skip both literal words
				*out++ = plan->values[0];
				*out++ = plan->values[1];
				break;
			}
			case LOOP_LENGTH: {
				/* Require a matching invariant receiver validated by the decoder
				 * on this invocation, even when reusing generated code. */
				unsigned j = 0;
				for (; j < plan->count; j++) {
					const nj_loop_op *v = plan->ops + j;
					if (((v->op >= LOOP_IALOAD && v->op <= LOOP_SASTORE) || v->op == LOOP_BOOL) &&
					        v->a == u->a && !v->value)
						break;
				}
				if (j == plan->count)
					return 0;
				*out++ = 0xe5900000 | a << 16 | d << 12 | offsetof(nj_object, length);
				break;
			}
			case LOOP_CONST:
				if (u->value <= 255) {
					*out++ = 0xe3a00000 | d << 12 | u->value;
				} else {
					*out++ = 0xe59f0000 | d << 12; // ldr d,[pc]
					*out++ = 0xea000000;           // skip literal
					*out++ = u->value;
				}
				break;
			case LOOP_STORE:
				*out++ = 0xe1a00000 | d << 12 | a;
				break;
			case LOOP_AND_K:
				if (u->value > 255)
					return 0;
				*out++ = 0xe2000000 | a << 16 | d << 12 | u->value;
				break;
			case LOOP_INC:
			case LOOP_ADD_K:
				if (u->op == LOOP_INC)
					a = d;
				if (u->value <= 255)
					*out++ = 0xe2800000 | a << 16 | d << 12 | u->value;
				else if (0u - u->value <= 255)
					*out++ = 0xe2400000 | a << 16 | d << 12 | (0u - u->value);
				else
					return 0;
				break;
			case LOOP_ADD:
			case LOOP_SUB:
			case LOOP_AND:
			case LOOP_OR:
			case LOOP_XOR: {
				unsigned opcode = u->op == LOOP_ADD   ? 4
				                  : u->op == LOOP_SUB ? 2
				                  : u->op == LOOP_AND ? 0
				                  : u->op == LOOP_OR  ? 12
				                                      : 1;
				*out++ = 0xe0000000 | opcode << 21 | a << 16 | d << 12 | b;
				break;
			}
			case LOOP_MUL:
				*out++ = 0xe00c0090 | b << 8 | a; // ARMv5 requires Rd != Rm
				*out++ = 0xe1a0000c | d << 12;
				break;
			case LOOP_STRLEN:
			case LOOP_CHARAT:
				/* Record the call site, never the receiver or method pointer. */
				block->receivers[block->guards].slot = u->a;
				block->receivers[block->guards].kind = u->op;
				block->receivers[block->guards].depth = u->value >> 16;
				block->receivers[block->guards++].index = (nj_u2)u->value;
				if (u->op == LOOP_STRLEN) {
					*out++ = 0xe5900000 | a << 16 | d << 12 | offsetof(nj_object, length);
					break;
				}
				goto bounds;
			case LOOP_BOOL:
			case LOOP_IALOAD:
			case LOOP_IASTORE:
			case LOOP_BASTORE:
				if (u->value || u->a >= locals)
					return 0;
				block->receivers[block->guards].slot = u->a;
				block->receivers[block->guards++].kind = u->op == LOOP_BOOL ? NJ_ARRAY_T_BOOLEAN
				                                         : u->op == LOOP_BASTORE ? NJ_ARRAY_T_BYTE
				                                                                 : NJ_ARRAY_T_INT;
			bounds:
				if (!plan->flow && committed)
					return 0;
				*out++ = 0xe5902000 | a << 16 | offsetof(nj_object, length);
				*out++ = 0xe1500002 | b << 16;
				if (plan->flow) {
					block->branches[exit_count] = plan->origin[i].at;
					*out++ = 0x23811400 | (exit_count + 1); // orrhs
				}
				exits[exit_count++] = out - block->code;
				*out++ = 0x2a000000; // bhs (unsigned, includes negative indices)
				*out++ = 0xe5902000 | a << 16 | offsetof(nj_object, u);
				if (u->op == LOOP_CHARAT) {
					*out++ = 0xe0822080 | b;       // add r2,r2,b,lsl #1
					*out++ = 0xe1d200b0 | d << 12; // ldrh d,[r2]
					break;
				}
				if (u->op == LOOP_BOOL) {
					*out++ = 0xe7d20000 | d << 12 | b; // ldrb
					*out++ = 0xe3500000 | d << 16;     // cmp #0
					*out++ = 0x13a00001 | d << 12;     // movne #1
					break;
				}
				*out++ = (u->op == LOOP_BASTORE ? 0xe7c20000
				                 : store        ? 0xe7820100
				                                : 0xe7920100) |
				         d << 12 | b;
				break;
			default:
				return 0;
		}
		if (charge)
			*out++ = 0xe2411000 | charge;
		if (store)
			committed = 1;
		else if (u->dst < locals) {
			committed = 1;
			written |= 1u << d;
		}
	}
	*out++ = 0xe2511001; // subs r1,r1,#1 (outer goto or iteration)
	*out = (plan->flow ? 0xea000000 : 0x1a000000) | ((top - out - 2) & 0xffffff);
	++out;
	for (unsigned i = 0; i < plan->count; i++) {
		if (jumps[i]) {
			int offset = (int)labels[plan->ops[i].dst - 1] - jumps[i] - 2;
			block->code[jumps[i]] |= (unsigned)offset & 0xffffff;
		}
	}
	for (unsigned i = 0; i < exit_count; i++) {
		nj_u4 *branch = block->code + exits[i];
		*branch |= out - branch - 2;
	}
	for (unsigned i = 0; i < 8; i++) {
		loads[i] = 0xe1a00000;
		if (i >= regs.count || regs.slots[i] >= locals)
			continue;
		unsigned reg = arm_slot(&regs, regs.slots[i]);
		unsigned operand = reg << 12 | regs.slots[i] * sizeof(nj_value);
		loads[i] = 0xe5900000 | operand;
		if (written & (1u << reg))
			*out++ = 0xe5800000 | operand;
	}
	*out++ = 0xe1a00001;
	*out++ = 0xe8bd0df0;
	*out++ = 0xe12fff1e;
	fw89_instruction_cache_sync(block->code, (out - block->code) * sizeof(*out));
	return 1;
}

/* Bytecode identity includes the back edge. Constant-pool loads depend
 * on the caller's class and are deliberately excluded from this cache.
 * Never retain VM references across GC, save/load or class unloading. */
static unsigned arm_index(unsigned first, unsigned end) {
	return (first ^ (end >> 1)) & 15;
}

static int arm_enter(struct arm_loop *block, const nj_frame *fr, nj_u4 *pc, unsigned budget) {
	unsigned iterations = budget / block->cost;
	if (!iterations || iterations > 0xffffff)
		return 0;
	unsigned result = ((unsigned (*)(nj_value *, unsigned))block->code)(fr->locals, iterations);
	unsigned done = (iterations - (result & 0xffffff)) * block->cost;
	unsigned id = result >> 24;
	if (id) {
		/* All tagged exits resume at empty-stack boundaries. Check
		 * the destination in this method, even on a bytecode cache hit. */
		unsigned branch = block->branches[id - 1];
		unsigned offset = branch & 0xffff;
		if (offset < fr->m->code_len - *pc) {
			*pc += offset;
			done += branch >> 16;
		}
	}
	return done;
}

static int arm_cached(
        nj_vm *vm, nj_thread *th, const nj_frame *fr, nj_u4 *pc, unsigned end, unsigned budget) {
	unsigned first = *pc;
	struct game *g = vm->port->ud;
	if (!g || !g->blocks)
		return -1;
	struct arm_loop *block = g->blocks + arm_index(first, end);
	if (block->length != end - first + 3 || block->locals != fr->m->max_locals ||
	        block->stack != fr->m->max_stack ||
	        memcmp(block->bytes, fr->m->code + first, block->length))
		return -1;
	for (unsigned i = 0; i < block->guards; i++) {
		nj_ref obj = fr->locals[block->receivers[i].slot].r;
		unsigned kind = block->receivers[i].kind;
		if (kind == LOOP_STRLEN || kind == LOOP_CHARAT) {
			if (loop_string(vm, th, fr->m, fr->locals, NULL, block->receivers[i].depth,
			            block->receivers[i].index, block->receivers[i].slot) != kind ||
			        (obj->aflags & NJ_STR_WRAPPED))
				return -1;
			continue;
		}
		if (!obj || !nj_heap_owns_object_fast(vm, obj) || obj->kind != NJ_OBJ_ARRAY ||
		        (obj->aflags != kind &&
		                !(kind == NJ_ARRAY_T_BYTE && obj->aflags == NJ_ARRAY_T_BOOLEAN)))
			return -1;
	}
	return arm_enter(block, fr, pc, budget);
}

#include "arm_wide.h"

static int arm_compile(nj_vm *vm, const nj_frame *fr, const nj_loop_plan *plan, nj_u4 *pc,
        unsigned end, unsigned cost, unsigned budget) {
	unsigned first = *pc;
	struct game *g = vm->port->ud;
	int wide = plan->nwide && !plan->extra && !plan->flow;
	if (!g || plan->count > 20 || (!plan->cacheable && !wide))
		return -1;
	if (!g->blocks)
		g->blocks = calloc(16, sizeof(*g->blocks));
	if (!g->blocks)
		return -1;
	struct arm_loop *block = g->blocks + arm_index(first, end);
	block->length = block->guards = 0;
	if (wide ? !arm_wide(block, plan) : !arm_emit(block, plan, fr->m->max_locals, cost))
		return -1;
	block->locals = fr->m->max_locals;
	block->stack = fr->m->max_stack;
	block->cost = plan->flow ? 1 : cost;
	/* Wide constants and folded calls depend on the current slice. */
	if (wide || plan->extra)
		return arm_enter(block, fr, pc, budget);
	block->length = end - first + 3;
	memcpy(block->bytes, fr->m->code + first, block->length);
	return arm_enter(block, fr, pc, budget);
}

/* Called after dispatch, class initialization and receiver validation. Only
 * inline leaf methods that cannot throw, allocate, or enter a monitor. */
static inline int nano_leaf(
        nj_vm *vm, nj_thread *th, nj_method *m, nj_value *args, unsigned total, unsigned room) {
	const nj_u1 *c = m->code;
	unsigned n = m->code_len;
	if (!c || n < 4 || n > 7 || c[n - 1] != 0xac || m->ret_ptype != NJ_PT_INT ||
	        (m->flags & NJ_ACC_SYNCHRONIZED) || th->nframes >= NJ_MAX_FRAMES ||
	        m->max_locals < total || room < m->max_locals + m->max_stack + 4)
		return 0;
	nj_u4 a, b;
	if (total == 1 && !(m->flags & NJ_ACC_STATIC) && (n == 5 || n == 7) && c[0] == 0x2a &&
	        c[1] == 0xb4 && m->max_stack >= (n == 5 ? 1 : 2)) {
		const nj_field *f = nj_bc_instance_field(vm, m->owner, (c[2] << 8) | c[3]);
		nj_ref o = args->r;
		if (!f || f->ptype != NJ_PT_INT || !o || !nj_heap_owns_object_fast(vm, o) ||
		        o->size < f->offset + sizeof(a))
			return 0;
		memcpy(&a, (nj_u1 *)o + f->offset, sizeof(a));
		if (n == 5) {
			args->bits = a;
			return 1;
		}
		if (c[4] < 2 || c[4] > 8)
			return 0;
		b = c[4] - 3u;
	} else if (total == 2 && (m->flags & NJ_ACC_STATIC) && n == 4 && c[0] == 0x1a && c[1] == 0x1b &&
	           m->max_stack >= 2) {
		a = args[0].bits;
		b = args[1].bits;
	} else
		return 0;
	switch (c[n - 2]) {
		case 0x60:
			args->bits = a + b;
			break;
		case 0x64:
			args->bits = a - b;
			break;
		case 0x68:
			args->bits = a * b;
			break;
		case 0x7e:
			args->bits = a & b;
			break;
		case 0x80:
			args->bits = a | b;
			break;
		case 0x82:
			args->bits = a ^ b;
			break;
		default:
			return 0;
	}
	return 1;
}
