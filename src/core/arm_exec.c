/* ngage-emu: ARMv4 (32-bit ARM state) instruction execution.
 * Source: ARM Architecture Reference Manual (ARM DDI 0100E), ARMv4T. */
#include "alu.h"
#include "log.h"
#include "timing.h"

static u32 R(ArmCpu *c, int n)
{
    arm_use_reg(c, n);
    return c->r[n];
}

static void undefined(ArmCpu *c, u32 i, const char *why)
{
    if (ng_log_enabled(NG_LOG_TRACE)) {
        ng_log(NG_LOG_TRACE, "cpu: undefined %08X at %08X (%s)", i, c->pc, why);
    }
    arm_exc_undefined(c);
}

/* ---- data processing ---- */

/* Data processing. op, s (bit 20) and imm (bit 25) are passed apart
 * from the instruction so that each of dp_fn's copies has them as
 * constants. */
NG_ALWAYS_INLINE void dp_body(ArmCpu *c, u32 i, int op, int s, int imm)
{
    int rn = (int)((i >> 16) & 15u), rd = (int)((i >> 12) & 15u);
    int cin = (c->cpsr & PSR_C) != 0, sc = cin, regshift = 0, logical = 0, write = 1;
    u32 a, b, res = 0, f = c->cpsr;

    if (imm) {
        u32 rot = ((i >> 8) & 15u) * 2u;
        b = ng_ror32(i & 0xFFu, rot);
        if (rot) {
            sc = (int)(b >> 31);
        }
    } else {
        int rm = (int)(i & 15u), type = (int)((i >> 5) & 3u);
        if (i & 0x10u) {
            int rs = (int)((i >> 8) & 15u);
            u32 amt = R(c, rs) & 0xFFu;
            u32 vm = (rm == 15) ? c->pc + 12u : R(c, rm);
            regshift = 1;
            c->insn_cycles += T_DP_REGSHIFT;
            b = alu_shift_reg(type, vm, amt, cin, &sc);
        } else {
            b = alu_shift_imm(type, R(c, rm), (i >> 7) & 31u, cin, &sc);
        }
    }
    a = (rn == 15) ? c->pc + (regshift ? 12u : 8u) : R(c, rn);

    switch (op) {
    case 0x0:
        res = a & b;
        logical = 1;
        break; /* AND */
    case 0x1:
        res = a ^ b;
        logical = 1;
        break; /* EOR */
    case 0x2:
        res = alu_sub(&f, a, b, 1);
        break; /* SUB */
    case 0x3:
        res = alu_sub(&f, b, a, 1);
        break; /* RSB */
    case 0x4:
        res = alu_add(&f, a, b, 0);
        break; /* ADD */
    case 0x5:
        res = alu_add(&f, a, b, (u32)cin);
        break; /* ADC */
    case 0x6:
        res = alu_sub(&f, a, b, (u32)cin);
        break; /* SBC */
    case 0x7:
        res = alu_sub(&f, b, a, (u32)cin);
        break; /* RSC */
    case 0x8:
        res = a & b;
        logical = 1;
        write = 0;
        break; /* TST */
    case 0x9:
        res = a ^ b;
        logical = 1;
        write = 0;
        break; /* TEQ */
    case 0xA:
        res = alu_sub(&f, a, b, 1);
        write = 0;
        break; /* CMP */
    case 0xB:
        res = alu_add(&f, a, b, 0);
        write = 0;
        break; /* CMN */
    case 0xC:
        res = a | b;
        logical = 1;
        break; /* ORR */
    case 0xD:
        res = b;
        logical = 1;
        break; /* MOV */
    case 0xE:
        res = a & ~b;
        logical = 1;
        break; /* BIC */
    default:
        res = ~b;
        logical = 1;
        break; /* MVN */
    }
    if (logical) {
        f = alu_nz(f, res);
        f = (f & ~PSR_C) | (sc ? PSR_C : 0u);
    }
    c->insn_cycles += T_DP;

    if (write && rd == 15) {
        if (s) {
            if (arm_mode_has_spsr(c->cpsr)) {
                arm_set_cpsr(c, c->spsr);
            }
            /* In user mode there is none to restore, and it is a plain jump: Tony Hawk's
             * Pro Skater returns from its inner loops with MOVS PC. */
        }
        arm_write_pc(c, res & ((c->cpsr & PSR_T) ? ~1u : ~3u));
        c->insn_cycles += T_PC_WRITE;
        return;
    }
    if (write) {
        c->r[rd] = res;
    }
    if (s) {
        c->cpsr = f;
    }
}

/* The full decoder's data processing: op, s and imm read at run time. */
static void data_processing(ArmCpu *c, u32 i)
{
    dp_body(c, i, (int)((i >> 21) & 15u), (int)((i >> 20) & 1u), (int)((i >> 25) & 1u));
}

/* One copy per value of bits 25-20 (imm, op, s), for the table. */
static void dp_00(ArmCpu *c, u32 i) { dp_body(c, i, 0, 0, 0); }
static void dp_01(ArmCpu *c, u32 i) { dp_body(c, i, 0, 1, 0); }
static void dp_02(ArmCpu *c, u32 i) { dp_body(c, i, 1, 0, 0); }
static void dp_03(ArmCpu *c, u32 i) { dp_body(c, i, 1, 1, 0); }
static void dp_04(ArmCpu *c, u32 i) { dp_body(c, i, 2, 0, 0); }
static void dp_05(ArmCpu *c, u32 i) { dp_body(c, i, 2, 1, 0); }
static void dp_06(ArmCpu *c, u32 i) { dp_body(c, i, 3, 0, 0); }
static void dp_07(ArmCpu *c, u32 i) { dp_body(c, i, 3, 1, 0); }
static void dp_08(ArmCpu *c, u32 i) { dp_body(c, i, 4, 0, 0); }
static void dp_09(ArmCpu *c, u32 i) { dp_body(c, i, 4, 1, 0); }
static void dp_0A(ArmCpu *c, u32 i) { dp_body(c, i, 5, 0, 0); }
static void dp_0B(ArmCpu *c, u32 i) { dp_body(c, i, 5, 1, 0); }
static void dp_0C(ArmCpu *c, u32 i) { dp_body(c, i, 6, 0, 0); }
static void dp_0D(ArmCpu *c, u32 i) { dp_body(c, i, 6, 1, 0); }
static void dp_0E(ArmCpu *c, u32 i) { dp_body(c, i, 7, 0, 0); }
static void dp_0F(ArmCpu *c, u32 i) { dp_body(c, i, 7, 1, 0); }
static void dp_10(ArmCpu *c, u32 i) { dp_body(c, i, 8, 0, 0); }
static void dp_11(ArmCpu *c, u32 i) { dp_body(c, i, 8, 1, 0); }
static void dp_12(ArmCpu *c, u32 i) { dp_body(c, i, 9, 0, 0); }
static void dp_13(ArmCpu *c, u32 i) { dp_body(c, i, 9, 1, 0); }
static void dp_14(ArmCpu *c, u32 i) { dp_body(c, i, 10, 0, 0); }
static void dp_15(ArmCpu *c, u32 i) { dp_body(c, i, 10, 1, 0); }
static void dp_16(ArmCpu *c, u32 i) { dp_body(c, i, 11, 0, 0); }
static void dp_17(ArmCpu *c, u32 i) { dp_body(c, i, 11, 1, 0); }
static void dp_18(ArmCpu *c, u32 i) { dp_body(c, i, 12, 0, 0); }
static void dp_19(ArmCpu *c, u32 i) { dp_body(c, i, 12, 1, 0); }
static void dp_1A(ArmCpu *c, u32 i) { dp_body(c, i, 13, 0, 0); }
static void dp_1B(ArmCpu *c, u32 i) { dp_body(c, i, 13, 1, 0); }
static void dp_1C(ArmCpu *c, u32 i) { dp_body(c, i, 14, 0, 0); }
static void dp_1D(ArmCpu *c, u32 i) { dp_body(c, i, 14, 1, 0); }
static void dp_1E(ArmCpu *c, u32 i) { dp_body(c, i, 15, 0, 0); }
static void dp_1F(ArmCpu *c, u32 i) { dp_body(c, i, 15, 1, 0); }
static void dp_20(ArmCpu *c, u32 i) { dp_body(c, i, 0, 0, 1); }
static void dp_21(ArmCpu *c, u32 i) { dp_body(c, i, 0, 1, 1); }
static void dp_22(ArmCpu *c, u32 i) { dp_body(c, i, 1, 0, 1); }
static void dp_23(ArmCpu *c, u32 i) { dp_body(c, i, 1, 1, 1); }
static void dp_24(ArmCpu *c, u32 i) { dp_body(c, i, 2, 0, 1); }
static void dp_25(ArmCpu *c, u32 i) { dp_body(c, i, 2, 1, 1); }
static void dp_26(ArmCpu *c, u32 i) { dp_body(c, i, 3, 0, 1); }
static void dp_27(ArmCpu *c, u32 i) { dp_body(c, i, 3, 1, 1); }
static void dp_28(ArmCpu *c, u32 i) { dp_body(c, i, 4, 0, 1); }
static void dp_29(ArmCpu *c, u32 i) { dp_body(c, i, 4, 1, 1); }
static void dp_2A(ArmCpu *c, u32 i) { dp_body(c, i, 5, 0, 1); }
static void dp_2B(ArmCpu *c, u32 i) { dp_body(c, i, 5, 1, 1); }
static void dp_2C(ArmCpu *c, u32 i) { dp_body(c, i, 6, 0, 1); }
static void dp_2D(ArmCpu *c, u32 i) { dp_body(c, i, 6, 1, 1); }
static void dp_2E(ArmCpu *c, u32 i) { dp_body(c, i, 7, 0, 1); }
static void dp_2F(ArmCpu *c, u32 i) { dp_body(c, i, 7, 1, 1); }
static void dp_30(ArmCpu *c, u32 i) { dp_body(c, i, 8, 0, 1); }
static void dp_31(ArmCpu *c, u32 i) { dp_body(c, i, 8, 1, 1); }
static void dp_32(ArmCpu *c, u32 i) { dp_body(c, i, 9, 0, 1); }
static void dp_33(ArmCpu *c, u32 i) { dp_body(c, i, 9, 1, 1); }
static void dp_34(ArmCpu *c, u32 i) { dp_body(c, i, 10, 0, 1); }
static void dp_35(ArmCpu *c, u32 i) { dp_body(c, i, 10, 1, 1); }
static void dp_36(ArmCpu *c, u32 i) { dp_body(c, i, 11, 0, 1); }
static void dp_37(ArmCpu *c, u32 i) { dp_body(c, i, 11, 1, 1); }
static void dp_38(ArmCpu *c, u32 i) { dp_body(c, i, 12, 0, 1); }
static void dp_39(ArmCpu *c, u32 i) { dp_body(c, i, 12, 1, 1); }
static void dp_3A(ArmCpu *c, u32 i) { dp_body(c, i, 13, 0, 1); }
static void dp_3B(ArmCpu *c, u32 i) { dp_body(c, i, 13, 1, 1); }
static void dp_3C(ArmCpu *c, u32 i) { dp_body(c, i, 14, 0, 1); }
static void dp_3D(ArmCpu *c, u32 i) { dp_body(c, i, 14, 1, 1); }
static void dp_3E(ArmCpu *c, u32 i) { dp_body(c, i, 15, 0, 1); }
static void dp_3F(ArmCpu *c, u32 i) { dp_body(c, i, 15, 1, 1); }

static void (*const dp_fn[64])(ArmCpu *c, u32 i) = {
    dp_00,
    dp_01,
    dp_02,
    dp_03,
    dp_04,
    dp_05,
    dp_06,
    dp_07,
    dp_08,
    dp_09,
    dp_0A,
    dp_0B,
    dp_0C,
    dp_0D,
    dp_0E,
    dp_0F,
    dp_10,
    dp_11,
    dp_12,
    dp_13,
    dp_14,
    dp_15,
    dp_16,
    dp_17,
    dp_18,
    dp_19,
    dp_1A,
    dp_1B,
    dp_1C,
    dp_1D,
    dp_1E,
    dp_1F,
    dp_20,
    dp_21,
    dp_22,
    dp_23,
    dp_24,
    dp_25,
    dp_26,
    dp_27,
    dp_28,
    dp_29,
    dp_2A,
    dp_2B,
    dp_2C,
    dp_2D,
    dp_2E,
    dp_2F,
    dp_30,
    dp_31,
    dp_32,
    dp_33,
    dp_34,
    dp_35,
    dp_36,
    dp_37,
    dp_38,
    dp_39,
    dp_3A,
    dp_3B,
    dp_3C,
    dp_3D,
    dp_3E,
    dp_3F,
};

/* ---- multiply ---- */

static void multiply(ArmCpu *c, u32 i)
{
    int acc = (i >> 21) & 1u, s = (i >> 20) & 1u;
    int rd = (int)((i >> 16) & 15u), rn = (int)((i >> 12) & 15u);
    int rs = (int)((i >> 8) & 15u), rm = (int)(i & 15u);
    u32 vs = R(c, rs), res = R(c, rm) * vs;
    if (acc) {
        res += R(c, rn);
    }
    if (rd == 15 || rd == rm) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE MUL operands at %08X", c->pc);
    }
    c->insn_cycles += T_MUL_BASE + alu_mul_steps(vs, 1);
    c->r[rd] = res;
    /* ARMv4 leaves C UNPREDICTABLE after MULS; kept unchanged here. */
    if (s) {
        c->cpsr = alu_nz(c->cpsr, res);
    }
}

static void multiply_long(ArmCpu *c, u32 i)
{
    int sgn = (i >> 22) & 1u, acc = (i >> 21) & 1u, s = (i >> 20) & 1u;
    int rdhi = (int)((i >> 16) & 15u), rdlo = (int)((i >> 12) & 15u);
    int rs = (int)((i >> 8) & 15u), rm = (int)(i & 15u);
    u32 vs = R(c, rs), vm = R(c, rm);
    u64 res;
    if (sgn) {
        res = (u64)((s64)(s32)vm * (s64)(s32)vs);
    } else {
        res = (u64)vm * (u64)vs;
    }
    if (acc) {
        res += ((u64)R(c, rdhi) << 32) | R(c, rdlo);
    }
    c->insn_cycles += T_MULL_BASE + alu_mul_steps(vs, sgn);
    c->r[rdlo] = (u32)res;
    c->r[rdhi] = (u32)(res >> 32);
    if (s) {
        u32 f = c->cpsr & ~(PSR_N | PSR_Z);
        if (res >> 63) {
            f |= PSR_N;
        }
        if (res == 0) {
            f |= PSR_Z;
        }
        c->cpsr = f; /* C and V UNPREDICTABLE on ARMv4; kept */
    }
}

/* ---- loads and stores ---- */

static u32 rotate_unaligned(u32 v, u32 addr)
{
    return ng_ror32(v, (addr & 3u) * 8u);
}

static void single_transfer(ArmCpu *c, u32 i)
{
    int p = (i >> 24) & 1u, u = (i >> 23) & 1u, byte = (i >> 22) & 1u;
    int w = (i >> 21) & 1u, load = (i >> 20) & 1u;
    int rn = (int)((i >> 16) & 15u), rd = (int)((i >> 12) & 15u);
    int user = !p && w; /* LDRT/STRT */
    u32 off, base, addr, ea;

    if (i & (1u << 25)) {
        int sc;
        off = alu_shift_imm((int)((i >> 5) & 3u), R(c, (int)(i & 15u)), (i >> 7) & 31u,
                            (c->cpsr & PSR_C) != 0, &sc);
    } else {
        off = i & 0xFFFu;
    }
    base = R(c, rn); /* r15 reads as pc + 8 */
    addr = u ? base + off : base - off;
    ea = p ? addr : base;

    if (load) {
        u32 v;
        c->insn_cycles += T_LDR;
        if (byte) {
            v = arm_read(c, ea, 1, user);
        } else {
            v = rotate_unaligned(arm_read(c, ea, 4, user), ea);
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        if ((!p || w) && rn != 15) {
            c->r[rn] = addr;
        }
        if (rd == 15) {
            arm_write_pc(c, v & ~3u); /* no interworking on ARMv4T */
            c->insn_cycles += T_LDR_PC - T_LDR;
        } else {
            c->r[rd] = v;
            arm_loaded_reg(c, rd, byte ? T_LOAD_LAT_SUB : T_LOAD_LAT);
        }
    } else {
        u32 v = (rd == 15) ? c->pc + 12u : R(c, rd);
        c->insn_cycles += T_STR;
        if (byte) {
            arm_write(c, ea, v & 0xFFu, 1, user);
        } else {
            arm_write(c, ea, v, 4, user);
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        if ((!p || w) && rn != 15) {
            c->r[rn] = addr;
        }
    }
}

static void halfword_transfer(ArmCpu *c, u32 i)
{
    int p = (i >> 24) & 1u, u = (i >> 23) & 1u, imm = (i >> 22) & 1u;
    int w = (i >> 21) & 1u, load = (i >> 20) & 1u, sh = (int)((i >> 5) & 3u);
    int rn = (int)((i >> 16) & 15u), rd = (int)((i >> 12) & 15u);
    u32 off, base, addr, ea, v;

    if (!load && sh != 1) {
        undefined(c, i, "LDRD/STRD (ARMv5E)");
        return;
    }
    if (!p && w) {
        undefined(c, i, "halfword with P=0 W=1");
        return;
    }
    off = imm ? (((i >> 4) & 0xF0u) | (i & 0xFu)) : R(c, (int)(i & 15u));
    base = R(c, rn);
    addr = u ? base + off : base - off;
    ea = p ? addr : base;

    if (load) {
        c->insn_cycles += T_LDR;
        if (sh != 2 && (ea & 1u)) {
            ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE unaligned halfword load [%08X] at %08X", ea, c->pc);
        }
        switch (sh) {
        case 1:
            v = arm_read(c, ea, 2, 0);
            break; /* LDRH */
        case 2:
            v = arm_read(c, ea, 1, 0);
            v = (u32)(s32)(int8_t)(u8)v;
            break; /* LDRSB */
        default:
            v = arm_read(c, ea, 2, 0);
            v = (u32)(s32)(int16_t)(u16)v;
            break; /* LDRSH */
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        if ((!p || w) && rn != 15) {
            c->r[rn] = addr;
        }
        if (rd == 15) {
            arm_write_pc(c, v & ~3u);
            c->insn_cycles += T_LDR_PC - T_LDR;
        } else {
            c->r[rd] = v;
            arm_loaded_reg(c, rd, T_LOAD_LAT_SUB);
        }
    } else {
        v = (rd == 15) ? c->pc + 12u : R(c, rd);
        c->insn_cycles += T_STR;
        arm_write(c, ea, v & 0xFFFFu, 2, 0);
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        if ((!p || w) && rn != 15) {
            c->r[rn] = addr;
        }
    }
}

static void swap(ArmCpu *c, u32 i)
{
    int byte = (i >> 22) & 1u;
    int rn = (int)((i >> 16) & 15u), rd = (int)((i >> 12) & 15u), rm = (int)(i & 15u);
    u32 addr = R(c, rn), src = R(c, rm), t;
    c->insn_cycles += T_SWP;
    if (byte) {
        t = arm_read(c, addr, 1, 0);
        if (!c->abort) {
            arm_write(c, addr, src & 0xFFu, 1, 0);
        }
    } else {
        t = rotate_unaligned(arm_read(c, addr, 4, 0), addr);
        if (!c->abort) {
            arm_write(c, addr, src, 4, 0);
        }
    }
    if (c->abort) {
        arm_exc_data_abort(c);
        return;
    }
    c->r[rd] = t;
    arm_loaded_reg(c, rd, byte ? T_LOAD_LAT_SUB : T_LOAD_LAT);
}

static void block_transfer(ArmCpu *c, u32 i)
{
    int p = (i >> 24) & 1u, u = (i >> 23) & 1u, s = (i >> 22) & 1u;
    int w = (i >> 21) & 1u, load = (i >> 20) & 1u, rn = (int)((i >> 16) & 15u);
    u32 list = i & 0xFFFFu, base = R(c, rn), addr, new_base;
    int n = ng_popcount16(list), r;
    int user_bank = s && !(load && (list & 0x8000u));

    if (n == 0) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE empty LDM/STM list at %08X", c->pc);
        c->insn_cycles += T_LDM_MIN;
        return;
    }
    if (user_bank && w) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE user-bank LDM/STM with writeback at %08X", c->pc);
    }

    new_base = u ? base + 4u * (u32)n : base - 4u * (u32)n;
    if (u) {
        addr = p ? base + 4u : base;
    } else {
        addr = p ? new_base : new_base + 4u;
    }
    /* Loading PC: n + 4 cycles, even for PC alone [DEV] */
    c->insn_cycles += (load && (list & 0x8000u)) ? n : n < T_LDM_MIN ? T_LDM_MIN
                                                                     : n;

    if (load) {
        u32 vals[16];
        int abort_at = -1;
        for (r = 0; r < 16; r++) {
            if (!(list & (1u << r))) {
                continue;
            }
            vals[r] = arm_read_block(c, addr);
            if (c->abort && abort_at < 0) {
                abort_at = r;
            }
            addr += 4u;
        }
        if (abort_at >= 0) {
            /* Base-restored model: registers before the abort are loaded,
             * the base and PC are not. */
            for (r = 0; r < abort_at; r++) {
                if ((list & (1u << r)) && r != rn && r != 15) {
                    if (user_bank) {
                        arm_set_user_reg(c, r, vals[r]);
                    } else {
                        c->r[r] = vals[r];
                    }
                }
            }
            arm_exc_data_abort(c);
            return;
        }
        for (r = 0; r < 15; r++) {
            if (!(list & (1u << r))) {
                continue;
            }
            if (user_bank) {
                arm_set_user_reg(c, r, vals[r]);
            } else {
                c->r[r] = vals[r];
            }
        }
        /* The base in the list with writeback [DEV, ngbench]: it holds the
         * written-back address, unless it is the last of two or more
         * registers (PC counting), when it holds the loaded word. */
        if (w && (!(list & (1u << rn)) || n == 1 || (list >> rn) != 1u)) {
            c->r[rn] = new_base;
        }
        /* Only the last register loaded has a result latency, and not when
         * it is the only one: an LDM of one register takes two cycles. */
        if (n >= 2 && !(list & 0x8000u)) {
            for (r = 14; !(list & (1u << r)); r--) {
            }
            arm_loaded_reg(c, r, T_LOAD_LAT);
        }
        if (list & 0x8000u) {
            if (s) {
                if (arm_mode_has_spsr(c->cpsr)) {
                    arm_set_cpsr(c, c->spsr);
                } else {
                    ng_log(NG_LOG_WARN, "cpu: LDM ^ in user/system mode at %08X", c->pc);
                }
            }
            arm_write_pc(c, vals[15] & ((c->cpsr & PSR_T) ? ~1u : ~3u));
            c->insn_cycles += T_LDM_PC;
        }
    } else {
        for (r = 0; r < 16; r++) {
            u32 v;
            if (!(list & (1u << r))) {
                continue;
            }
            /* The base, wherever it is in the list, is stored as it was:
             * the ARM9TDMI writes it back after the transfer (unlike the
             * ARM7TDMI, which stores the new base unless it is first).
             * Games rely on it: Glimmerati's span renderer saves sp with
             * STMDB sp!, {r4-r12, sp, lr} and returns with LDMIA sp!,
             * {r4-r12, sp, lr}. */
            if (r == 15) {
                v = c->pc + 12u;
            } else {
                v = user_bank ? arm_get_user_reg(c, r) : R(c, r);
            }
            arm_write_block(c, addr, v);
            addr += 4u;
        }
        if (c->abort) {
            arm_exc_data_abort(c);
            return;
        }
        if (w) {
            c->r[rn] = new_base;
        }
        if (n == 1) {
            /* [DEV, Thumb PUSH] [HYP, ARM STM] an STM of one register takes
             * 2 cycles, its store in the first: the load after it loses
             * no cycle */
            c->st_pc = 1u;
        }
    }
}

/* ---- PSR transfer ---- */

static void mrs(ArmCpu *c, u32 i)
{
    int rd = (int)((i >> 12) & 15u);
    u32 v;
    if (i & (1u << 22)) {
        if (!arm_mode_has_spsr(c->cpsr)) {
            ng_log(NG_LOG_WARN, "cpu: MRS SPSR in user/system mode at %08X", c->pc);
            v = c->cpsr;
        } else {
            v = c->spsr;
        }
    } else {
        v = c->cpsr;
    }
    c->insn_cycles += T_MRS;
    c->r[rd] = v;
}

static void msr(ArmCpu *c, u32 i)
{
    u32 v, mask = 0;
    int spsr = (i >> 22) & 1u;
    if (i & (1u << 25)) {
        v = ng_ror32(i & 0xFFu, ((i >> 8) & 15u) * 2u);
    } else {
        v = R(c, (int)(i & 15u));
    }
    if (i & (1u << 19)) {
        mask |= 0xF0000000u; /* f: flags (other bits reserved) */
    }
    if (i & (1u << 16)) {
        mask |= 0x000000FFu; /* c: control */
    }

    if (spsr) {
        if (!arm_mode_has_spsr(c->cpsr)) {
            ng_log(NG_LOG_WARN, "cpu: MSR SPSR in user/system mode at %08X", c->pc);
            return;
        }
        c->spsr = (c->spsr & ~mask) | (v & mask);
        c->insn_cycles += T_MSR_SPSR;
        return;
    }
    if ((c->cpsr & 0x1Fu) == ARM_MODE_USR) {
        mask &= 0xF0000000u;
    }
    if ((mask & PSR_T) && ((v ^ c->cpsr) & PSR_T)) {
        ng_log(NG_LOG_WARN, "cpu: UNPREDICTABLE MSR to the T bit at %08X (ignored)", c->pc);
        mask &= ~PSR_T;
    }
    if (mask & 0xFFu) {
        arm_set_cpsr(c, (c->cpsr & ~mask) | (v & mask));
        c->insn_cycles += T_MSR_CTRL;
    } else {
        c->cpsr = (c->cpsr & ~mask) | (v & mask);
        c->insn_cycles += T_MSR;
    }
}

/* ---- coprocessor ---- */

static void coproc_reg(ArmCpu *c, u32 i)
{
    int load = (i >> 20) & 1u, cp = (int)((i >> 8) & 15u);
    int opc1 = (int)((i >> 21) & 7u), crn = (int)((i >> 16) & 15u);
    int rd = (int)((i >> 12) & 15u), opc2 = (int)((i >> 5) & 7u), crm = (int)(i & 15u);
    u32 v = 0;

    if (cp == 14) {
        /* Debug communications channel: no debugger attached. */
        if (load) {
            if (rd == 15) {
                c->cpsr &= 0x0FFFFFFFu;
            } else {
                c->r[rd] = 0;
            }
        }
        c->insn_cycles += load ? T_MRC : T_MCR;
        return;
    }
    if (cp != 15 || (c->cpsr & 0x1Fu) == ARM_MODE_USR) {
        undefined(c, i, "coprocessor");
        return;
    }
    if (load) {
        /* [DEV] an MRC right after another to the same register waits a
         * cycle, whichever registers they read; to another it does not
         * (cpu11.txt). */
        if (rd == c->mrc_rd && c->pc - c->mrc_pc == 4u && c->cycles == c->mrc_end) {
            c->insn_cycles++;
        }
        c->mrc_pc = c->pc;
        c->mrc_rd = rd;
        if (!cp15_mrc(c, opc1, crn, crm, opc2, &v)) {
            undefined(c, i, "MRC p15");
            return;
        }
        if (rd == 15) {
            c->cpsr = (c->cpsr & 0x0FFFFFFFu) | (v & 0xF0000000u);
        } else {
            c->r[rd] = v;
            c->insn_cycles += T_MRC;
            c->mrc_end = c->cycles + (u64)c->insn_cycles;
            arm_loaded_reg(c, rd, T_LOAD_LAT);
            return;
        }
        c->insn_cycles += T_MRC;
    } else {
        v = (rd == 15) ? c->pc + 12u : R(c, rd);
        c->bus->effects++;
        if (!cp15_mcr(c, opc1, crn, crm, opc2, v)) {
            undefined(c, i, "MCR p15");
            return;
        }
        c->insn_cycles += T_MCR;
    }
}

/* ---- decoder ---- */

/* Decoding by table. Bits 27-20 and 7-4 of an instruction (its index into
 * arm_handler[]) settle its class for nearly every encoding. The table is
 * worked out from exec_arm_full's own tests: for each index each test
 * either holds for every instruction with that index, holds for none, or
 * depends on the other bits. The first test that holds gives the class;
 * one that depends sends the index to exec_arm_full, which then decides
 * exactly as before. So both give the same handler for every
 * instruction. Each index holds the handler itself, so an instruction
 * costs one indirect call (data processing: the copy for its bits 25-20). */
enum
{
    D_FULL = 0, /* exec_arm_full decides */
    D_DP,
    D_SINGLE,
    D_HALF,
    D_BLOCK,
    D_BRANCH,
    D_MUL,
    D_MULL
};

#define D_FIXED 0x0FF000F0u /* the bits the index holds */

/* The handler for each index; filled by arm_decode_init. */
static void (*arm_handler[4096])(ArmCpu *c, u32 i);

static void exec_arm_full(ArmCpu *c, u32 i);

/* Does (i & m) == v hold for the instructions whose index bits are x:
 * 0 for none, 1 for all, 2 depending on the other bits. */
static int d_test(u32 x, u32 m, u32 v)
{
    if ((x ^ v) & m & D_FIXED) {
        return 0;
    }
    return (m & ~D_FIXED) ? 2 : 1;
}

/* exec_arm_full's tests for the index bits x, in its order. */
static u8 d_class(u32 x)
{
    static const struct
    {
        u32 m, v;
        u8 cls;
    } op0[] = {
        { 0x0FFFFFF0u, 0x012FFF10u, D_FULL }, /* BX */
        { 0x0FC000F0u, 0x00000090u, D_MUL },
        { 0x0F8000F0u, 0x00800090u, D_MULL },
        { 0x0FB00FF0u, 0x01000090u, D_FULL }, /* SWP */
        { 0x0E000090u, 0x00000090u, D_HALF }, /* and (i & 0x60) */
        { 0x0E000090u, 0x00000090u, D_FULL }, /* undefined */
        { 0x0FBF0FFFu, 0x010F0000u, D_FULL }, /* MRS */
        { 0x0FB0FFF0u, 0x0120F000u, D_FULL }, /* MSR */
        { 0x01900000u, 0x01000000u, D_FULL }, /* misc (ARMv5) */
    };
    size_t k;
    int t;
    switch ((x >> 25) & 7u) {
    case 0:
        for (k = 0; k < sizeof op0 / sizeof op0[0]; k++) {
            t = d_test(x, op0[k].m, op0[k].v);
            if (k == 4 && !(x & 0x60u)) {
                t = 0;
            }
            if (t == 2) {
                return D_FULL;
            }
            if (t == 1) {
                return op0[k].cls;
            }
        }
        return D_DP;
    case 1:
        t = d_test(x, 0x0FB0F000u, 0x0320F000u); /* MSR immediate */
        if (t) {
            return D_FULL;
        }
        t = d_test(x, 0x01900000u, 0x01000000u); /* misc immediate */
        return t ? D_FULL : D_DP;
    case 2:
        return D_SINGLE;
    case 3:
        return (x & 0x10u) ? D_FULL : D_SINGLE;
    case 4:
        return D_BLOCK;
    case 5:
        return D_BRANCH;
    default:
        return D_FULL;
    }
}

/* B, BL */
static void branch(ArmCpu *c, u32 i)
{
    u32 off = (i & 0x00FFFFFFu) << 2;
    if (off & 0x02000000u) {
        off |= 0xFC000000u;
    }
    if (i & (1u << 24)) {
        c->r[14] = c->pc + 4u;
    }
    arm_write_pc(c, c->pc + 8u + off);
    c->insn_cycles += T_BRANCH;
}

void arm_decode_init(void)
{
    u32 n;
    for (n = 0; n < 4096; n++) {
        void (*h)(ArmCpu *, u32);
        switch (d_class((n & 0xFF0u) << 16 | (n & 0xFu) << 4)) {
        case D_DP:
            h = dp_fn[(n >> 4) & 63u]; /* bits 25-20 */
            break;
        case D_SINGLE:
            h = single_transfer;
            break;
        case D_HALF:
            h = halfword_transfer;
            break;
        case D_BLOCK:
            h = block_transfer;
            break;
        case D_BRANCH:
            h = branch;
            break;
        case D_MUL:
            h = multiply;
            break;
        case D_MULL:
            h = multiply_long;
            break;
        default:
            h = exec_arm_full;
            break;
        }
        arm_handler[n] = h;
    }
}

/* ---- decoder ---- */

/* The full decoder: every instruction class, in the order the
 * architecture's encoding tables test them. */
static void exec_arm_full(ArmCpu *c, u32 i)
{
    switch ((i >> 25) & 7u) {
    case 0:
        if ((i & 0x0FFFFFF0u) == 0x012FFF10u) { /* BX */
            u32 t = R(c, (int)(i & 15u));
            if (t & 1u) {
                c->cpsr |= PSR_T;
                arm_write_pc(c, t & ~1u);
            } else {
                c->cpsr &= ~PSR_T;
                arm_write_pc(c, t & ~3u);
            }
            c->insn_cycles += T_BRANCH;
        } else if ((i & 0x0FC000F0u) == 0x00000090u) {
            multiply(c, i);
        } else if ((i & 0x0F8000F0u) == 0x00800090u) {
            multiply_long(c, i);
        } else if ((i & 0x0FB00FF0u) == 0x01000090u) {
            swap(c, i);
        } else if ((i & 0x0E000090u) == 0x00000090u && (i & 0x60u)) {
            halfword_transfer(c, i);
        } else if ((i & 0x0E000090u) == 0x00000090u) {
            undefined(c, i, "multiply space");
        } else if ((i & 0x0FBF0FFFu) == 0x010F0000u) {
            mrs(c, i);
        } else if ((i & 0x0FB0FFF0u) == 0x0120F000u) {
            msr(c, i);
        } else if ((i & 0x01900000u) == 0x01000000u) {
            undefined(c, i, "misc (ARMv5)");
        } else {
            data_processing(c, i);
        }
        break;
    case 1:
        if ((i & 0x0FB0F000u) == 0x0320F000u) {
            msr(c, i);
        } else if ((i & 0x01900000u) == 0x01000000u) {
            undefined(c, i, "misc imm");
        } else {
            data_processing(c, i);
        }
        break;
    case 2:
        single_transfer(c, i);
        break;
    case 3:
        if (i & 0x10u) {
            undefined(c, i, "undefined space");
        } else {
            single_transfer(c, i);
        }
        break;
    case 4:
        block_transfer(c, i);
        break;
    case 5:
        branch(c, i);
        break;
    case 6:
        undefined(c, i, "LDC/STC");
        break;
    default:
        if (i & (1u << 24)) {
            arm_exc_swi(c);
        } else if (i & 0x10u) {
            coproc_reg(c, i);
        } else {
            undefined(c, i, "CDP");
        }
        break;
    }
}

void arm_exec_arm_full(ArmCpu *c, u32 i)
{
    if (!arm_cond(c->cpsr, i >> 28)) {
        c->insn_cycles += 1;
        return;
    }
    exec_arm_full(c, i);
}

ArmHandler arm_handler_of(u32 i) { return arm_handler[((i >> 16) & 0xFF0u) | ((i >> 4) & 0xFu)]; }

void arm_exec_arm(ArmCpu *c, u32 i)
{
    if (!arm_cond(c->cpsr, i >> 28)) {
        c->insn_cycles += 1;
        return;
    }
    arm_handler[((i >> 16) & 0xFF0u) | ((i >> 4) & 0xFu)](c, i);
}
