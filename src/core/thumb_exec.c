/* ngage-emu: Thumb (ARMv4T, 16-bit) instruction execution.
 * Each Thumb instruction is executed with the semantics and timing of its
 * ARM equivalent. ARMv5 additions (BLX, BKPT) are undefined. */
#include "alu.h"
#include "log.h"
#include "timing.h"

static u32 R(ArmCpu *c, int n)
{
    arm_use_reg(c, n);
    return c->r[n];
}

static void set_nz(ArmCpu *c, u32 v) { c->cpsr = alu_nz(c->cpsr, v); }

static void set_c(ArmCpu *c, int carry)
{
    c->cpsr = (c->cpsr & ~PSR_C) | (carry ? PSR_C : 0u);
}

static void undefined(ArmCpu *c, u32 i)
{
    if (ng_log_enabled(NG_LOG_TRACE)) {
        ng_log(NG_LOG_TRACE, "cpu: undefined thumb %04X at %08X", i, c->pc);
    }
    arm_exc_undefined(c);
}

static void load_done(ArmCpu *c, int rd, u32 v, int sub)
{
    c->r[rd] = v;
    arm_loaded_reg(c, rd, sub ? T_LOAD_LAT_SUB : T_LOAD_LAT);
}

static void alu_op(ArmCpu *c, u32 i)
{
    int op = (int)((i >> 6) & 15u), rs = (int)((i >> 3) & 7u), rd = (int)(i & 7u);
    u32 a = R(c, rd), b = R(c, rs), r, f = c->cpsr;
    int cin = (c->cpsr & PSR_C) != 0, co;
    c->insn_cycles += T_DP;
    switch (op) {
    case 0x0:
        r = a & b;
        set_nz(c, r);
        c->r[rd] = r;
        break; /* AND */
    case 0x1:
        r = a ^ b;
        set_nz(c, r);
        c->r[rd] = r;
        break; /* EOR */
    case 0x2:
    case 0x3:
    case 0x4:
    case 0x7: /* LSL LSR ASR ROR */
        r = alu_shift_reg(op == 2 ? SH_LSL : op == 3 ? SH_LSR
                                         : op == 4   ? SH_ASR
                                                     : SH_ROR,
                          a, b, cin, &co);
        c->insn_cycles += T_DP_REGSHIFT;
        set_nz(c, r);
        set_c(c, co);
        c->r[rd] = r;
        break;
    case 0x5:
        c->r[rd] = alu_add(&f, a, b, (u32)cin);
        c->cpsr = f;
        break; /* ADC */
    case 0x6:
        c->r[rd] = alu_sub(&f, a, b, (u32)cin);
        c->cpsr = f;
        break; /* SBC */
    case 0x8:
        set_nz(c, a & b);
        break; /* TST */
    case 0x9:
        c->r[rd] = alu_sub(&f, 0, b, 1);
        c->cpsr = f;
        break; /* NEG */
    case 0xA:
        alu_sub(&f, a, b, 1);
        c->cpsr = f;
        break; /* CMP */
    case 0xB:
        alu_add(&f, a, b, 0);
        c->cpsr = f;
        break; /* CMN */
    case 0xC:
        r = a | b;
        set_nz(c, r);
        c->r[rd] = r;
        break; /* ORR */
    case 0xD:  /* MUL */
        r = a * b;
        /* Rd sets the early termination [DEV] */
        c->insn_cycles += T_MUL_BASE + alu_mul_steps(a, 1) - T_DP;
        set_nz(c, r);
        c->r[rd] = r;
        break;
    case 0xE:
        r = a & ~b;
        set_nz(c, r);
        c->r[rd] = r;
        break; /* BIC */
    default:
        r = ~b;
        set_nz(c, r);
        c->r[rd] = r;
        break; /* MVN */
    }
}

static void hireg_op(ArmCpu *c, u32 i)
{
    int op = (int)((i >> 8) & 3u);
    int rd = (int)((i & 7u) | ((i >> 4) & 8u)), rs = (int)((i >> 3) & 15u);
    u32 b = R(c, rs), a, f = c->cpsr;
    if (op != 3 && !(i & 0xC0u)) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE hi-register op with two low registers at %08X", c->pc);
    }
    switch (op) {
    case 0: /* ADD */
        a = R(c, rd) + b;
        if (rd == 15) {
            arm_write_pc(c, a & ~1u);
            c->insn_cycles += T_BRANCH;
        } else {
            c->r[rd] = a;
            c->insn_cycles += T_DP;
        }
        break;
    case 1: /* CMP */
        alu_sub(&f, R(c, rd), b, 1);
        c->cpsr = f;
        c->insn_cycles += T_DP;
        break;
    case 2: /* MOV */
        if (rd == 15) {
            arm_write_pc(c, b & ~1u);
            c->insn_cycles += T_BRANCH;
        } else {
            c->r[rd] = b;
            c->insn_cycles += T_DP;
        }
        break;
    default: /* BX */
        if (i & 0x80u) {
            undefined(c, i);
            return;
        } /* BLX (ARMv5) */
        if (b & 1u) {
            arm_write_pc(c, b & ~1u);
        } else {
            c->cpsr &= ~PSR_T;
            arm_write_pc(c, b & ~3u);
        }
        c->insn_cycles += T_BRANCH;
        break;
    }
}

static void push_pop(ArmCpu *c, u32 i)
{
    int load = (i >> 11) & 1u, extra = (i >> 8) & 1u, r, n;
    u32 list = i & 0xFFu, sp = R(c, 13), addr;
    n = ng_popcount16(list) + extra;
    if (n == 0) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE empty PUSH/POP at %08X", c->pc);
        c->insn_cycles += T_LDM_MIN;
        return;
    }
    /* POP with PC: n + 4 cycles, n counting PC [DEV] */
    c->insn_cycles += (load && extra) ? n : n < T_LDM_MIN ? T_LDM_MIN
                                                          : n;
    if (load) {
        u32 vals[9];
        int last = -1;
        int k = 0;
        addr = sp;
        for (r = 0; r < 8; r++) {
            if (list & (1u << r)) {
                vals[k++] = arm_read(c, addr, 4, 0);
                addr += 4u;
            }
        }
        if (extra) {
            vals[k++] = arm_read(c, addr, 4, 0);
            addr += 4u;
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        k = 0;
        for (r = 0; r < 8; r++) {
            if (list & (1u << r)) {
                c->r[r] = vals[k++];
                last = r;
            }
        }
        /* only the last register loaded has a result latency (arm_exec.c) */
        if (n >= 2 && !extra) {
            arm_loaded_reg(c, last, T_LOAD_LAT);
        }
        c->r[13] = addr;
        if (extra) {
            /* ARMv4T: POP {pc} ignores bit 0 and stays in Thumb state. */
            arm_write_pc(c, vals[k] & ~1u);
            c->insn_cycles += T_LDM_PC;
        }
    } else {
        addr = sp - 4u * (u32)n;
        for (r = 0; r < 8; r++) {
            if (list & (1u << r)) {
                arm_write(c, addr, R(c, r), 4, 0);
                addr += 4u;
            }
        }
        if (extra) {
            arm_write(c, addr, R(c, 14), 4, 0);
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        c->r[13] = sp - 4u * (u32)n;
        if (n == 1) {
            /* [DEV] an STM of one register takes 2 cycles, its store in the first:
             * the load after it loses no cycle (PUSH {r1}; POP {r1} takes 4) */
            c->st_pc = 1u;
        }
    }
}

static void ldm_stm(ArmCpu *c, u32 i)
{
    int load = (i >> 11) & 1u, rb = (int)((i >> 8) & 7u), r;
    u32 list = i & 0xFFu, base = R(c, rb), addr = base;
    int n = ng_popcount16(list);
    u32 new_base = base + 4u * (u32)n;
    if (n == 0) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE empty LDMIA/STMIA at %08X", c->pc);
        c->insn_cycles += T_LDM_MIN;
        return;
    }
    c->insn_cycles += n < T_LDM_MIN ? T_LDM_MIN : n;
    if (load) {
        u32 vals[8];
        for (r = 0; r < 8; r++) {
            if (list & (1u << r)) {
                vals[r] = arm_read_block(c, addr);
                addr += 4u;
            }
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        /* A loaded base overrides the writeback in Thumb, whatever its
         * place in the list (unlike ARM's LDM) [DEV, ngbench] */
        c->r[rb] = new_base;
        for (r = 0; r < 8; r++) {
            if (list & (1u << r)) {
                c->r[r] = vals[r];
            }
        }
        if (n >= 2) {
            for (r = 7; !(list & (1u << r)); r--) {
            }
            arm_loaded_reg(c, r, T_LOAD_LAT);
        }
    } else {
        for (r = 0; r < 8; r++) {
            if (!(list & (1u << r))) {
                continue;
            }
            arm_write_block(c, addr, R(c, r)); /* the base as it was (arm_exec.c) */
            addr += 4u;
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        c->r[rb] = new_base;
        if (n == 1) {
            c->st_pc = 1u; /* as PUSH of one register */
        }
    }
}

/* The decoder. top is bits 15-11 of i, passed apart so that each of
 * thumb_fn's copies has it as a constant: putting it back into i tells
 * the compiler those bits, and every test on them folds away. */
NG_ALWAYS_INLINE void thumb_body(ArmCpu *c, u32 i, u32 top)
{
    u32 f = c->cpsr, v, addr;
    int rd, rs, co;
    i = (i & 0x7FFu) | (top << 11);

    switch (i >> 13) {
    case 0:
        if (((i >> 11) & 3u) != 3u) { /* LSL/LSR/ASR #imm */
            int op = (int)((i >> 11) & 3u);
            rd = (int)(i & 7u);
            rs = (int)((i >> 3) & 7u);
            v = alu_shift_imm(op, R(c, rs), (i >> 6) & 31u, (c->cpsr & PSR_C) != 0, &co);
            c->r[rd] = v;
            set_nz(c, v);
            set_c(c, co);
        } else { /* ADD/SUB reg/imm3 */
            u32 b = (i & 0x400u) ? (i >> 6) & 7u : R(c, (int)((i >> 6) & 7u));
            rd = (int)(i & 7u);
            rs = (int)((i >> 3) & 7u);
            if (i & 0x200u) {
                v = alu_sub(&f, R(c, rs), b, 1);
            } else {
                v = alu_add(&f, R(c, rs), b, 0);
            }
            c->r[rd] = v;
            c->cpsr = f;
        }
        c->insn_cycles += T_DP;
        return;
    case 1:
    { /* MOV/CMP/ADD/SUB #imm8 */
        u32 imm = i & 0xFFu;
        rd = (int)((i >> 8) & 7u);
        switch ((i >> 11) & 3u) {
        case 0:
            c->r[rd] = imm;
            set_nz(c, imm);
            break;
        case 1:
            alu_sub(&f, R(c, rd), imm, 1);
            c->cpsr = f;
            break;
        case 2:
            c->r[rd] = alu_add(&f, R(c, rd), imm, 0);
            c->cpsr = f;
            break;
        default:
            c->r[rd] = alu_sub(&f, R(c, rd), imm, 1);
            c->cpsr = f;
            break;
        }
        c->insn_cycles += T_DP;
        return;
    }
    case 2:
        if ((i & 0xFC00u) == 0x4000u) {
            alu_op(c, i);
            return;
        }
        if ((i & 0xFC00u) == 0x4400u) {
            hireg_op(c, i);
            return;
        }
        if ((i & 0xF800u) == 0x4800u) { /* LDR rd, [pc, #imm] */
            rd = (int)((i >> 8) & 7u);
            addr = (c->r[15] & ~3u) + ((i & 0xFFu) << 2);
            c->insn_cycles += T_LDR;
            v = arm_read(c, addr, 4, 0);
            if (c->abort) {
                arm_exc_data_abort(c);
                return;
            }
            load_done(c, rd, v, 0);
            return;
        }
        /* load/store with register offset */
        rd = (int)(i & 7u);
        addr = R(c, (int)((i >> 3) & 7u)) + R(c, (int)((i >> 6) & 7u));
        switch ((i >> 9) & 7u) {
        case 0:
            c->insn_cycles += T_STR;
            arm_write(c, addr, R(c, rd), 4, 0);
            break; /* STR */
        case 1:
            c->insn_cycles += T_STR;
            arm_write(c, addr, R(c, rd) & 0xFFFFu, 2, 0);
            break; /* STRH */
        case 2:
            c->insn_cycles += T_STR;
            arm_write(c, addr, R(c, rd) & 0xFFu, 1, 0);
            break; /* STRB */
        case 3:
            c->insn_cycles += T_LDR;
            v = (u32)(s32)(int8_t)(u8)arm_read(c, addr, 1, 0); /* LDRSB */
            if (!c->abort) {
                load_done(c, rd, v, 1);
            }
            break;
        case 4:
            c->insn_cycles += T_LDR;
            v = ng_ror32(arm_read(c, addr, 4, 0), (addr & 3u) * 8u); /* LDR */
            if (!c->abort) {
                load_done(c, rd, v, 0);
            }
            break;
        case 5:
            c->insn_cycles += T_LDR;
            v = arm_read(c, addr, 2, 0); /* LDRH */
            if (!c->abort) {
                load_done(c, rd, v, 1);
            }
            break;
        case 6:
            c->insn_cycles += T_LDR;
            v = arm_read(c, addr, 1, 0); /* LDRB */
            if (!c->abort) {
                load_done(c, rd, v, 1);
            }
            break;
        default:
            c->insn_cycles += T_LDR;
            v = (u32)(s32)(int16_t)(u16)arm_read(c, addr, 2, 0); /* LDRSH */
            if (!c->abort) {
                load_done(c, rd, v, 1);
            }
            break;
        }
        if (c->abort) {
            arm_exc_data_abort(c);
        }
        return;
    case 3:
    { /* LDR/STR(B) #imm5 */
        int byte = (i >> 12) & 1u, load = (i >> 11) & 1u;
        u32 off = (i >> 6) & 31u;
        rd = (int)(i & 7u);
        addr = R(c, (int)((i >> 3) & 7u)) + (byte ? off : off << 2);
        if (load) {
            c->insn_cycles += T_LDR;
            v = byte ? arm_read(c, addr, 1, 0) : ng_ror32(arm_read(c, addr, 4, 0), (addr & 3u) * 8u);
            if (c->abort) {
                arm_exc_data_abort(c);
                return;
            }
            load_done(c, rd, v, byte);
        } else {
            c->insn_cycles += T_STR;
            arm_write(c, addr, byte ? (R(c, rd) & 0xFFu) : R(c, rd), byte ? 1 : 4, 0);
            if (c->abort) {
                arm_exc_data_abort(c);
            }
        }
        return;
    }
    case 4:
        if (!(i & 0x1000u)) { /* LDRH/STRH #imm5 */
            rd = (int)(i & 7u);
            addr = R(c, (int)((i >> 3) & 7u)) + (((i >> 6) & 31u) << 1);
            if (i & 0x800u) {
                c->insn_cycles += T_LDR;
                v = arm_read(c, addr, 2, 0);
                if (c->abort) {
                    arm_exc_data_abort(c);
                    return;
                }
                load_done(c, rd, v, 1);
            } else {
                c->insn_cycles += T_STR;
                arm_write(c, addr, R(c, rd) & 0xFFFFu, 2, 0);
                if (c->abort) {
                    arm_exc_data_abort(c);
                }
            }
        } else { /* LDR/STR sp-relative */
            rd = (int)((i >> 8) & 7u);
            addr = R(c, 13) + ((i & 0xFFu) << 2);
            if (i & 0x800u) {
                c->insn_cycles += T_LDR;
                v = ng_ror32(arm_read(c, addr, 4, 0), (addr & 3u) * 8u);
                if (c->abort) {
                    arm_exc_data_abort(c);
                    return;
                }
                load_done(c, rd, v, 0);
            } else {
                c->insn_cycles += T_STR;
                arm_write(c, addr, R(c, rd), 4, 0);
                if (c->abort) {
                    arm_exc_data_abort(c);
                }
            }
        }
        return;
    case 5:
        if (!(i & 0x1000u)) { /* ADD rd, pc/sp, #imm */
            rd = (int)((i >> 8) & 7u);
            c->r[rd] = ((i & 0x800u) ? R(c, 13) : (c->r[15] & ~3u)) + ((i & 0xFFu) << 2);
            c->insn_cycles += T_DP;
        } else if ((i & 0xFF00u) == 0xB000u) { /* ADD sp, #+-imm */
            u32 off = (i & 0x7Fu) << 2;
            c->r[13] = (i & 0x80u) ? R(c, 13) - off : R(c, 13) + off;
            c->insn_cycles += T_DP;
        } else if ((i & 0xF600u) == 0xB400u) {
            push_pop(c, i);
        } else {
            undefined(c, i); /* BKPT etc. (ARMv5) */
        }
        return;
    case 6:
        if (!(i & 0x1000u)) {
            ldm_stm(c, i);
            return;
        }
        if ((i & 0xFF00u) == 0xDF00u) {
            arm_exc_swi(c);
            return;
        } /* SWI */
        if ((i & 0xFF00u) == 0xDE00u) {
            undefined(c, i);
            return;
        }
        if (arm_cond(c->cpsr, (i >> 8) & 15u)) { /* B<cond> */
            u32 off = (i & 0xFFu) << 1;
            if (off & 0x100u) {
                off |= 0xFFFFFE00u;
            }
            arm_write_pc(c, c->r[15] + off);
            c->insn_cycles += T_BRANCH;
        } else {
            c->insn_cycles += 1;
        }
        return;
    default:
        switch ((i >> 11) & 3u) {
        case 0:
        { /* B */
            u32 off = (i & 0x7FFu) << 1;
            if (off & 0x800u) {
                off |= 0xFFFFF000u;
            }
            arm_write_pc(c, c->r[15] + off);
            c->insn_cycles += T_BRANCH;
            return;
        }
        case 1: /* BLX suffix (ARMv5) */
            undefined(c, i);
            return;
        case 2:
        { /* BL prefix */
            u32 off = (i & 0x7FFu) << 12;
            if (off & 0x400000u) {
                off |= 0xFF800000u;
            }
            c->r[14] = c->r[15] + off;
            c->insn_cycles += T_DP;
            return;
        }
        default:
        { /* BL suffix */
            u32 next = c->pc + 2u;
            arm_write_pc(c, (R(c, 14) + ((i & 0x7FFu) << 1)) & ~1u);
            c->r[14] = next | 1u;
            c->insn_cycles += T_BRANCH;
            return;
        }
        }
    }
}

/* The decoder with bits 15-11 read at run time, for the tests. */
void arm_exec_thumb_full(ArmCpu *c, u32 i) { thumb_body(c, i, (i >> 11) & 31u); }

/* One copy per value of bits 15-11. */
static void th_00(ArmCpu *c, u32 i) { thumb_body(c, i, 0u); }
static void th_01(ArmCpu *c, u32 i) { thumb_body(c, i, 1u); }
static void th_02(ArmCpu *c, u32 i) { thumb_body(c, i, 2u); }
static void th_03(ArmCpu *c, u32 i) { thumb_body(c, i, 3u); }
static void th_04(ArmCpu *c, u32 i) { thumb_body(c, i, 4u); }
static void th_05(ArmCpu *c, u32 i) { thumb_body(c, i, 5u); }
static void th_06(ArmCpu *c, u32 i) { thumb_body(c, i, 6u); }
static void th_07(ArmCpu *c, u32 i) { thumb_body(c, i, 7u); }
static void th_08(ArmCpu *c, u32 i) { thumb_body(c, i, 8u); }
static void th_09(ArmCpu *c, u32 i) { thumb_body(c, i, 9u); }
static void th_0A(ArmCpu *c, u32 i) { thumb_body(c, i, 10u); }
static void th_0B(ArmCpu *c, u32 i) { thumb_body(c, i, 11u); }
static void th_0C(ArmCpu *c, u32 i) { thumb_body(c, i, 12u); }
static void th_0D(ArmCpu *c, u32 i) { thumb_body(c, i, 13u); }
static void th_0E(ArmCpu *c, u32 i) { thumb_body(c, i, 14u); }
static void th_0F(ArmCpu *c, u32 i) { thumb_body(c, i, 15u); }
static void th_10(ArmCpu *c, u32 i) { thumb_body(c, i, 16u); }
static void th_11(ArmCpu *c, u32 i) { thumb_body(c, i, 17u); }
static void th_12(ArmCpu *c, u32 i) { thumb_body(c, i, 18u); }
static void th_13(ArmCpu *c, u32 i) { thumb_body(c, i, 19u); }
static void th_14(ArmCpu *c, u32 i) { thumb_body(c, i, 20u); }
static void th_15(ArmCpu *c, u32 i) { thumb_body(c, i, 21u); }
static void th_16(ArmCpu *c, u32 i) { thumb_body(c, i, 22u); }
static void th_17(ArmCpu *c, u32 i) { thumb_body(c, i, 23u); }
static void th_18(ArmCpu *c, u32 i) { thumb_body(c, i, 24u); }
static void th_19(ArmCpu *c, u32 i) { thumb_body(c, i, 25u); }
static void th_1A(ArmCpu *c, u32 i) { thumb_body(c, i, 26u); }
static void th_1B(ArmCpu *c, u32 i) { thumb_body(c, i, 27u); }
static void th_1C(ArmCpu *c, u32 i) { thumb_body(c, i, 28u); }
static void th_1D(ArmCpu *c, u32 i) { thumb_body(c, i, 29u); }
static void th_1E(ArmCpu *c, u32 i) { thumb_body(c, i, 30u); }
static void th_1F(ArmCpu *c, u32 i) { thumb_body(c, i, 31u); }

static void (*const thumb_fn[32])(ArmCpu *c, u32 i) = {
    th_00,
    th_01,
    th_02,
    th_03,
    th_04,
    th_05,
    th_06,
    th_07,
    th_08,
    th_09,
    th_0A,
    th_0B,
    th_0C,
    th_0D,
    th_0E,
    th_0F,
    th_10,
    th_11,
    th_12,
    th_13,
    th_14,
    th_15,
    th_16,
    th_17,
    th_18,
    th_19,
    th_1A,
    th_1B,
    th_1C,
    th_1D,
    th_1E,
    th_1F,
};

void arm_exec_thumb(ArmCpu *c, u32 i) { thumb_fn[(i >> 11) & 31u](c, i); }
ArmHandler arm_thumb_handler_of(u32 i) { return thumb_fn[(i >> 11) & 31u]; }
