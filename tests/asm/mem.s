    .include "vectors.inc"
start:
    ldr   r0, =0x1000
    ldr   r1, =0x44332211
    str   r1, [r0]
    ldr   r2, [r0, #1]             @ unaligned: rotate -> 0x11443322
    ldrb  r3, [r0, #3]             @ 0x44
    ldrsb r4, [r0, #3]             @ 0x00000044
    ldr   r5, =0x8081
    strh  r5, [r0, #4]
    ldrsh r6, [r0, #4]             @ 0xFFFF8081
    ldrh  r7, [r0, #4]             @ 0x00008081
    ldr   r12, =0x3000
    stmia r12, {r2-r7}             @ results so far, checked in memory
    mov   r8, r0
    ldr   r9, [r8], #4             @ post-index: r8 = 0x1004, r9 = 0x44332211
    ldr   r10, =0x2000
    mov   r1, #1
    mov   r2, #2
    mov   r3, #3
    stmdb r10!, {r1-r3}            @ r10 = 0x1FF4
    ldmia r10, {r4-r6}             @ 1,2,3
    mov   r11, r10
    stmia r11!, {r0, r11}          @ base not first: stores it as it was, 0x1FF4 (ARM9TDMI)
    ldr   r12, [r10, #4]
    b     .
    .ltorg
