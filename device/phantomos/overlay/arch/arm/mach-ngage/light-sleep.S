/* SPDX-License-Identifier: GPL-2.0 */
/*
 * void ngage_light_sleep(void __iomem *clock, void __iomem *memory, bool refresh)
 *
 * Stops the processor's clock until an interrupt comes, with interrupts off, as
 * ENOS does it (flash 0xAF16C). With refresh the SDRAM looks after itself
 * meanwhile and hears nobody. ENOS's code is in the flash, this is in the SDRAM:
 * so it runs twice, and the first time it writes only what is there already.
 * Then all of it is in the I-cache, and the TLB has its pages. In between it
 * uses no other memory.
 */
#include <linux/linkage.h>

#define STOP    0x02000000 /* in the clock register; +4 from there clears bits */
#define ASLEEP  0x800      /* in the memory controller's first word */

	.text
	.arm
	.align	5
ENTRY(ngage_light_sleep)
	stmfd	sp!, {r4-r12, lr}
	mov	r4, #0
	mcr	p15, 0, r4, c7, c10, 4		@ drain the write buffer
	mov	r4, #2
	ldr	r10, [r1]
	ldr	r6, [r1, #4]
	mov	r9, r10
	mov	r5, r6
	mov	r7, r6
	mov	r8, r6
	mov	r11, #0
	mov	r12, #ASLEEP
1:	str	r9, [r1]
	str	r5, [r1, #4]
	str	r6, [r1, #4]
2:	str	r7, [r1, #4]
	ldr	r3, [r1]
	orr	r3, r3, r12
	tst	r3, #ASLEEP
	beq	2b
	str	r11, [r0, #4]			@ here it stands still
	str	r11, [r0]
	nop
	nop
	str	r6, [r1, #4]
	str	r8, [r1, #4]
	str	r10, [r1]
	subs	r4, r4, #1
	beq	3f
	mov	r11, #STOP
	teq	r2, #0
	beq	1b
	mov	r12, #0
	bic	r9, r10, #0x30000000
	bic	r5, r6, #0x140
	bic	r6, r5, #0xc00
	orr	r6, r6, #0x200
	orr	r7, r6, #0x40
	bic	r8, r6, #0x200
	orr	r8, r8, #0x500
	b	1b
3:	ldmfd	sp!, {r4-r12, pc}
ENDPROC(ngage_light_sleep)
