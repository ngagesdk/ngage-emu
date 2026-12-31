/* SPDX-License-Identifier: GPL-2.0 */
/* One entry for each import and method, so that a missing one has a name. */
#include <linux/linkage.h>

	.text
	.arm
common:
	stmfd	sp!, {r0-r3, ip, lr}
	mov	r0, sp
	mov	r1, ip
	mov	r2, lr
	bl	enos_missing
	add	sp, sp, #20
	ldmfd	sp!, {pc}

ENTRY(enos_import_stubs)
	.set	n, 0
	.rept	507
	ldr	ip, =n
	b	common
	.set	n, n + 1
	.endr
	.ltorg

ENTRY(enos_method_stubs)
	.set	n, 0
	.rept	192
	ldr	ip, =((n / 96 + 1) << 16) + (n % 96) + 1
	b	common
	.set	n, n + 1
	.endr
	.ltorg

/*
 * int enos_in_mode(function, argument, mode): ENOS checks that its interrupt
 * handlers run in IRQ or FIQ mode; on a stack of their own. Interrupts stay
 * off, so one stack is enough.
 */
	.globl	enos_in_mode
enos_in_mode:
	stmfd	sp!, {r4, r5, lr}
	mov	r3, r0
	mov	r0, r1
	mrs	r4, cpsr
	bic	r5, r4, #0x1f
	orr	r5, r5, #0xc0
	orr	r5, r5, r2
	msr	cpsr_c, r5
	mov	r5, sp			@ Linux's, three words
	ldr	sp, =enos_irq_stack + 8192
	mov	lr, pc
	bx	r3
	mov	sp, r5
	msr	cpsr_c, r4
	ldmfd	sp!, {r4, r5, pc}
	.ltorg

	.bss
	.balign	8
enos_irq_stack:
	.space	8192
	.globl	enos_linux_stack	@ Linux's own handlers, while a task of ENOS runs
enos_linux_stack:
	.space	8192
