/* Adds, subtracts, multiplies and divides for games: EUSER's functions for that unpack
 * both numbers into 96 bits, work on those and pack the result. These do the usual
 * case directly, for the ARM9 (no clz, long multiply is there), and give what IEEE 754
 * says, to the last bit. NaN, infinity, denormal numbers and results near the limits go
 * to the ROM's function, so that those stay as they are on Symbian.
 *
 * GCC 2.9's rules: a double has its high word in the lower register, r0 and r2; the
 * caller can be Thumb code. Below, "guard" is a word with the bits that have no room any
 * more; its last bit stands for all after it. */
    .text
    .arm

/* Goes on in the ROM; epoc puts the addresses there: add, multiply, divide for float,
 * then for double. */
    .macro rom n
    ldr r12, =float_rom
    ldr pc, [r12, #\n * 4]
    .endm

/* The carry is what has to be added to the nearest, to the even one from the middle */
    .macro nearest x, guard, t
    cmp \guard, #0x80000000
    movseq \t, \x, lsr #1
    .endm

    .macro function name
    .align 5
    .global \name
    .type \name, %function
\name:
    .endm

/* --- float: r0, r1 --- */

    function float_sub
    eor r1, r1, #0x80000000
    b 1f
    .global float_add
    .type float_add, %function
float_add:
1:  mov r2, r0, lsl #1          @ the greater one becomes the first
    cmp r2, r1, lsl #1
    eorlo r0, r0, r1
    eorlo r1, r1, r0
    eorlo r0, r0, r1
    mov r2, r0, lsl #1
    mov r2, r2, lsr #24         @ its exponent
    sub r12, r2, #32            @ far enough from both limits
    cmp r12, #220
    bhs 8f
    mov r12, r1, lsl #1
    movs r12, r12, lsr #24
    beq 7f
    sub r12, r2, r12
    cmp r12, #26
    bxhs lr                     @ the other one is too small to count
    str r4, [sp, #-4]!
    eor r4, r0, r1
    mov r3, r0, lsl #8          @ from bit 31, with 8 bits below for the guard
    mov r1, r1, lsl #8
    orr r3, r3, #0x80000000
    orr r1, r1, #0x80000000
    cmp r4, #0
    rsb r4, r12, #32
    mov r4, r1, lsl r4
    mov r1, r1, lsr r12
    bmi 3f
    cmp r4, #1                  @ what fell off
    orrhs r1, r1, #1
    ldr r4, [sp], #4
    adds r3, r3, r1
    bcc 2f
    movs r3, r3, rrx
    orrcs r3, r3, #1
    add r2, r2, #1
2:  and r0, r0, #0x80000000
    sub r2, r2, #1              @ the highest bit of the number adds 1
    orr r0, r0, r2, lsl #23
    mov r1, r3, lsl #24
    mov r3, r3, lsr #8
    nearest r3, r1, r12
    adc r0, r0, r3
    bx lr
3:  cmp r4, #1                  @ the signs differ
    orrhs r1, r1, #1
    ldr r4, [sp], #4
    subs r3, r3, r1
    moveq r0, #0
    bxeq lr
    bmi 2b
4:  cmp r3, #0x01000000
    movlo r3, r3, lsl #8
    sublo r2, r2, #8
    blo 4b
    cmp r3, #0x10000000
    movlo r3, r3, lsl #4
    sublo r2, r2, #4
    cmp r3, #0x40000000
    movlo r3, r3, lsl #2
    sublo r2, r2, #2
    cmp r3, #0x80000000
    movlo r3, r3, lsl #1
    sublo r2, r2, #1
    b 2b
7:  movs r12, r1, lsl #1        @ + 0
    bxeq lr
8:  rom 0                       @ the order does not matter for a sum

    function float_mul
    mov r2, r0, lsl #1
    movs r2, r2, lsr #24
    movsne r12, r1, lsl #1
    movsne r12, r12, lsr #24
    beq 8f
    cmp r2, #255
    cmpne r12, #255
    beq 9f
    add r2, r2, r12
    sub r12, r2, #135
    cmp r12, #232
    bhs 9f
    eor r3, r0, r1
    mov r0, r0, lsl #8
    mov r1, r1, lsl #8
    orr r0, r0, #0x80000000
    orr r1, r1, #0x80000000
    umull r12, r1, r0, r1
    cmp r12, #1
    orrhs r1, r1, #1
    cmp r1, #0
    addmi r2, r2, #1
    movpl r1, r1, lsl #1
    and r0, r3, #0x80000000
    sub r2, r2, #128
    add r0, r0, r2, lsl #23
    mov r3, r1, lsl #24
    mov r1, r1, lsr #8
    nearest r1, r3, r12
    adc r0, r0, r1
    bx lr
8:  mov r2, r0, lsl #1          @ 0 times a number is 0
    mov r12, r1, lsl #1
    cmp r2, #0
    bne 1f
    cmp r12, #0xff000000
    blo 2f
1:  cmp r12, #0
    bne 9f
    cmp r2, #0xff000000
    bhs 9f
2:  eor r0, r0, r1
    and r0, r0, #0x80000000
    bx lr
9:  rom 1

    function float_div
    mov r2, r0, lsl #1
    movs r2, r2, lsr #24
    movsne r12, r1, lsl #1
    movsne r12, r12, lsr #24
    beq 8f
    cmp r2, #255
    cmpne r12, #255
    beq 9f
    sub r2, r2, r12
    add r12, r2, #120
    cmp r12, #240
    bhs 9f
    str r4, [sp, #-4]!
    eor r4, r0, r1
    orr r0, r0, #0x00800000
    orr r1, r1, #0x00800000
    bic r0, r0, #0xff000000
    bic r1, r1, #0xff000000
    cmp r0, r1
    movlo r0, r0, lsl #1
    sublo r2, r2, #1
    mov r3, #0
    mov r12, #5                 @ 24 bits and one for the guard
1:  .rept 5
    cmp r0, r1
    subhs r0, r0, r1
    adc r3, r3, r3
    mov r0, r0, lsl #1
    .endr
    subs r12, r12, #1
    bne 1b
    mov r1, r3, lsl #31
    cmp r0, #0
    orrne r1, r1, #1
    and r0, r4, #0x80000000
    ldr r4, [sp], #4
    add r2, r2, #126
    add r0, r0, r2, lsl #23
    mov r3, r3, lsr #1
    nearest r3, r1, r12
    adc r0, r0, r3
    bx lr
8:  movs r2, r0, lsl #1         @ 0 divided by a number is 0
    bne 9f
    mov r12, r1, lsl #1
    sub r12, r12, #1
    cmp r12, #0xff000000
    eorlo r0, r0, r1
    andlo r0, r0, #0x80000000
    bxlo lr
9:  rom 2

/* --- double: r0:r1, r2:r3, the high word first --- */

    function double_sub
    eor r2, r2, #0x80000000
    b 1f
    .global double_add
    .type double_add, %function
double_add:
1:  stmfd sp!, {r4-r8}
    mov r4, r0, lsl #1          @ the greater one becomes the first
    mov r5, r2, lsl #1
    cmp r4, r5
    cmpeq r1, r3
    bhs 1f
    mov r12, r0
    mov r0, r2
    mov r2, r12
    mov r12, r1
    mov r1, r3
    mov r3, r12
    mov r12, r4
    mov r4, r5
    mov r5, r12
1:  mov r4, r4, lsr #21         @ its exponent
    sub r12, r4, #64            @ far enough from both limits
    cmp r12, #0x780
    bhs 8f
    movs r12, r5, lsr #21
    beq 7f
    sub r12, r4, r12
    cmp r12, #55
    bhs 6f                      @ the other one is too small to count
    eor r5, r0, r2
    and r8, r0, #0x80000000
    mov r7, #0x00100000         @ the high words with their highest bit
    sub r6, r7, #1
    and r0, r0, r6
    and r2, r2, r6
    orr r0, r0, r7
    orr r2, r2, r7
    rsb r7, r12, #32            @ the second one in line with the first, r6: the guard
    subs r6, r12, #32
    bhs 2f
    mov r6, r3, lsl r7
    mov r3, r3, lsr r12
    orr r3, r3, r2, lsl r7
    mov r2, r2, lsr r12
    b 3f
2:  mov r12, r6
    rsb r7, r12, #32
    movs r6, r3, lsl r7
    mov r6, r3, lsr r12
    orr r6, r6, r2, lsl r7
    orrne r6, r6, #1
    mov r3, r2, lsr r12
    mov r2, #0
3:  cmp r5, #0
    bmi 5f
    adds r1, r1, r3
    adc r0, r0, r2
    tst r0, #0x00200000
    beq 4f
    movs r0, r0, lsr #1
    movs r1, r1, rrx
    movs r6, r6, rrx
    orrcs r6, r6, #1
    add r4, r4, #1
4:  sub r4, r4, #1              @ the highest bit of the number adds 1
    orr r8, r8, r4, lsl #20
    nearest r1, r6, r12
    adcs r1, r1, #0
    adc r0, r0, r8
    ldmfd sp!, {r4-r8}
    bx lr
5:  rsbs r6, r6, #0             @ the signs differ
    sbcs r1, r1, r3
    sbc r0, r0, r2
    tst r0, #0x00100000
    bne 4b
    adds r6, r6, r6
    adcs r1, r1, r1
    adc r0, r0, r0
    sub r4, r4, #1
    tst r0, #0x00100000
    bne 4b
    orrs r12, r0, r1            @ a longer one has nothing in the guard
    beq 7f                      @ (r5 is below 0 there)
    cmp r0, #0
    moveq r0, r1, lsr #11
    moveq r1, r1, lsl #21
    subeq r4, r4, #21
1:  cmp r0, #0x00002000
    movlo r0, r0, lsl #8
    orrlo r0, r0, r1, lsr #24
    movlo r1, r1, lsl #8
    sublo r4, r4, #8
    blo 1b
    cmp r0, #0x00020000
    movlo r0, r0, lsl #4
    orrlo r0, r0, r1, lsr #28
    movlo r1, r1, lsl #4
    sublo r4, r4, #4
    cmp r0, #0x00080000
    movlo r0, r0, lsl #2
    orrlo r0, r0, r1, lsr #30
    movlo r1, r1, lsl #2
    sublo r4, r4, #2
    cmp r0, #0x00100000
    bhs 1f
    adds r1, r1, r1
    adc r0, r0, r0
    sub r4, r4, #1
1:  sub r4, r4, #1
    orr r8, r8, r4, lsl #20
    add r0, r0, r8
    ldmfd sp!, {r4-r8}
    bx lr
7:  cmp r5, #0                  @ equal: 0, r0 and r1 are that. Or + 0
    bmi 6f
    orrs r12, r5, r3
    bne 8f
6:  ldmfd sp!, {r4-r8}
    bx lr
8:  ldmfd sp!, {r4-r8}          @ the order does not matter for a sum
    rom 3

    function double_mul
    stmfd sp!, {r4-r8, lr}
    mov r12, #0x700
    orr r12, r12, #0xff
    ands r4, r12, r0, lsr #20
    andsne r5, r12, r2, lsr #20
    beq 8f
    cmp r4, r12
    cmpne r5, r12
    beq 9f
    add r4, r4, r5
    sub r4, r4, #0x3fc
    sub r5, r4, #16
    cmp r5, #0x7c0
    bhs 9f
    eor r6, r0, r2
    and r6, r6, #0x80000000
    mov r0, r0, lsl #11         @ 53 bits from bit 63
    orr r0, r0, #0x80000000
    orr r0, r0, r1, lsr #21
    mov r1, r1, lsl #11
    mov r2, r2, lsl #12         @ and from bit 53: the upper half of the result has 53
    mov r2, r2, lsr #12         @ bits then, or 54
    orr r2, r2, #0x00100000
    adds r3, r3, r3
    adc r2, r2, r2
    umull r5, r7, r1, r3
    umull r12, lr, r0, r3
    adds r7, r7, r12
    adc r8, lr, #0
    umull r12, lr, r1, r2
    adds r7, r7, r12
    adcs r8, r8, lr
    mov r3, #0
    adc r3, r3, #0
    umlal r8, r3, r0, r2
    cmp r5, #1
    orrhs r7, r7, #1
    tst r3, #0x00200000
    beq 1f
    movs r3, r3, lsr #1
    movs r8, r8, rrx
    movs r7, r7, rrx
    orrcs r7, r7, #1
    add r4, r4, #1
1:  sub r4, r4, #4
    orr r6, r6, r4, lsl #20
    nearest r8, r7, r12
    adcs r1, r8, #0
    adc r0, r3, r6
    ldmfd sp!, {r4-r8, lr}
    bx lr
8:  orrs r12, r1, r0, lsl #1    @ 0 times a number is 0
    bne 1f
    mov r5, r2, lsl #1
    cmp r5, #0xffe00000
    blo 2f
1:  orrs r12, r3, r2, lsl #1
    bne 9f
    mov r4, r0, lsl #1
    cmp r4, #0xffe00000
    bhs 9f
2:  eor r0, r0, r2
    and r0, r0, #0x80000000
    mov r1, #0
    ldmfd sp!, {r4-r8, lr}
    bx lr
9:  ldmfd sp!, {r4-r8, lr}
    rom 4

/* The next bits of a quotient: r0:r1 is what is left, twice, r2:r3 the divisor */
    .macro bits q, times, each
    mov lr, #\times
1:  .rept \each
    subs r5, r1, r3
    sbcs r12, r0, r2
    movcs r1, r5
    movcs r0, r12
    adc \q, \q, \q
    adds r1, r1, r1
    adc r0, r0, r0
    .endr
    subs lr, lr, #1
    bne 1b
    .endm

    function double_div
    stmfd sp!, {r4-r8, lr}
    mov r12, #0x700
    orr r12, r12, #0xff
    ands r4, r12, r0, lsr #20
    andsne r5, r12, r2, lsr #20
    beq 8f
    cmp r4, r12
    cmpne r5, r12
    beq 9f
    sub r4, r4, r5
    add r5, r4, #0x3c0
    cmp r5, #0x780
    bhs 9f
    eor r6, r0, r2
    and r6, r6, #0x80000000
    mov r7, #0x00100000
    sub r8, r7, #1
    and r0, r0, r8
    and r2, r2, r8
    orr r0, r0, r7
    orr r2, r2, r7
    cmp r0, r2
    cmpeq r1, r3
    bhs 1f
    adds r1, r1, r1
    adc r0, r0, r0
    sub r4, r4, #1
1:  add r4, r4, #0x3fc
    add r4, r4, #2
    orr r6, r6, r4, lsl #20
    mov r7, #0
    mov r8, #0
    bits r7, 7, 3
    bits r8, 8, 4
    cmp r0, r2                  @ the rest against half the divisor
    cmpeq r1, r3
    movseq r12, r8, lsr #1
    adcs r1, r8, #0
    adc r0, r7, r6
    ldmfd sp!, {r4-r8, lr}
    bx lr
8:  orrs r12, r1, r0, lsl #1    @ 0 divided by a number is 0
    bne 9f
    orrs r12, r3, r2, lsl #1
    beq 9f
    mov r5, r2, lsl #1
    cmp r5, #0xffe00000
    bhs 9f
    eor r0, r0, r2
    and r0, r0, #0x80000000
    ldmfd sp!, {r4-r8, lr}
    bx lr
9:  ldmfd sp!, {r4-r8, lr}
    rom 5

    .ltorg
