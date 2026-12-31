// SPDX-License-Identifier: MIT
/* Straight-line wide arithmetic uses the frame slots as scratch space.
 * r0 holds locals, r1 counts iterations, r2:r3 and r4:r5 hold operands,
 * and r6:r7 holds the result. No exits after the initial comparison.
 * Constants can depend on the class or locals, so never cache this code. */
static int arm_wide(struct arm_loop *block, const nj_loop_plan *plan) {
	const nj_loop_op *test = plan->ops;
	if (test->op < LOOP_EQ || test->op > LOOP_LE || test->dst)
		return 0;
	static const unsigned cond[] = {0, 1, 11, 10, 12, 13};
	unsigned cc = cond[test->op - LOOP_EQ] << 28;
	nj_u4 *out = block->code;
	*out++ = 0xe92d00f0; // push {r4-r7}
	nj_u4 *top = out;
	*out++ = 0xe5902000 | test->a * sizeof(nj_value);
	*out++ = 0xe5903000 | test->b * sizeof(nj_value);
	*out++ = 0xe1520003;      // cmp r2,r3
	*out++ = cc | 0x03811401; // tag the taken exit
	block->branches[0] = test->value;
	nj_u4 *exit = out++;
	for (unsigned i = 1; i < plan->count; ++i) {
		const nj_loop_op *u = plan->ops + i;
		unsigned a = u->a * sizeof(nj_value), b = u->b * sizeof(nj_value);
		unsigned d = u->dst * sizeof(nj_value);
		/* Allow 20 instructions per operation plus the back edge and return. */
		if ((unsigned)(out - block->code) + 25 > sizeof(block->code) / sizeof(*out))
			return 0;
		if (u->op == LOOP_INC) {
			if (u->value > 255)
				return 0;
			*out++ = 0xe5902000 | d;
			*out++ = 0xe2822000 | u->value;
			*out++ = 0xe5802000 | d;
			continue;
		}
		*out++ = 0xe5902000 | a;
		if (u->op == LOOP_DIV_K) {
			unsigned k = plan->divisors[u->value].divisor;
			if (k > 255)
				return 0;
			/* Same unsigned quotient and remainder correction as the C decoder. */
			*out++ = 0xe1a03fc2; // asr r3,r2,#31
			*out++ = 0xe0222003; // eor r2,r2,r3
			*out++ = 0xe0422003; // sub r2,r2,r3
			*out++ = 0xe59f4000; // ldr r4,[pc]
			*out++ = 0xea000000;
			*out++ = plan->divisors[u->value].reciprocal;
			*out++ = 0xe0876492; // umull r6,r7,r2,r4
			*out++ = 0xe3a05000 | k;
			*out++ = 0xe0040597; // mul r4,r7,r5
			*out++ = 0xe0422004; // sub r2,r2,r4
			*out++ = 0xe1520005; // cmp r2,r5
			*out++ = 0xe2a76000; // adc r6,r7,#0
			*out++ = 0xe0266003; // eor r6,r6,r3
			*out++ = 0xe0466003; // sub r6,r6,r3
			*out++ = 0xe5806000 | d;
			continue;
		}
		if (u->op == LOOP_I2L) {
			*out++ = 0xe1a06002;
			*out++ = 0xe1a07fc2; // asr r7,r2,#31
		} else {
			*out++ = 0xe5903000 | (a + 4);
			switch (u->op) {
				case LOOP_LMUL_K: {
					nj_u8 k = plan->wide_bits[u->value];
					*out++ = 0xe59f4004; // ldr r4,[pc,#4]
					*out++ = 0xe59f5004;
					*out++ = 0xea000001;
					*out++ = (nj_u4)k;
					*out++ = (nj_u4)(k >> 32);
					*out++ = 0xe0876492; // umull r6,r7,r2,r4
					*out++ = 0xe0277493; // mla r7,r3,r4,r7
					*out++ = 0xe0277592; // mla r7,r2,r5,r7
					break;
				}
				case LOOP_LADD:
				case LOOP_LSUB:
					*out++ = 0xe5904000 | b;
					*out++ = 0xe5905000 | (b + 4);
					*out++ = u->op == LOOP_LADD ? 0xe0926004 : 0xe0526004; // adds/subs
					*out++ = u->op == LOOP_LADD ? 0xe0a37005 : 0xe0c37005; // adc/sbc
					break;
				case LOOP_LSHR_K:
				case LOOP_LUSHR_K: {
					unsigned n = u->value & 63;
					if (!n || n >= 32)
						return 0;
					*out++ = 0xe1a06022 | n << 7;        // lsr r6,r2,#n
					*out++ = 0xe1866003 | (32 - n) << 7; // orr r6,r6,r3,lsl #(32-n)
					*out++ = (u->op == LOOP_LSHR_K ? 0xe1a07043 : 0xe1a07023) | n << 7;
					break;
				}
				default:
					return 0;
			}
		}
		*out++ = 0xe5806000 | d;
		*out++ = 0xe5807000 | (d + 4);
		*out++ = 0xe3a02000; // clear the second JVM slot
		*out++ = 0xe5802000 | (d + sizeof(nj_value));
	}
	*out++ = 0xe2511001;
	*out = 0x1a000000 | ((top - out - 2) & 0xffffff);
	++out;
	*exit = cc | 0x0a000000 | (unsigned)(out - exit - 2);
	*out++ = 0xe1a00001;
	*out++ = 0xe8bd00f0;
	*out++ = 0xe12fff1e;
	fw89_instruction_cache_sync(block->code, (out - block->code) * sizeof(*out));
	return 1;
}
