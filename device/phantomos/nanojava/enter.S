@ Nano-Java's compiler (jit.c): ways into and out of the code that it makes.
@ While that runs:
@   r4-r8  variables of the method, whose memory is current, too
@   r9     its frame, and the caller's is before it
@   r10    its variables, and behind them its operand stack
@   r11    the rest of the thread's time
@ The numbers are checked in jit.c.
	.arch armv4t
	.arm
	.text

	.set FRAME, 32
	.set F_BACK, 0
	.set F_METHOD, 4
	.set F_PC, 8
	.set F_LOCALS, 12
	.set F_SP, 16
	.set F_LOCK, 20
	.set M_BODY, 4
	.set M_LOAD, 8
	.set M_SIZE, 16
	.set M_ARGS, 46
	.set M_CODE, 52
	.set J_LIMIT, 0
	.set J_LAST, 4
	.set J_FRAME, 8
	.set J_BUDGET, 12
	.set LEAVE, 1
	.set YIELD, 2
	.set BACK, 3
	.set NEW, 4
	.set NEW_YIELD, 5

@ int jit_enter(Frame *f, int budget, void *where)
	.global jit_enter
jit_enter:
	stmfd sp!, {r3-r11, lr}
	mov r9, r0
	mov r11, r1
	mov r12, r2
	ldr r10, [r9, #F_LOCALS]
	ldr r3, [r9, #F_METHOD]
	ldr pc, [r3, #M_LOAD]

@ A call: r0 the method, r1 its variables, r2 the caller's instruction, lr where the
@ caller goes on
	.global jit_push
jit_push:
	str r2, [r9, #F_PC]
	ldr r3, =jit
	ldr r12, [r0, #M_SIZE]
	str r1, [r9, #F_SP]
	ldr r2, [r3, #J_LIMIT]
	add r12, r1, r12
	cmp r12, r2
	ldrls r2, [r3, #J_LAST]
	cmpls r9, r2
	bhs 1f
	str lr, [r9, #FRAME]!
	mov r2, #0
	str r0, [r9, #F_METHOD]
	str r1, [r9, #F_LOCALS]
	str r2, [r9, #F_LOCK]
	mov r10, r1
	subs r11, r11, #1
	ldrpl pc, [r0, #M_BODY]
	mov r0, #NEW_YIELD
	b jit_exit
1:	ldrh r3, [r0, #M_ARGS] @ no room: the interpreter says so
	add r1, r1, r3, lsl #2
	str r1, [r9, #F_SP]

@ The interpreter goes on, with what is saved
	.global jit_left
jit_left:
	mov r0, #LEAVE
jit_exit:
	ldr r3, =jit
	str r9, [r3, #J_FRAME]
	str r11, [r3, #J_BUDGET]
	ldmfd sp!, {r3-r11, pc}

@ The body of a method without code
	.global jit_new
jit_new:
	mov r0, #NEW
	b jit_exit

@ Where a method goes back to that the interpreter called
	.global jit_back
jit_back:
	mov r0, #BACK
	b jit_exit

@ Out at the instruction r2, a number of bytes, with a stack up to r1, bytes, too
	.global jit_leave, jit_yield
jit_yield:
	mov r0, #YIELD
	b 1f
jit_leave:
	mov r0, #LEAVE
1:	ldr r3, [r9, #F_METHOD]
	add r1, r10, r1
	ldr r3, [r3, #M_CODE]
	str r1, [r9, #F_SP]
	add r2, r3, r2
	str r2, [r9, #F_PC]
	b jit_exit

@ As jit_push, for methods in C and those with a lock
	.global jit_special
jit_special:
	mov r4, lr
	str r2, [r9, #F_PC]
	mov r2, r9
	mov r3, lr
	bl jit_call
	cmp r0, #0
	moveq pc, r4
	b jit_exit

@ Calls r12 with r0 and r1 after it saved where the program is: r2 and r3 as for jit_leave's
@ r2 and r1
	.global jit_help
jit_help:
	stmfd sp!, {r4, lr}
	ldr r4, [r9, #F_METHOD]
	add r3, r10, r3
	ldr r4, [r4, #M_CODE]
	str r3, [r9, #F_SP]
	add r2, r4, r2
	str r2, [r9, #F_PC]
	ldr r4, =jit
	str r9, [r4, #J_FRAME]
	mov lr, pc
	mov pc, r12
	ldmfd sp!, {r4, pc}

@ Object *jit_cast(Object *o, Class *c): 1 if it is none of these
	.global jit_cast
jit_cast:
	cmp r0, #0
	ldrne r2, [r0]
	cmpne r2, r1
	moveq pc, lr
	b jit_cast_slow
	.ltorg
