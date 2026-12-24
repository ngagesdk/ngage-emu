/* ngage-emu: ALU and barrel shifter shared by the ARM and Thumb decoders. */
#ifndef NG_ALU_H
#define NG_ALU_H

#include "arm920t.h"

/* Bodies the compiler copies into each caller, so that arguments
 * that are constants there fold away. */
#if defined(__GNUC__) || defined(__clang__)
#define NG_ALWAYS_INLINE static inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define NG_ALWAYS_INLINE static __forceinline
#else
#define NG_ALWAYS_INLINE static inline
#endif

enum
{
    SH_LSL = 0,
    SH_LSR = 1,
    SH_ASR = 2,
    SH_ROR = 3
};

/* Shift by an immediate amount (0..31) with the ARM special encodings:
 * LSR #0 and ASR #0 mean #32, ROR #0 means RRX. */
static inline u32 alu_shift_imm(int type, u32 v, unsigned amt, int cin, int *cout)
{
    switch (type) {
    case SH_LSL:
        if (amt == 0) {
            *cout = cin;
            return v;
        }
        *cout = (int)((v >> (32u - amt)) & 1u);
        return v << amt;
    case SH_LSR:
        if (amt == 0) {
            *cout = (int)(v >> 31);
            return 0;
        }
        *cout = (int)((v >> (amt - 1u)) & 1u);
        return v >> amt;
    case SH_ASR:
        if (amt == 0) {
            *cout = (int)(v >> 31);
            return (v & 0x80000000u) ? 0xFFFFFFFFu : 0u;
        }
        *cout = (int)((v >> (amt - 1u)) & 1u);
        return (v & 0x80000000u) ? ~(~v >> amt) : v >> amt;
    default:
        if (amt == 0) {
            *cout = (int)(v & 1u);
            return ((u32)cin << 31) | (v >> 1);
        }
        *cout = (int)((v >> (amt - 1u)) & 1u);
        return ng_ror32(v, amt);
    }
}

/* Shift by a register amount: only the bottom byte counts. */
static inline u32 alu_shift_reg(int type, u32 v, u32 amt, int cin, int *cout)
{
    amt &= 0xFFu;
    if (amt == 0) {
        *cout = cin;
        return v;
    }
    switch (type) {
    case SH_LSL:
        if (amt < 32) {
            *cout = (int)((v >> (32u - amt)) & 1u);
            return v << amt;
        }
        *cout = (amt == 32) ? (int)(v & 1u) : 0;
        return 0;
    case SH_LSR:
        if (amt < 32) {
            *cout = (int)((v >> (amt - 1u)) & 1u);
            return v >> amt;
        }
        *cout = (amt == 32) ? (int)(v >> 31) : 0;
        return 0;
    case SH_ASR:
        if (amt < 32) {
            *cout = (int)((v >> (amt - 1u)) & 1u);
            return (v & 0x80000000u) ? ~(~v >> amt) : v >> amt;
        }
        *cout = (int)(v >> 31);
        return (v & 0x80000000u) ? 0xFFFFFFFFu : 0u;
    default:
        if ((amt & 31u) == 0) {
            *cout = (int)(v >> 31);
            return v;
        }
        *cout = (int)((v >> ((amt & 31u) - 1u)) & 1u);
        return ng_ror32(v, amt & 31u);
    }
}

static inline u32 alu_nz(u32 cpsr, u32 r)
{
    cpsr &= ~(PSR_N | PSR_Z);
    if (r & 0x80000000u) {
        cpsr |= PSR_N;
    }
    if (r == 0) {
        cpsr |= PSR_Z;
    }
    return cpsr;
}

/* a + b + carry_in, with full NZCV. */
static inline u32 alu_add(u32 *cpsr, u32 a, u32 b, u32 cin)
{
    u64 wide = (u64)a + (u64)b + (u64)cin;
    u32 r = (u32)wide;
    u32 f = alu_nz(*cpsr, r) & ~(PSR_C | PSR_V);
    if (wide >> 32) {
        f |= PSR_C;
    }
    if (((a ^ r) & (b ^ r)) & 0x80000000u) {
        f |= PSR_V;
    }
    *cpsr = f;
    return r;
}

/* a - b - !carry_in == a + ~b + carry_in (ARM carry = NOT borrow). */
static inline u32 alu_sub(u32 *cpsr, u32 a, u32 b, u32 cin)
{
    return alu_add(cpsr, a, ~b, cin);
}

/* Condition check: bit NZCV (CPSR[31:28]) of entry `cond` says whether the
 * condition holds for those flags. NV (0xF) never executes on ARMv4. */
static inline int arm_cond(u32 cpsr, u32 cond)
{
    static const u16 holds[16] = {
        0xF0F0u, /* EQ: Z */
        0x0F0Fu, /* NE: !Z */
        0xCCCCu, /* CS: C */
        0x3333u, /* CC: !C */
        0xFF00u, /* MI: N */
        0x00FFu, /* PL: !N */
        0xAAAAu, /* VS: V */
        0x5555u, /* VC: !V */
        0x0C0Cu, /* HI: C && !Z */
        0xF3F3u, /* LS: !C || Z */
        0xAA55u, /* GE: N == V */
        0x55AAu, /* LT: N != V */
        0x0A05u, /* GT: !Z && N == V */
        0xF5FAu, /* LE: Z || N != V */
        0xFFFFu, /* AL */
        0x0000u  /* NV */
    };
    return (holds[cond & 15u] >> (cpsr >> 28)) & 1u;
}

/* Number of 8-bit Booth steps the ARM9TDMI multiplier needs for Rs. */
static inline int alu_mul_steps(u32 rs, int is_signed)
{
    if (is_signed) {
        if ((rs & 0xFFFFFF00u) == 0 || (rs & 0xFFFFFF00u) == 0xFFFFFF00u) {
            return 1;
        }
        if ((rs & 0xFFFF0000u) == 0 || (rs & 0xFFFF0000u) == 0xFFFF0000u) {
            return 2;
        }
        if ((rs & 0xFF000000u) == 0 || (rs & 0xFF000000u) == 0xFF000000u) {
            return 3;
        }
        return 4;
    }
    if ((rs & 0xFFFFFF00u) == 0) {
        return 1;
    }
    if ((rs & 0xFFFF0000u) == 0) {
        return 2;
    }
    if ((rs & 0xFF000000u) == 0) {
        return 3;
    }
    return 4;
}

#endif
