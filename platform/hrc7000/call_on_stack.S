/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 The RadioFoundry Authors */
/* void hrc_call_on_stack(void (*fn)(void *arg), void *arg, void *top): fn(arg) with sp at top, then back on the
 * caller's stack (vocoder.h; hal_vocoder_t.call_on_stack). C-SKY V2 ABI: r0-r3 arguments, r4-r11 and r15 saved by
 * the callee. A preemption meanwhile saves its 17 words at the new sp; interrupts run on their own stack. FreeRTOS's
 * overflow check (method 2) reads the task stack's canary and compares the saved sp with the stack's bottom only,
 * so a top above the task stacks (the codec window) passes it. */

	.text
	.align	2
	.global	hrc_call_on_stack
	.type	hrc_call_on_stack, @function
hrc_call_on_stack:
	subi	sp, sp, 8
	stw	r4, (sp, 0)
	stw	r15, (sp, 4)
	mov	r4, sp			/* the caller's sp, kept in a callee-saved register */
	mov	sp, r2
	mov	r3, r0
	mov	r0, r1
	jsr	r3
	mov	sp, r4
	ldw	r15, (sp, 4)
	ldw	r4, (sp, 0)
	addi	sp, sp, 8
	rts
	.size	hrc_call_on_stack, .-hrc_call_on_stack
