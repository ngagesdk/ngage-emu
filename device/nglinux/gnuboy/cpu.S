/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * gnuboy's cpu_emulate for the N-Gage's ARMv4T, in place of asm/i386/cpu.s. It gives
 * the same state as the one in C after each instruction; test.c compares them.
 *
 * The timers and the display run on only when something is due: arm.c says how many
 * cycles that is, and every handler takes its own off them. What is rare goes to
 * the C code for a single instruction, at "careful".
 */

#define A    r4  /* the Game Boy's registers: A is in bits 24 to 31 */
#define F    r5  /* bit 30 Z, 29 C, 27 N, as the ARM has them */
#define HC   r6  /* bit 4 is H, all others are anything */
#define BC   r7
#define DE   r8
#define HL   r9
#define LEFT r10 /* cycles until something is due */
#define PC   r11 /* where the next byte is in the phone's memory */
#define MAP  r12 /* mbc.rmap; mbc.wmap is after it */
#define TAB  r3  /* the handlers, 64 bytes each */

#define Z 0x40000000
#define C 0x20000000
#define N 0x08000000

#define FRAME 16
#define SP_   0 /* on the stack: SP, and what to take off PC */
#define BASE  4
#define TO    8
#define WMAP  64

#define MBC_RMAP 32 /* struct mbc, struct cpu */
#define CPU_SP   4
#define CPU_BC   8
#define CPU_DE   12
#define CPU_HL   16
#define CPU_AF   20
#define CPU_IME  24
#define CPU_IMA  28
#define CPU_HALT 36

	.syntax unified
	.arm
	.text

/* --- the parts of a handler --- */

	.macro next n
	subs	LEFT, LEFT, #\n
	ldrbgt	r0, [PC], #1
	addgt	pc, TAB, r0, lsl #6
	b	due
	.endm

	.macro read a
	mov	r1, \a, lsr #12
	ldr	r1, [MAP, r1, lsl #2]
	cmp	r1, #0
	ldrbne	r0, [r1, \a]
	moveq	r0, \a
	bleq	read_slow
	.endm

	.macro write a		/* r1 */
	add	r2, MAP, \a, lsr #10
	bic	r2, r2, #3
	ldr	r2, [r2, #WMAP]
	cmp	r2, #0
	strbne	r1, [r2, \a]
	moveq	r0, \a
	bleq	write_slow
	.endm

	.macro wrap r
	bic	\r, \r, #0x10000
	.endm

	.macro minus r
	sub	\r, \r, #1
	mov	\r, \r, lsl #16
	mov	\r, \r, lsr #16
	.endm

/* A register of the Game Boy's to r0, and r0 to one */
	.macro get r
	.ifc \r,b
	mov	r0, BC, lsr #8
	.endif
	.ifc \r,c
	and	r0, BC, #0xff
	.endif
	.ifc \r,d
	mov	r0, DE, lsr #8
	.endif
	.ifc \r,e
	and	r0, DE, #0xff
	.endif
	.ifc \r,h
	mov	r0, HL, lsr #8
	.endif
	.ifc \r,l
	and	r0, HL, #0xff
	.endif
	.ifc \r,m
	read	HL
	.endif
	.ifc \r,a
	mov	r0, A, lsr #24
	.endif
	.endm

	.macro puthigh rr
	and	\rr, \rr, #0xff
	orr	\rr, \rr, r0, lsl #8
	.endm

	.macro putlow rr
	bic	\rr, \rr, #0xff
	orr	\rr, \rr, r0
	.endm

	.macro put r
	.ifc \r,b
	puthigh	BC
	.endif
	.ifc \r,c
	putlow	BC
	.endif
	.ifc \r,d
	puthigh	DE
	.endif
	.ifc \r,e
	putlow	DE
	.endif
	.ifc \r,h
	puthigh	HL
	.endif
	.ifc \r,l
	putlow	HL
	.endif
	.ifc \r,m
	mov	r1, r0
	write	HL
	.endif
	.ifc \r,a
	mov	A, r0, lsl #24
	.endif
	.endm

/* Subsections put them into their order; build.sh looks that each has its 64 bytes. */
	.macro op n
	.subsection \n + 1
	.balign	64
	.endm

	.macro load n, to, from
	op	\n
	.ifc \to,\from
	next	1
	.else
	get	\from
	put	\to
	.ifc \from,m
	next	2
	.else
	.ifc \to,m
	next	2
	.else
	next	1
	.endif
	.endif
	.endif
	.endm

	.macro loads n, to
	load	\n + 0, \to, b
	load	\n + 1, \to, c
	load	\n + 2, \to, d
	load	\n + 3, \to, e
	load	\n + 4, \to, h
	load	\n + 5, \to, l
	.ifnc \to,m
	load	\n + 6, \to, m
	.endif
	load	\n + 7, \to, a
	.endm

/* Calculations, with r0 */
	.macro do_add n
	eor	HC, r0, A, lsr #24
	adds	A, A, r0, lsl #24
	eor	HC, HC, A, lsr #24
	mrs	F, cpsr
	next	\n
	.endm

	.macro do_sub n
	eor	HC, r0, A, lsr #24
	subs	A, A, r0, lsl #24
	eor	HC, HC, A, lsr #24
	mrs	F, cpsr
	eor	F, F, #(C | N)	/* the ARM's carry is the other way round */
	next	\n
	.endm

	.macro do_cp n
	eor	HC, r0, A, lsr #24
	subs	r1, A, r0, lsl #24
	eor	HC, HC, r1, lsr #24
	mrs	F, cpsr
	eor	F, F, #(C | N)
	next	\n
	.endm

	.macro do_and n
	ands	A, A, r0, lsl #24
	mrs	F, cpsr
	mov	HC, #0x10
	next	\n
	.endm

	.macro do_xor n
	eors	A, A, r0, lsl #24
	mrs	F, cpsr
	mov	HC, #0
	next	\n
	.endm

	.macro do_or n
	orrs	A, A, r0, lsl #24
	mrs	F, cpsr
	mov	HC, #0
	next	\n
	.endm

	.macro do_adc n
	.if \n - 1
	sub	LEFT, LEFT, #(\n - 1)
	.endif
	b	adc
	.endm

	.macro do_sbc n
	.if \n - 1
	sub	LEFT, LEFT, #(\n - 1)
	.endif
	b	sbc
	.endm

	.macro calculate n, imm, what
	.irp	r, b, c, d, e, h, l, m, a
	op	\n + register
	get	\r
	.ifc \r,m
	do_\what 2
	.else
	do_\what 1
	.endif
	.set	register, register + 1
	.endr
	.set	register, 0
	op	\imm
	ldrb	r0, [PC], #1
	do_\what 2
	.endm

	.macro inchigh n, rr
	op	\n
	add	r1, \rr, #0x100
	wrap	r1
	eor	HC, \rr, r1
	mov	HC, HC, lsr #8
	mov	\rr, r1
	bic	F, F, #(Z | N)
	tst	r1, #0xff00
	orreq	F, F, #Z
	next	1
	.endm

	.macro dechigh n, rr
	op	\n
	sub	r1, \rr, #0x100
	mov	r1, r1, lsl #16
	mov	r1, r1, lsr #16
	eor	HC, \rr, r1
	mov	HC, HC, lsr #8
	mov	\rr, r1
	bic	F, F, #Z
	orr	F, F, #N
	tst	r1, #0xff00
	orreq	F, F, #Z
	next	1
	.endm

	.macro inclow n, rr
	op	\n
	add	r1, \rr, #1
	eor	HC, \rr, r1
	and	r1, r1, #0xff
	bic	\rr, \rr, #0xff
	orr	\rr, \rr, r1
	bic	F, F, #(Z | N)
	cmp	r1, #0
	orreq	F, F, #Z
	next	1
	.endm

	.macro declow n, rr
	op	\n
	sub	r1, \rr, #1
	eor	HC, \rr, r1
	and	r1, r1, #0xff
	bic	\rr, \rr, #0xff
	orr	\rr, \rr, r1
	bic	F, F, #Z
	orr	F, F, #N
	cmp	r1, #0
	orreq	F, F, #Z
	next	1
	.endm

	.macro addhl n, rr
	op	\n
	add	r0, HL, \rr
	eor	HC, HL, \rr
	eor	HC, HC, r0
	mov	HC, HC, lsr #8
	and	F, F, #Z
	tst	r0, #0x10000
	orrne	F, F, #C
	bic	HL, r0, #0x10000
	next	2
	.endm

	.macro word r		/* the two bytes at PC, over r1 */
	ldrb	\r, [PC], #1
	ldrb	r1, [PC], #1
	orr	\r, \r, r1, lsl #8
	.endm

	.macro if n, to, flag, cond, otherwise
	op	\n
	tst	F, #\flag
	b\cond	\to
	.if \otherwise == 2
	add	PC, PC, #1
	.endif
	.if \otherwise == 3
	add	PC, PC, #2
	.endif
	next	\otherwise
	.endm

/* as "if", but for RET, which takes nothing after it */
	.macro ifret n, flag, cond
	op	\n
	tst	F, #\flag
	b\cond	ret_5
	next	2
	.endm

	.macro rare n
	op	\n
	b	careful
	.endm

	.macro rst n, to
	op	\n
	mov	r2, #\to
	b	rst
	.endm

	.macro push n, rr
	op	\n
	mov	r1, \rr
	bl	push16
	next	4
	.endm

/* --- in and out --- */

/* int cpu_emulate(int cycles) */
	.globl	cpu_emulate
	.type	cpu_emulate, %function
cpu_emulate:
	stmfd	sp!, {r4-r11, lr}
	sub	sp, sp, #(FRAME + 4)
	bl	arm_begin	/* how many until something is due, or 0 for the end */
	b	enter

/* The instruction before was the last until something is due. */
due:
	mov	r0, LEFT
	bl	leave
	bl	arm_due
	b	enter

/* This one is for the C code; PC is after its first byte. */
careful:
	sub	PC, PC, #1
	mov	r0, LEFT
	bl	leave
	bl	arm_one
enter:
	movs	LEFT, r0
	beq	done
	ldr	r0, =cpu
	ldr	MAP, =(mbc + MBC_RMAP)
	ldr	PC, [r0]
	ldr	r1, [r0, #CPU_SP]
	ldr	BC, [r0, #CPU_BC]
	ldr	DE, [r0, #CPU_DE]
	ldr	HL, [r0, #CPU_HL]
	ldr	r2, [r0, #CPU_AF]
	str	r1, [sp, #SP_]
	mov	r1, PC, lsr #12
	ldr	r1, [MAP, r1, lsl #2]
	ldr	TAB, =cpu_table
	str	r1, [sp, #BASE]
	add	PC, PC, r1
	mov	A, r2, lsr #8
	mov	A, A, lsl #24
	mov	HC, r2, lsr #1	/* H from 5 to 4 */
	and	F, r2, #0x80	/* Z from 7 to 30 */
	mov	F, F, lsl #23
	tst	r2, #0x40
	orrne	F, F, #N
	tst	r2, #0x10
	orrne	F, F, #C
	ldrb	r0, [PC], #1
	add	pc, TAB, r0, lsl #6

done:
	bl	arm_end
	add	sp, sp, #(FRAME + 4)
	ldmfd	sp!, {r4-r11, pc}

/* The registers to struct cpu; keeps r0 */
leave:
	ldr	r1, =cpu
	ldr	r2, [sp, #BASE]
	sub	PC, PC, r2
	mov	PC, PC, lsl #16
	mov	PC, PC, lsr #16
	str	PC, [r1]
	ldr	r2, [sp, #SP_]
	str	r2, [r1, #CPU_SP]
	str	BC, [r1, #CPU_BC]
	str	DE, [r1, #CPU_DE]
	str	HL, [r1, #CPU_HL]
	mov	r2, A, lsr #16
	tst	F, #Z
	orrne	r2, r2, #0x80
	tst	F, #N
	orrne	r2, r2, #0x40
	tst	HC, #0x10
	orrne	r2, r2, #0x20
	tst	F, #C
	orrne	r2, r2, #0x10
	str	r2, [r1, #CPU_AF]
	mov	pc, lr

	.ltorg

/* --- memory that mbc.rmap and wmap do not have --- */

/* r0 = the byte at r0 */
read_slow:
	subs	r1, r0, #0xff00
	blo	1f
	cmp	r1, #0x44	/* LY, which many games wait for */
	beq	2f
	cmp	r1, #0x80
	blo	1f
2:	ldr	r2, =ram
	ldrb	r0, [r2, r1]
	mov	pc, lr
1:	stmfd	sp!, {r0, lr}
	mov	r1, LEFT
	bl	arm_read
	ldr	MAP, =(mbc + MBC_RMAP)
	ldr	TAB, =cpu_table
	ldmfd	sp!, {r1, pc}

/* the byte in r1 to r0 */
write_slow:
	subs	r2, r0, #0xff00
	blo	1f
	cmp	r2, #0x80
	blo	3f
	cmp	r2, #0xff
	beq	3f
	ldr	r0, =ram
	strb	r1, [r0, r2]
	mov	pc, lr
1:	mov	r2, r0, lsr #13
	cmp	r2, #4
	bne	3f
	/* vram_write */
	sub	r0, r0, #0x8000
	ldr	r2, =ram
	ldrb	r2, [r2, #0x4f]
	and	r2, r2, #1
	ldr	MAP, =lcd
	add	MAP, MAP, r2, lsl #13
	strb	r1, [MAP, r0]
	cmp	r0, #0x1800
	bhs	2f
	mov	r2, r2, lsl #9
	add	r2, r2, r0, lsr #4
	mov	r1, #1
	ldr	r0, =patdirty
	strb	r1, [r0, r2]
	ldr	r0, =anydirty
	strb	r1, [r0]
2:	ldr	MAP, =(mbc + MBC_RMAP)
	mov	pc, lr
3:	stmfd	sp!, {r0, lr}
	and	r1, r1, #0xff
	mov	r2, LEFT
	bl	arm_write
	mov	LEFT, #0	/* it can have changed all, so look after this instruction */
	ldr	MAP, =(mbc + MBC_RMAP)
	ldr	TAB, =cpu_table
	ldmfd	sp!, {r1, pc}

/* PUSH of r1 (its upper half can be anything), called with PC after the first byte.
 * What is not simple goes to C. */
push16:
	ldr	r0, [sp, #SP_]
	sub	r0, r0, #2
	mov	r0, r0, lsl #16
	mov	r0, r0, lsr #16
	add	r2, r0, #1
	movs	r2, r2, lsl #20
	beq	careful		/* two pages */
	mov	r2, r0, lsr #12
	add	r2, MAP, r2, lsl #2
	ldr	r2, [r2, #WMAP]
	cmp	r2, #0
	beq	2f
1:	strb	r1, [r2, r0]!
	mov	r1, r1, lsr #8
	strb	r1, [r2, #1]
	str	r0, [sp, #SP_]
	mov	pc, lr
2:	sub	r2, r0, #0xff00
	sub	r2, r2, #0x80
	cmp	r2, #0x7d
	bhi	careful
	ldr	r2, =(ram - 0xff00)
	b	1b

/* POP to r1 */
pop16:
	ldr	r0, [sp, #SP_]
	add	r2, r0, #1
	movs	r2, r2, lsl #20
	beq	careful
	mov	r2, r0, lsr #12
	ldr	r2, [MAP, r2, lsl #2]
	cmp	r2, #0
	beq	2f
1:	ldrb	r1, [r2, r0]!
	ldrb	r2, [r2, #1]
	add	r0, r0, #2
	bic	r0, r0, #0x10000
	str	r0, [sp, #SP_]
	orr	r1, r1, r2, lsl #8
	mov	pc, lr
2:	sub	r2, r0, #0xff00
	sub	r2, r2, #0x80
	cmp	r2, #0x7d
	bhi	careful
	ldr	r2, =(ram - 0xff00)
	b	1b

/* --- jumps. No code may run over the end of what is in one piece, 16 KB of the ROM or
 * 4 KB: in the last 256 bytes of it only one instruction is done at a time. That is
 * enough as something is due after 228 cycles at most, and no instruction has more
 * bytes than cycles. --- */

jr:	ldrsb	r0, [PC], #1
	ldr	r1, [sp, #BASE]
	add	PC, PC, r0
	sub	r1, PC, r1
	mvn	r2, r1
	tst	r2, #0xf00
	beq	1f
	next	3
1:	sub	LEFT, LEFT, #3
	mov	r0, r1
	b	near

jp:	word	r0
	sub	LEFT, LEFT, #4
/* To r0; the cycles are off already. */
jump:
	mov	r1, r0, lsr #12
	ldr	r1, [MAP, r1, lsl #2]
	add	PC, r1, r0
	str	r1, [sp, #BASE]
	cmp	r1, #0		/* the upper RAM, for one; C does that */
	beq	due
	mvn	r2, r0
	tst	r2, #0xf00
	beq	near
1:	cmp	LEFT, #0
	ldrbgt	r0, [PC], #1
	addgt	pc, TAB, r0, lsl #6
	b	due
near:	movs	r1, r0, lsl #16	/* r2 = ~r0 */
	bmi	due
	tst	r2, #0x3000
	bne	1b
	b	due

call:	ldr	r1, [sp, #BASE]
	sub	r1, PC, r1
	add	r1, r1, #2
	bl	push16
	word	r0
	sub	LEFT, LEFT, #6
	b	jump

rst:	ldr	r0, [sp, #BASE]
	sub	r1, PC, r0
	str	r2, [sp, #TO]
	bl	push16
	ldr	r0, [sp, #TO]
	sub	LEFT, LEFT, #4
	b	jump

ret_5:	bl	pop16
	mov	r0, r1
	sub	LEFT, LEFT, #5
	b	jump
ret:	bl	pop16
	mov	r0, r1
	sub	LEFT, LEFT, #4
	b	jump

adc:	mov	r1, A, lsr #24
	add	r2, r1, r0
	tst	F, #C
	addne	r2, r2, #1
	eor	HC, r1, r0
	eor	HC, HC, r2
	movs	A, r2, lsl #24	/* bit 8 becomes the carry */
	mrs	F, cpsr
	next	1

sbc:	mov	r1, A, lsr #24
	sub	r2, r1, r0
	tst	F, #C
	subne	r2, r2, #1
	eor	HC, r1, r0
	eor	HC, HC, r2
	movs	A, r2, lsl #24
	mrs	F, cpsr
	orr	F, F, #N
	next	1

/* SP and a signed byte to r0, with the flags */
sp_and:	ldrsb	r1, [PC], #1
	ldr	r2, [sp, #SP_]
	add	r0, r2, r1
	eor	HC, r2, r1
	eor	HC, HC, r0
	mov	F, #0
	tst	HC, #0x100
	orrne	F, F, #C
	mov	r0, r0, lsl #16
	mov	r0, r0, lsr #16
	mov	pc, lr

	.ltorg

/* --- the instructions --- */

	.set	register, 0

	op	0x00		/* NOP */
	.globl	cpu_table
cpu_table:
	next	1

	op	0x01		/* LD rr,nn */
	word	BC
	next	3
	op	0x11
	word	DE
	next	3
	op	0x21
	word	HL
	next	3
	op	0x31
	word	r0
	str	r0, [sp, #SP_]
	next	3

	op	0x02		/* LD (rr),A */
	mov	r1, A, lsr #24
	write	BC
	next	2
	op	0x12
	mov	r1, A, lsr #24
	write	DE
	next	2
	op	0x22
	mov	r1, A, lsr #24
	write	HL
	add	HL, HL, #1
	wrap	HL
	next	2
	op	0x32
	mov	r1, A, lsr #24
	write	HL
	minus	HL
	next	2

	op	0x0a		/* LD A,(rr) */
	read	BC
	mov	A, r0, lsl #24
	next	2
	op	0x1a
	read	DE
	mov	A, r0, lsl #24
	next	2
	op	0x2a
	read	HL
	mov	A, r0, lsl #24
	add	HL, HL, #1
	wrap	HL
	next	2
	op	0x3a
	read	HL
	mov	A, r0, lsl #24
	minus	HL
	next	2

	op	0x03		/* INC rr */
	add	BC, BC, #1
	wrap	BC
	next	2
	op	0x13
	add	DE, DE, #1
	wrap	DE
	next	2
	op	0x23
	add	HL, HL, #1
	wrap	HL
	next	2
	op	0x33
	ldr	r0, [sp, #SP_]
	add	r0, r0, #1
	wrap	r0
	str	r0, [sp, #SP_]
	next	2
	op	0x0b		/* DEC rr */
	minus	BC
	next	2
	op	0x1b
	minus	DE
	next	2
	op	0x2b
	minus	HL
	next	2
	op	0x3b
	ldr	r0, [sp, #SP_]
	minus	r0
	str	r0, [sp, #SP_]
	next	2

	inchigh	0x04, BC
	dechigh	0x05, BC
	inclow	0x0c, BC
	declow	0x0d, BC
	inchigh	0x14, DE
	dechigh	0x15, DE
	inclow	0x1c, DE
	declow	0x1d, DE
	inchigh	0x24, HL
	dechigh	0x25, HL
	inclow	0x2c, HL
	declow	0x2d, HL
	op	0x34		/* INC (HL) */
	b	inc_m
	op	0x35
	b	dec_m
	op	0x3c		/* INC A */
	add	r1, A, #0x1000000
	eor	HC, A, r1
	mov	HC, HC, lsr #24
	bic	F, F, #(Z | N)
	movs	A, r1
	orreq	F, F, #Z
	next	1
	op	0x3d
	sub	r1, A, #0x1000000
	eor	HC, A, r1
	mov	HC, HC, lsr #24
	bic	F, F, #Z
	orr	F, F, #N
	movs	A, r1
	orreq	F, F, #Z
	next	1

	op	0x06		/* LD r,n */
	ldrb	r0, [PC], #1
	put	b
	next	2
	op	0x0e
	ldrb	r0, [PC], #1
	put	c
	next	2
	op	0x16
	ldrb	r0, [PC], #1
	put	d
	next	2
	op	0x1e
	ldrb	r0, [PC], #1
	put	e
	next	2
	op	0x26
	ldrb	r0, [PC], #1
	put	h
	next	2
	op	0x2e
	ldrb	r0, [PC], #1
	put	l
	next	2
	op	0x36
	ldrb	r1, [PC], #1
	write	HL
	next	3
	op	0x3e
	ldrb	r0, [PC], #1
	put	a
	next	2

	op	0x07		/* RLCA */
	mov	r0, A, lsr #31
	mov	A, A, lsl #1
	orr	A, A, r0, lsl #24
	mov	F, r0, lsl #29
	mov	HC, #0
	next	1
	op	0x0f		/* RRCA */
	and	F, A, #0x1000000
	mov	r0, A, lsr #1
	orr	r0, r0, F, lsl #7
	mov	A, r0, lsr #24
	mov	A, A, lsl #24
	mov	F, F, lsl #5
	mov	HC, #0
	next	1
	op	0x17		/* RLA */
	and	r0, F, #C
	and	F, A, #0x80000000
	mov	A, A, lsl #1
	orr	A, A, r0, lsr #5
	mov	F, F, lsr #2
	mov	HC, #0
	next	1
	op	0x1f		/* RRA */
	and	r0, F, #C
	and	F, A, #0x1000000
	mov	A, A, lsr #1
	bic	A, A, #0x800000
	orr	A, A, r0, lsl #2
	mov	F, F, lsl #5
	mov	HC, #0
	next	1

	op	0x2f		/* CPL */
	eor	A, A, #0xff000000
	orr	F, F, #N
	mov	HC, #0x10
	next	1
	op	0x37		/* SCF */
	and	F, F, #Z
	orr	F, F, #C
	mov	HC, #0
	next	1
	op	0x3f		/* CCF */
	and	F, F, #(Z | C)
	eor	F, F, #C
	mov	HC, #0
	next	1

	addhl	0x09, BC
	addhl	0x19, DE
	addhl	0x29, HL
	op	0x39
	ldr	r2, [sp, #SP_]
	add	r0, HL, r2
	eor	HC, HL, r2
	eor	HC, HC, r0
	mov	HC, HC, lsr #8
	and	F, F, #Z
	tst	r0, #0x10000
	orrne	F, F, #C
	bic	HL, r0, #0x10000
	next	2

	op	0x18
	b	jr
	if	0x20, jr, Z, eq, 2
	if	0x28, jr, Z, ne, 2
	if	0x30, jr, C, eq, 2
	if	0x38, jr, C, ne, 2

	rare	0x08		/* LD (nn),SP */
	rare	0x10		/* STOP */
	rare	0x27		/* DAA */
	rare	0x76		/* HALT */
	rare	0xd9		/* RETI */
	rare	0xfb		/* EI */
	.irp	n, 0xd3, 0xdb, 0xdd, 0xe3, 0xe4, 0xeb, 0xec, 0xed, 0xf4, 0xfc, 0xfd
	rare	\n
	.endr

	loads	0x40, b
	loads	0x48, c
	loads	0x50, d
	loads	0x58, e
	loads	0x60, h
	loads	0x68, l
	loads	0x70, m
	loads	0x78, a

	calculate 0x80, 0xc6, add
	calculate 0x88, 0xce, adc
	calculate 0x90, 0xd6, sub
	calculate 0x98, 0xde, sbc
	calculate 0xa0, 0xe6, and
	calculate 0xa8, 0xee, xor
	calculate 0xb0, 0xf6, or
	calculate 0xb8, 0xfe, cp

	op	0xc3
	b	jp
	if	0xc2, jp, Z, eq, 3
	if	0xca, jp, Z, ne, 3
	if	0xd2, jp, C, eq, 3
	if	0xda, jp, C, ne, 3
	op	0xe9		/* JP HL */
	mov	r0, HL
	sub	LEFT, LEFT, #1
	b	jump
	op	0xcd
	b	call
	if	0xc4, call, Z, eq, 3
	if	0xcc, call, Z, ne, 3
	if	0xd4, call, C, eq, 3
	if	0xdc, call, C, ne, 3
	op	0xc9
	b	ret
	ifret	0xc0, Z, eq
	ifret	0xc8, Z, ne
	ifret	0xd0, C, eq
	ifret	0xd8, C, ne
	rst	0xc7, 0x00
	rst	0xcf, 0x08
	rst	0xd7, 0x10
	rst	0xdf, 0x18
	rst	0xe7, 0x20
	rst	0xef, 0x28
	rst	0xf7, 0x30
	rst	0xff, 0x38

	push	0xc5, BC
	push	0xd5, DE
	push	0xe5, HL
	op	0xf5
	b	push_af
	op	0xc1
	bl	pop16
	mov	BC, r1
	next	3
	op	0xd1
	bl	pop16
	mov	DE, r1
	next	3
	op	0xe1
	bl	pop16
	mov	HL, r1
	next	3
	op	0xf1		/* POP AF */
	bl	pop16
	mov	A, r1, lsr #8
	mov	A, A, lsl #24
	mov	HC, r1, lsr #1
	and	F, r1, #0x80
	mov	F, F, lsl #23
	tst	r1, #0x40
	orrne	F, F, #N
	tst	r1, #0x10
	orrne	F, F, #C
	next	3

	op	0xe0		/* LDH (n),A */
	ldrb	r0, [PC], #1
	orr	r0, r0, #0xff00
	mov	r1, A, lsr #24
	bl	write_slow
	next	3
	op	0xe2
	and	r0, BC, #0xff
	orr	r0, r0, #0xff00
	mov	r1, A, lsr #24
	bl	write_slow
	next	2
	op	0xf0
	ldrb	r0, [PC], #1
	orr	r0, r0, #0xff00
	bl	read_slow
	mov	A, r0, lsl #24
	next	3
	op	0xf2
	and	r0, BC, #0xff
	orr	r0, r0, #0xff00
	bl	read_slow
	mov	A, r0, lsl #24
	next	2
	op	0xea		/* LD (nn),A */
	b	store_a
	op	0xfa
	word	r2
	read	r2
	mov	A, r0, lsl #24
	next	4

	op	0xe8		/* ADD SP,n */
	bl	sp_and
	str	r0, [sp, #SP_]
	next	4
	op	0xf8		/* LD HL,SP+n */
	bl	sp_and
	mov	HL, r0
	next	3
	op	0xf9
	str	HL, [sp, #SP_]
	next	2

	op	0xf3		/* DI */
	b	di
	op	0xcb
	b	more

	.subsection 257
	.balign	64
	.globl	cpu_table_end
cpu_table_end:

di:	ldr	r0, 1f
	mov	r1, #0
	str	r1, [r0, #CPU_IME]
	str	r1, [r0, #CPU_IMA]
	str	r1, [r0, #CPU_HALT]
	next	1

more:	ldrb	r0, [PC], #1
	ldr	r1, 2f
	ldr	pc, [r1, r0, lsl #2]
1:	.word	cpu
2:	.word	bits

store_a:
	word	r2
	mov	r0, r2
	add	r2, MAP, r0, lsr #10
	bic	r2, r2, #3
	ldr	r2, [r2, #WMAP]
	mov	r1, A, lsr #24
	cmp	r2, #0
	strbne	r1, [r2, r0]
	bleq	write_slow
	next	4

push_af:
	mov	r1, A, lsr #16
	tst	F, #Z
	orrne	r1, r1, #0x80
	tst	F, #N
	orrne	r1, r1, #0x40
	tst	HC, #0x10
	orrne	r1, r1, #0x20
	tst	F, #C
	orrne	r1, r1, #0x10
	bl	push16
	next	4

inc_m:	read	HL
	add	r1, r0, #1
	eor	HC, r0, r1
	bic	F, F, #(Z | N)
	ands	r1, r1, #0xff
	orreq	F, F, #Z
	write	HL
	next	3
dec_m:	read	HL
	sub	r1, r0, #1
	eor	HC, r0, r1
	bic	F, F, #Z
	orr	F, F, #N
	ands	r1, r1, #0xff
	orreq	F, F, #Z
	write	HL
	next	3

	.ltorg

/* --- after 0xcb: r0 is the value, r1 not 0 for a carry --- */

	.macro shifted
	mov	F, #0
	cmp	r1, #0
	orrne	F, F, #C
	cmp	r0, #0
	orreq	F, F, #Z
	mov	HC, #0
	.endm

	.macro do_rlc
	and	r1, r0, #0x80
	orr	r0, r0, r0, lsl #8
	mov	r0, r0, lsr #7
	and	r0, r0, #0xff
	shifted
	.endm
	.macro do_rrc
	and	r1, r0, #1
	orr	r0, r0, r0, lsl #8
	mov	r0, r0, lsr #1
	and	r0, r0, #0xff
	shifted
	.endm
	.macro do_rl
	and	r1, r0, #0x80
	and	r2, F, #C
	mov	r0, r0, lsl #1
	and	r0, r0, #0xff
	orr	r0, r0, r2, lsr #29
	shifted
	.endm
	.macro do_rr
	and	r1, r0, #1
	and	r2, F, #C
	mov	r0, r0, lsr #1
	orr	r0, r0, r2, lsr #22
	shifted
	.endm
	.macro do_sla
	and	r1, r0, #0x80
	mov	r0, r0, lsl #1
	and	r0, r0, #0xff
	shifted
	.endm
	.macro do_sra
	and	r1, r0, #1
	and	r2, r0, #0x80
	orr	r0, r2, r0, lsr #1
	shifted
	.endm
	.macro do_swap
	mov	r1, #0
	orr	r0, r0, r0, lsl #8
	mov	r0, r0, lsr #4
	and	r0, r0, #0xff
	shifted
	.endm
	.macro do_srl
	and	r1, r0, #1
	mov	r0, r0, lsr #1
	shifted
	.endm

	.macro shift what, r
\what\()_\r:
	get	\r
	do_\what
	put	\r
	.ifc \r,m
	next	4
	.else
	next	2
	.endif
	.endm

	.macro onebit bit, r
bit\bit\()_\r:
	get	\r
	and	F, F, #C
	tst	r0, #(1 << \bit)
	orreq	F, F, #Z
	mov	HC, #0x10
	.ifc \r,m
	next	3
	.else
	next	2
	.endif
res\bit\()_\r:
	get	\r
	bic	r0, r0, #(1 << \bit)
	put	\r
	.ifc \r,m
	next	4
	.else
	next	2
	.endif
set\bit\()_\r:
	get	\r
	orr	r0, r0, #(1 << \bit)
	put	\r
	.ifc \r,m
	next	4
	.else
	next	2
	.endif
	.endm

	.macro all_of r
	.irp	what, rlc, rrc, rl, rr, sla, sra, swap, srl
	shift	\what, \r
	.endr
	.irp	bit, 0, 1, 2, 3, 4, 5, 6, 7
	onebit	\bit, \r
	.endr
	.endm

	.irp	r, b, c, d, e, h, l, m, a
	all_of	\r
	.endr

	.macro eight what
	.word	\what\()_b, \what\()_c, \what\()_d, \what\()_e, \what\()_h, \what\()_l, \what\()_m, \what\()_a
	.endm

	.section .rodata
	.balign	4
bits:
	.irp	what, rlc, rrc, rl, rr, sla, sra, swap, srl
	eight	\what
	.endr
	.irp	what, bit0, bit1, bit2, bit3, bit4, bit5, bit6, bit7
	eight	\what
	.endr
	.irp	what, res0, res1, res2, res3, res4, res5, res6, res7
	eight	\what
	.endr
	.irp	what, set0, set1, set2, set3, set4, set5, set6, set7
	eight	\what
	.endr
