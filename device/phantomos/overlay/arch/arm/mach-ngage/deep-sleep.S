/* SPDX-License-Identifier: GPL-2.0 */
/*
 * void ngage_deep_sleep(void __iomem *clocks, void __iomem *memory,
 *                       void __iomem *dpll, u32 stop)
 *
 * Stops the 26 MHz oscillator until an interrupt comes, with interrupts off, in
 * the steps of ENOS (flash 0xAEF3C, "Deep sleep" in docs/HARDWARE.md of
 * ngage-emu). stop are the bits of the clock register that go off meanwhile.
 * The SDRAM looks after itself then and hears nobody. So this runs twice, as
 * light-sleep.S does: the first time r4 is 0 and with it all that is asked for,
 * and r5 is ~0, so that all waits are over at once. Then the I-cache has the
 * code and the TLB its pages.
 */
#include <linux/linkage.h>

#define ASK      0x04 /* for clocks: 1 | 2 the DPLL's, 4 | 8 the one before it */
#define GIVE_UP  0x08
#define SET      0x14 /* bits of the clock register */
#define CLEAR    0x18
#define STATE    0x20 /* which run */
#define S_OSC    0x10000000
#define S_DPLL   0x08000000
#define S_CLOCK  0x04000000
#define HOLD     0x80 /* the DPLL */
#define FIRST(n) (0x114 + (n) * 0x40) /* pending interrupts of a bank */
#define ASLEEP   0x800 /* in the memory controller's first word */

	.macro	put, value, to
	and	r9, r4, \value
	str	r9, [r0, #\to]
	.endm

	.text
	.arm
	.align	5
ENTRY(ngage_deep_sleep)
	stmfd	sp!, {r4-r11, lr}
	mov	r4, #0
	mcr	p15, 0, r4, c7, c10, 4		@ drain the write buffer
	mov	r6, #0x400
	orr	r6, r6, #0x008
	ldr	r10, [r1]
	ldr	r8, [r1, #4]

1:	mvn	r5, r4
	and	r9, r4, #0x30000000		@ the SDRAM, as in light-sleep.S
	bic	r9, r10, r9
	str	r9, [r1]
	and	r9, r4, #0x140
	bic	r7, r8, r9
	str	r7, [r1, #4]
	and	r9, r4, #0xc00
	bic	r7, r7, r9
	and	r9, r4, #0x200
	orr	r7, r7, r9
	str	r7, [r1, #4]
	and	r9, r4, #0x40
	orr	r9, r7, r9
2:	str	r9, [r1, #4]
	ldr	r12, [r1]
	orr	r12, r12, r5
	tst	r12, #ASLEEP
	beq	2b

	put	#1, GIVE_UP
	ldr	r9, [r0, #STATE]
	put	#2, GIVE_UP
	put	#HOLD, ASK
	ldr	r9, [r0, #FIRST(0)]		@ is there something to do already?
	ldr	r12, [r0, #FIRST(1)]
	orr	r9, r9, r12
	ldr	r12, [r0, #FIRST(2)]
	orr	r9, r9, r12
	ldr	r12, [r0, #FIRST(3)]
	orr	r9, r9, r12
	ldr	r12, [r0, #FIRST(4)]
	orr	r9, r9, r12
	ldr	r12, [r0, #FIRST(5)]
	orr	r9, r9, r12
	ands	r9, r9, r4
	bne	7f

	put	#4, GIVE_UP
3:	ldr	r9, [r0, #STATE]
	and	r9, r9, r4
	tst	r9, #S_CLOCK
	bne	3b
	put	r6, GIVE_UP
	put	r3, CLEAR
	put	r6, ASK
	ldr	r9, [r0, #STATE]
	tst	r9, #S_OSC
	moveq	r12, #27
	movne	r12, #1
4:	subs	r12, r12, #1
	bne	4b
	put	#4, ASK
5:	ldr	r9, [r0, #STATE]		@ here it stands still
	orr	r9, r9, r5
	tst	r9, #S_OSC
	beq	5b
	put	r3, SET
6:	ldr	r9, [r0, #STATE]
	orr	r9, r9, r5
	tst	r9, #S_CLOCK
	beq	6b

7:	put	#HOLD, GIVE_UP
8:	ldrh	r9, [r2]
	orr	r9, r9, r5
	tst	r9, #1				@ it has locked
	beq	8b
	put	#3, ASK
9:	ldr	r9, [r0, #STATE]
	orr	r9, r9, r5
	tst	r9, #S_DPLL
	beq	9b

	str	r7, [r1, #4]
	and	r9, r4, #0x200
	bic	r7, r7, r9
	and	r9, r4, #0x500
	orr	r7, r7, r9
	str	r7, [r1, #4]
	str	r10, [r1]
	mvns	r4, r4
	bne	1b
	ldmfd	sp!, {r4-r11, pc}
ENDPROC(ngage_deep_sleep)
