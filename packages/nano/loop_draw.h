// SPDX-License-Identifier: MIT
/* Only nonblocking, void LCDUI primitives with single-slot arguments.
 * Keep metadata for one slice and reload all Java references per draw. */
struct loop_draw {
	nj_method *method;
	nj_u1 slots[10], next, insns;
};

static int loop_draw_decode(nj_vm *vm, const nj_method *caller, unsigned index, unsigned depth,
        const nj_u1 *slots, struct loop_draw *draw) {
	const nj_cpentry *e = nj_bc_cp_peek(vm, caller->owner, index);
	if (!e || e->kind != NJ_LINK_METHOD_INST || !e->target || e->target != e->ic_target)
		return 0;
	nj_method *m = e->target;
	if (!m->owner || m->owner != e->recv_cls || m->owner->state != NJ_CLASS_READY || m->code ||
	        !m->native || (m->flags & (NJ_ACC_STATIC | NJ_ACC_SYNCHRONIZED | NJ_ACC_ABSTRACT)) ||
	        m->ret_ptype != NJ_PT_VOID || depth != m->arg_slots + 1 ||
	        depth > sizeof(draw->slots) ||
	        strcmp(m->owner->name, "javax/microedition/lcdui/Graphics"))
		return 0;
	if (!((!strcmp(m->name, "setColor") && !strcmp(m->desc, "(I)V")) ||
	            ((!strcmp(m->name, "fillRect") || !strcmp(m->name, "drawRect") ||
	                     !strcmp(m->name, "drawLine")) &&
	                    !strcmp(m->desc, "(IIII)V")) ||
	            (!strcmp(m->name, "drawImage") &&
	                    !strcmp(m->desc, "(Ljavax/microedition/lcdui/Image;III)V")) ||
	            (!strcmp(m->name, "drawRegion") &&
	                    !strcmp(m->desc, "(Ljavax/microedition/lcdui/Image;IIIIIIII)V"))))
		return 0;
	draw->method = m;
	memcpy(draw->slots, slots, depth);
	return 1;
}
