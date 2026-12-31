/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The parts of gnuboy's lcd.c and refresh.h that take the most time, for the N-Gage's
 * ARMv4T, in place of asm/i386/lcd.s and refresh.s. Of the latter only the one for 16
 * bits a pixel at its own size is here, which is what the N-Gage's screen needs.
 */

	.syntax unified
	.arm
	.text

/* struct scan */
#define SCAN_BG  0
#define SCAN_BUF 512
#define SCAN_U   (512 + 256 + 128 + 128 + 256 + 256 + 16 * 16 + 24)
#define SCAN_V   (SCAN_U + 4)
#define SCAN_WX  (SCAN_U + 8)

/* void updatepatpix(void): the tiles that changed, a byte for each pixel, in all four
 * directions */
	.globl	updatepatpix
	.type	updatepatpix, %function
updatepatpix:
	ldr	r0, =anydirty
	ldrb	r1, [r0]
	cmp	r1, #0
	moveq	pc, lr
	stmfd	sp!, {r4-r11, lr}
	mov	r1, #0
	strb	r1, [r0]
	ldr	r4, =patdirty
	ldr	r5, =lcd
	ldr	r6, =patpix
	ldr	r7, =spread
	mov	r8, #0			/* the tile */

1:	ldr	r0, [r4, r8]		/* four at once */
	cmp	r0, #0
	bne	3f
2:	add	r8, r8, #4
	cmp	r8, #384
	moveq	r8, #512
	cmp	r8, #896
	bne	1b
	ldmfd	sp!, {r4-r11, pc}

3:	mov	r1, #0
	str	r1, [r4, r8]
	mov	r9, r0			/* which of the four */
	mov	r10, r8
4:	tst	r9, #0xff
	beq	6f

	add	r11, r5, r10, lsl #4	/* its 16 bytes */
	add	r12, r6, r10, lsl #6	/* patpix[tile] */
	mov	r3, #0			/* the line * 8 */
5:	ldrb	r0, [r11], #1
	ldrb	r1, [r11], #1
	and	r2, r0, #15
	ldr	r2, [r7, r2, lsl #2]	/* bits 0 to 3, bit 0 at the left */
	and	lr, r1, #15
	ldr	lr, [r7, lr, lsl #2]
	orr	r2, r2, lr, lsl #1
	mov	r0, r0, lsr #4
	ldr	r0, [r7, r0, lsl #2]
	mov	r1, r1, lsr #4
	ldr	r1, [r7, r1, lsl #2]
	orr	r0, r0, r1, lsl #1	/* and 4 to 7 */

	add	lr, r12, #0x10000	/* patpix[tile + 1024], mirrored */
	str	r2, [lr, r3]!
	str	r0, [lr, #4]
	add	lr, lr, #0x20000	/* and upside down */
	sub	lr, lr, r3, lsl #1
	str	r2, [lr, #56]
	str	r0, [lr, #60]

	eor	r1, r2, r2, ror #16	/* turn the bytes round */
	bic	r1, r1, #0xff0000
	mov	r2, r2, ror #8
	eor	r2, r2, r1, lsr #8
	eor	r1, r0, r0, ror #16
	bic	r1, r1, #0xff0000
	mov	r0, r0, ror #8
	eor	r0, r0, r1, lsr #8
	mov	lr, r12
	str	r0, [lr, r3]!
	str	r2, [lr, #4]
	add	lr, lr, #0x20000
	sub	lr, lr, r3, lsl #1
	str	r0, [lr, #56]
	str	r2, [lr, #60]
	add	r3, r3, #8
	cmp	r3, #64
	bne	5b

6:	add	r10, r10, #1
	movs	r9, r9, lsr #8
	bne	4b
	b	2b

/* The background: the tiles' lines side by side. BUF gets up to 7 more pixels than
 * WX, but the window comes over them, and the rest is not on the screen.
 * r4 where to, r5 how many are left, r6 tiles, r7 patpix[0][V], r8 and r9 shifts,
 * r10 what is left of the last word */
	.macro	background colored
	ldr	r0, =scan
	ldr	r1, =(scan + SCAN_U)
	ldmia	r1, {r1, r2, r3}	/* U, V, WX */
	cmp	r3, #0
	movle	pc, lr
	stmfd	sp!, {r4-r11, lr}
	mov	r6, r0
	add	r4, r0, #SCAN_BUF
	mov	r5, r3
	ldr	r7, =patpix
	add	r7, r7, r2, lsl #3
	and	r8, r1, #3
	mov	r8, r8, lsl #3
	rsb	r9, r8, #32
	mov	r12, r1

	ldr	r0, [r6], #4
	add	r0, r7, r0, lsl #6
	ldmia	r0, {r2, r3}
	.if	\colored
	ldr	r1, [r6], #4
	orr	r1, r1, r1, lsl #8
	orr	r1, r1, r1, lsl #16
	orr	r2, r2, r1
	orr	r3, r3, r1
	.endif
	mov	r10, r3, lsr r8
	tst	r12, #4
	bne	1f
	mov	r10, r2, lsr r8
	orr	r10, r10, r3, lsl r9
	str	r10, [r4], #4
	mov	r10, r3, lsr r8
	subs	r5, r5, #4
	ble	2f

1:	ldr	r0, [r6], #4
	add	r0, r7, r0, lsl #6
	ldmia	r0, {r2, r3}
	.if	\colored
	ldr	r1, [r6], #4
	orr	r1, r1, r1, lsl #8
	orr	r1, r1, r1, lsl #16
	orr	r2, r2, r1
	orr	r3, r3, r1
	.endif
	orr	r0, r10, r2, lsl r9
	mov	r1, r2, lsr r8
	orr	r1, r1, r3, lsl r9
	mov	r10, r3, lsr r8
	stmia	r4!, {r0, r1}
	subs	r5, r5, #8
	bgt	1b
2:	ldmfd	sp!, {r4-r11, pc}
	.endm

	.globl	bg_scan_color
	.type	bg_scan_color, %function
bg_scan_color:
	background 1

/* build.sh gives the one in lcd.c another name */
	.globl	bg_scan
	.type	bg_scan, %function
bg_scan:
	background 0

/* void refresh_2(void *to, byte *from, void *palette, int n): n is a multiple of 8;
 * to has to be a word's address. */
	.globl	refresh_2
	.type	refresh_2, %function
refresh_2:
	stmfd	sp!, {r4-r8, lr}
	mov	lr, #0xff
	mov	lr, lr, lsl #1
1:	ldmia	r1!, {r4, r5}
	and	r6, lr, r4, lsl #1
	ldrh	r6, [r2, r6]
	and	r7, lr, r4, lsr #7
	ldrh	r7, [r2, r7]
	and	r8, lr, r4, lsr #15
	ldrh	r8, [r2, r8]
	and	r12, lr, r4, lsr #23
	ldrh	r12, [r2, r12]
	orr	r6, r6, r7, lsl #16
	orr	r7, r8, r12, lsl #16
	and	r8, lr, r5, lsl #1
	ldrh	r8, [r2, r8]
	and	r12, lr, r5, lsr #7
	ldrh	r12, [r2, r12]
	and	r4, lr, r5, lsr #15
	ldrh	r4, [r2, r4]
	and	r5, lr, r5, lsr #23
	ldrh	r5, [r2, r5]
	orr	r8, r8, r12, lsl #16
	orr	r12, r4, r5, lsl #16
	stmia	r0!, {r6, r7, r8, r12}
	subs	r3, r3, #8
	bgt	1b
	ldmfd	sp!, {r4-r8, pc}

	.ltorg

	.section .rodata
	.balign	4
/* Four bits as four bytes, bit 0 first */
spread:
	.irp	n, 0x00000000, 0x00000001, 0x00000100, 0x00000101, 0x00010000, 0x00010001, 0x00010100, 0x00010101
	.word	\n
	.endr
	.irp	n, 0x01000000, 0x01000001, 0x01000100, 0x01000101, 0x01010000, 0x01010001, 0x01010100, 0x01010101
	.word	\n
	.endr
