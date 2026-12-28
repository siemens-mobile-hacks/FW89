// SPDX-License-Identifier: MIT
/* Fold a read-only expression for one scheduling slice. No calls, GC or
 * field writes can occur in the generated loop. Reject changed receivers
 * once all the local stores in the loop have been decoded. */
static inline int nano_leaf(nj_vm *, nj_thread *, nj_method *, nj_value *, unsigned, unsigned);

static unsigned loop_helper(
        nj_vm *vm, nj_thread *th, const nj_method *caller, unsigned index, const nj_value *base) {
	const nj_cpentry *e = nj_bc_cp_peek(vm, caller->owner, index);
	if (!e || e->kind != NJ_LINK_METHOD_STATIC || !e->target)
		return 0;
	const nj_method *m = e->target;
	if (!m->owner || m->owner->state != NJ_CLASS_READY || !(m->flags & NJ_ACC_STATIC) ||
	        (m->flags & NJ_ACC_SYNCHRONIZED) || m->arg_slots != 2 || th->nframes >= NJ_MAX_FRAMES ||
	        th->stack_end - base < m->max_locals + m->max_stack + 4)
		return 0;
	if (!m->code && m->native && m->ret_ptype == NJ_PT_DOUBLE &&
	        !strcmp(m->owner->name, "java/lang/Math") && !strcmp(m->name, "sqrt") &&
	        !strcmp(m->desc, "(D)D"))
		return LOOP_SQRT;
	if (m->ret_ptype != NJ_PT_INT || m->max_locals < 2 || m->max_stack < 2 || !m->code ||
	        m->code_len != 4 || m->code[0] != 0x1a || m->code[1] != 0x1b || m->code[3] != 0xac)
		return 0;
	switch (m->code[2]) {
		case 0x60:
			return LOOP_ADD;
		case 0x64:
			return LOOP_SUB;
		case 0x68:
			return LOOP_MUL;
		case 0x7e:
			return LOOP_AND;
		case 0x80:
			return LOOP_OR;
		case 0x82:
			return LOOP_XOR;
		default:
			return 0;
	}
}

struct loop_value {
	nj_u4 bits;
	unsigned receiver, cost;
};

static unsigned loop_value_read(nj_vm *vm, nj_thread *th, const nj_method *m,
        const nj_value *locals, unsigned depth, unsigned pc, unsigned end, struct loop_value *out) {
	if (pc >= end || depth >= m->max_stack)
		return 0;
	const nj_u1 *code = m->code;
	unsigned op = code[pc++];
	out->receiver = m->max_locals;
	out->cost = 1;
	if (op >= 2 && op <= 8) {
		out->bits = op - 3u;
		return pc;
	}
	if (op == 0x10 && pc < end) {
		out->bits = (nj_s1)code[pc++];
		return pc;
	}
	unsigned slot;
	if (op == 0x19 && pc < end)
		slot = code[pc++];
	else if (op >= 0x2a && op <= 0x2d)
		slot = op - 0x2a;
	else
		return 0;
	if (slot >= m->max_locals || end - pc < 3 || code[pc] != 0xb6)
		return 0;
	const nj_cpentry *e = nj_bc_cp_peek(vm, m->owner, (code[pc + 1] << 8) | code[pc + 2]);
	if (!e || e->kind != NJ_LINK_METHOD_INST || !e->target || ((nj_method *)e->target)->arg_slots)
		return 0;
	nj_value arg = locals[slot];
	if (!arg.r || !nj_heap_owns_object_fast(vm, arg.r) || !arg.r->cls)
		return 0;
	nj_method *target = e->recv_cls == arg.r->cls    ? e->ic_target
	                    : e->recv_cls2 == arg.r->cls ? e->ic_target2
	                                                 : NULL;
	if (!target || target->arg_slots || (target->flags & NJ_ACC_STATIC) ||
	        !nano_leaf(vm, th, target, &arg, 1, th->stack_end - (locals + m->max_locals + depth)))
		return 0;
	out->receiver = slot;
	out->bits = arg.bits;
	out->cost = target->code_len == 5 ? 5 : 7;
	return pc + 3;
}

/* Both paths must push exactly one int and join at the same opcode.
 * Charge the longer path so the scheduler budget cannot be exceeded. */
static unsigned loop_select(nj_vm *vm, nj_thread *th, const nj_method *m, const nj_value *locals,
        unsigned depth, unsigned pc, unsigned other, unsigned end, nj_loop_plan *plan) {
	struct loop_value a, b;
	if (plan->condition || other >= end || other <= pc || other - pc < 4)
		return 0;
	unsigned jump = loop_value_read(vm, th, m, locals, depth, pc, other, &a);
	if (!jump || jump != other - 3 || m->code[jump] != 0xa7)
		return 0;
	unsigned join = loop_value_read(vm, th, m, locals, depth, other, end, &b);
	if (!join || join - jump != ((unsigned)m->code[jump + 1] << 8 | m->code[jump + 2]))
		return 0;
	plan->values[0] = a.bits;
	plan->values[1] = b.bits;
	plan->receivers[0] = a.receiver;
	plan->receivers[1] = b.receiver;
	plan->extra += a.cost + 1 > b.cost ? a.cost + 1 : b.cost;
	return join;
}

/* Simple constructors can omit both Java and native frame setup. Validate the
 * Object() call and all stores before changing the receiver. */
struct nano_init {
	const nj_method *method;
	const nj_field *fields[3];
	unsigned slots[3], count, room;
};

static int nano_init_decode(nj_vm *vm, nj_method *m, unsigned total, struct nano_init *site) {
	const nj_u1 *c = m->code;
	unsigned n = m->code_len;
	if (!c || n < 10 || n > 20 || n % 5 || c[0] != 0x2a || c[1] != 0xb7 || c[n - 1] != 0xb1 ||
	        (m->flags & (NJ_ACC_STATIC | NJ_ACC_SYNCHRONIZED)) || m->ret_ptype != NJ_PT_VOID ||
	        m->max_locals < total || m->max_stack < 2 || strcmp(m->name, "<init>"))
		return 0;
	const nj_cpentry *e = nj_bc_cp_peek(vm, m->owner, (c[2] << 8) | c[3]);
	if (!e || e->kind != NJ_LINK_METHOD_INST || !e->target)
		return 0;
	const nj_method *parent = e->target;
	if (!vm->cls_object || parent->owner != vm->cls_object ||
	        parent->owner->state != NJ_CLASS_READY || parent->code ||
	        (parent->flags & (NJ_ACC_STATIC | NJ_ACC_SYNCHRONIZED)) ||
	        strcmp(parent->name, "<init>") || strcmp(parent->desc, "()V"))
		return 0;
	site->method = NULL;
	unsigned stack = parent->max_locals + parent->max_stack;
	site->room = m->max_locals + 4 + (stack > m->max_stack ? stack : m->max_stack);
	site->count = n / 5 - 1;
	for (unsigned i = 0; i < site->count; i++) {
		const nj_u1 *p = c + 4 + i * 5;
		if (p[0] != 0x2a || p[2] != 0xb5)
			return 0;
		const nj_field *f = nj_bc_instance_field(vm, m->owner, (p[3] << 8) | p[4]);
		if (!f || f->owner != m->owner)
			return 0;
		unsigned slot;
		if (f->ptype == NJ_PT_INT)
			slot = p[1] - 0x1au;
		else if (f->ptype == NJ_PT_OBJECT)
			slot = p[1] - 0x2au;
		else
			return 0;
		if (slot > 3 || slot >= total)
			return 0;
		site->fields[i] = f;
		site->slots[i] = slot;
	}
	site->method = m;
	return 1;
}

static unsigned nano_constructor(nj_vm *vm, nj_thread *th, nj_method *m, nj_value *args,
        unsigned total, struct nano_init *site) {
	if (site->method != m && !nano_init_decode(vm, m, total, site))
		return 0;
	nj_ref obj = args[0].r;
	if (!obj || obj->kind != NJ_OBJ_PLAIN || obj->cls != m->owner ||
	        obj->size < m->owner->instance_size || th->nframes + 2 > NJ_MAX_FRAMES ||
	        th->stack_end - args < site->room)
		return 0;
	for (unsigned i = 0; i < site->count; i++) {
		const nj_field *f = site->fields[i];
		if (f->ptype == NJ_PT_INT)
			nj_field_write_int_fast(vm, obj, f, args[site->slots[i]].i);
		else
			nj_field_write_ref_fast(vm, obj, f, args[site->slots[i]].r);
	}
	return 3 + 3 * site->count;
}

/* Only resolve read-only native operations on an exact String receiver.
 * Reject loops that change its local in the decoder's second pass. */
static unsigned loop_string(nj_vm *vm, nj_thread *th, const nj_method *caller,
        const nj_value *locals, const nj_u1 *slots, unsigned depth, unsigned index) {
	const nj_cpentry *e = nj_bc_cp_peek(vm, caller->owner, index);
	if (!e || e->kind != NJ_LINK_METHOD_INST || !e->target || !vm->cls_string)
		return 0;
	const nj_method *m = e->target;
	if (m->owner != vm->cls_string || m->code ||
	        (m->flags & (NJ_ACC_STATIC | NJ_ACC_SYNCHRONIZED)) || m->arg_slots >= depth ||
	        th->nframes >= NJ_MAX_FRAMES)
		return 0;
	unsigned base = depth - m->arg_slots - 1;
	if (slots[base] >= caller->max_locals ||
	        th->stack_end - (locals + caller->max_locals + base) < m->max_locals + m->max_stack + 4)
		return 0;
	nj_ref s = locals[slots[base]].r;
	if (!s || !nj_heap_owns_object_fast(vm, s) || s->kind != NJ_OBJ_STRING ||
	        s->cls != vm->cls_string || (s->length && !nj_string_chars(s)))
		return 0;
	if (!m->arg_slots && !strcmp(m->name, "length") && !strcmp(m->desc, "()I"))
		return LOOP_STRLEN;
	if (m->arg_slots == 1 && !strcmp(m->name, "charAt") && !strcmp(m->desc, "(I)C"))
		return LOOP_CHARAT;
	return 0;
}

/* The collector scans all slots, including the unused half of a wide value. */
static inline void loop_put_wide(nj_value *dst, nj_s8 bits) {
	dst[0].j = bits;
	dst[1].bits = 0;
}
