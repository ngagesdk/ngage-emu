/* What a compiler for the ARMv4T expects of its library, for musl and BusyBox: division,
 * shifts of 64 bits, and floating point, which musl's printf wants for long double (here
 * the same as double). Rounds to the nearest, ties to even; no exceptions, and numbers
 * below 2^-1022 are 0. With RT_TEST the names are others, for a test on a computer. */
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;

#ifdef RT_TEST
#define F(name) rt_##name
#define ABI
#else
#define F(name) __aeabi_##name
#define ABI     __attribute__((pcs("aapcs")))
#endif

typedef union Pair
{
    u64 v;
    struct
    {
        u32 lo, hi;
    } p;
} Pair;

typedef union Double
{
    double d;
    u64 v;
} Double;

typedef union Single
{
    float f;
    u32 v;
} Single;

ABI u64 F(llsl)(u64 v, int n);
ABI u64 F(llsr)(u64 v, int n);
ABI s64 F(lasr)(s64 v, int n);
ABI u64 F(uidivmod)(u32 n, u32 d);
ABI u32 F(uidiv)(u32 n, u32 d);
ABI u64 F(idivmod)(int n, int d);
ABI int F(idiv)(int n, int d);
ABI double F(dadd)(double a, double b);
ABI double F(dsub)(double a, double b);
ABI double F(drsub)(double a, double b);
ABI double F(dmul)(double a, double b);
ABI double F(ddiv)(double a, double b);
ABI int F(dcmpeq)(double a, double b);
ABI int F(dcmplt)(double a, double b);
ABI int F(dcmple)(double a, double b);
ABI int F(dcmpge)(double a, double b);
ABI int F(dcmpgt)(double a, double b);
ABI int F(dcmpun)(double a, double b);
ABI double F(ul2d)(u64 v);
ABI double F(l2d)(s64 v);
ABI double F(ui2d)(u32 v);
ABI double F(i2d)(int v);
ABI u64 F(d2ulz)(double d);
ABI s64 F(d2lz)(double d);
ABI u32 F(d2uiz)(double d);
ABI int F(d2iz)(double d);
ABI float F(d2f)(double d);
ABI double F(f2d)(float f);
ABI float F(i2f)(int v);
ABI float F(ui2f)(u32 v);
ABI float F(l2f)(s64 v);
ABI float F(fadd)(float a, float b);
ABI float F(fsub)(float a, float b);
ABI float F(fmul)(float a, float b);
ABI float F(fdiv)(float a, float b);
ABI int F(fcmpeq)(float a, float b);
ABI int F(fcmplt)(float a, float b);
ABI int F(fcmple)(float a, float b);
ABI int F(fcmpge)(float a, float b);
ABI int F(fcmpgt)(float a, float b);
ABI int F(fcmpun)(float a, float b);
ABI int F(f2iz)(float f);
ABI s64 F(f2lz)(float f);
u64 rt_udivmod(u64 n, u64 d, u64 *rest);

ABI u64 F(llsl)(u64 v, int n)
{
    Pair a, b;

    a.v = v;
    b.p.hi = n > 31 ? a.p.lo << (n - 32) : n ? a.p.hi << n | a.p.lo >> (32 - n)
                                             : a.p.hi;
    b.p.lo = n > 31 ? 0 : a.p.lo << n;
    return b.v;
}

ABI u64 F(llsr)(u64 v, int n)
{
    Pair a, b;

    a.v = v;
    b.p.lo = n > 31 ? a.p.hi >> (n - 32) : n ? a.p.lo >> n | a.p.hi << (32 - n)
                                             : a.p.lo;
    b.p.hi = n > 31 ? 0 : a.p.hi >> n;
    return b.v;
}

ABI s64 F(lasr)(s64 v, int n)
{
    Pair a, b;
    int hi;

    a.v = (u64)v;
    hi = (int)a.p.hi;
    b.p.lo = n > 31 ? (u32)(hi >> (n - 32)) : n ? a.p.lo >> n | a.p.hi << (32 - n)
                                                : a.p.lo;
    b.p.hi = (u32)(hi >> (n > 31 ? 31 : n));
    return (s64)b.v;
}

/* The quotient, and the rest in the upper half: r0 and r1 */
ABI u64 F(uidivmod)(u32 n, u32 d)
{
    u32 bit = 1, q = 0;
    Pair r;

    if (d) {
        while (d < n && !(d & 0x80000000u)) {
            d <<= 1;
            bit <<= 1;
        }
        for (; bit; bit >>= 1, d >>= 1) {
            if (n >= d) {
                n -= d;
                q |= bit;
            }
        }
    }
    r.p.lo = q;
    r.p.hi = n;
    return r.v;
}

ABI u32 F(uidiv)(u32 n, u32 d) { return (u32)F(uidivmod)(n, d); }

ABI u64 F(idivmod)(int n, int d)
{
    Pair r;

    r.v = F(uidivmod)(n < 0 ? 0 - (u32)n : (u32)n, d < 0 ? 0 - (u32)d : (u32)d);
    if ((n < 0) != (d < 0)) {
        r.p.lo = 0 - r.p.lo;
    }
    if (n < 0) {
        r.p.hi = 0 - r.p.hi;
    }
    return r.v;
}

ABI int F(idiv)(int n, int d) { return (int)F(idivmod)(n, d); }

u64 rt_udivmod(u64 n, u64 d, u64 *rest)
{
    u64 bit = 1, q = 0;

    if (d) {
        while (d < n && !(d >> 63)) {
            d <<= 1;
            bit <<= 1;
        }
        for (; bit; bit >>= 1, d >>= 1) {
            if (n >= d) {
                n -= d;
                q |= bit;
            }
        }
    }
    *rest = n;
    return q;
}

#ifndef RT_TEST
/* The quotient in r0 and r1, the rest in r2 and r3 */
u64 rt_divmod(s64 n, s64 d, s64 *rest);
u64 rt_divmod(s64 n, s64 d, s64 *rest)
{
    u64 r, q = rt_udivmod(n < 0 ? 0 - (u64)n : (u64)n, d < 0 ? 0 - (u64)d : (u64)d, &r);

    *rest = (s64)(n < 0 ? 0 - r : r);
    return (n < 0) != (d < 0) ? 0 - q : q;
}

#define LONG_DIVISION(name, by)                                                                      \
    __attribute__((naked)) void name(void);                                                          \
    __attribute__((naked)) void name(void)                                                           \
    {                                                                                                \
        __asm__("push {r4, lr}\n sub sp, sp, #16\n add r4, sp, #8\n str r4, [sp]\n bl " by           \
                "\n ldr r2, [sp, #8]\n ldr r3, [sp, #12]\n add sp, sp, #16\n pop {r4, lr}\n bx lr"); \
    }
LONG_DIVISION(__aeabi_uldivmod, "rt_udivmod")
LONG_DIVISION(__aeabi_ldivmod, "rt_divmod")

int raise(int n);
int __aeabi_idiv0(int v);
int __aeabi_idiv0(int v) { return v; }
#endif

/* --- double: a sign, 11 bits of exponent, 52 of the number --- */

#define SIGN     0x8000000000000000ull
#define INF      0x7FF0000000000000ull
#define NONE     0x7FF8000000000000ull
#define ONE      0x0010000000000000ull
#define POWER(v) ((int)((v) >> 52 & 0x7FF))

static double as_double(u64 v)
{
    Double a;

    a.v = v;
    return a.d;
}

static u64 bits_of(double d)
{
    Double a;

    a.d = d;
    return a.v;
}

/* m has its first bit at 62, and 10 bits more than there is room for */
static double pack(u64 sign, int power, u64 m)
{
    if (!m || power <= 0) {
        return as_double(sign);
    }
    m += 0x200 - ((m & 0x7FF) == 0x200); /* a tie goes to the even one */
    if (m >> 63) {
        m >>= 1;
        power++;
    }
    if (power >= 0x7FF) {
        return as_double(sign | INF);
    }
    return as_double(sign | (u64)(u32)power << 52 | (m >> 10 & (ONE - 1)));
}

static u64 number(u64 v) { return POWER(v) ? ((v & (ONE - 1)) | ONE) << 10 : 0; }

ABI double F(dadd)(double x, double y)
{
    u64 a = bits_of(x), b = bits_of(y), m, n, sign;
    int p, by;

    if ((a & ~SIGN) < (b & ~SIGN)) {
        m = a;
        a = b;
        b = m;
    }
    p = POWER(a);
    if (p == 0x7FF) {
        return as_double((a & ~SIGN) > INF || ((b & ~SIGN) == INF && a != b) ? NONE : a);
    }
    if (!POWER(b)) {
        return as_double(p ? a : a & b & SIGN);
    }
    m = number(a);
    n = number(b);
    sign = a & SIGN;
    by = p - POWER(b);
    if (by > 60) {
        n = 1;
    } else if (by) {
        n = n >> by | ((n & ((1ull << by) - 1)) != 0);
    }
    if ((a ^ b) & SIGN) {
        m -= n;
        if (!m) {
            return 0.0;
        }
        while (!(m >> 62)) {
            m <<= 1;
            p--;
        }
    } else {
        m += n;
        if (m >> 63) {
            m = m >> 1 | (m & 1);
            p++;
        }
    }
    return pack(sign, p, m);
}

ABI double F(dsub)(double x, double y) { return F(dadd)(x, as_double(bits_of(y) ^ SIGN)); }
ABI double F(drsub)(double x, double y) { return F(dadd)(y, as_double(bits_of(x) ^ SIGN)); }

ABI double F(dmul)(double x, double y)
{
    u64 a = bits_of(x), b = bits_of(y), sign = (a ^ b) & SIGN, m, n, mid, hi, lo;
    int p = POWER(a) + POWER(b) - 1023;

    a &= ~SIGN;
    b &= ~SIGN;
    if (a >= INF || b >= INF) {
        return as_double(a > INF || b > INF || !POWER(a) || !POWER(b) ? NONE : sign | INF);
    }
    m = number(a) << 1;
    n = number(b) << 1;
    if (!m || !n) {
        return as_double(sign);
    }
    /* 64 x 64 bits, of which the upper 64 count; 32 and 32 are one instruction */
    lo = (u64)(u32)m * (u32)n;
    mid = (m >> 32) * (u32)n + (lo >> 32);
    hi = (m >> 32) * (n >> 32) + (mid >> 32);
    mid = (u64)(u32)m * (n >> 32) + (u32)mid;
    hi += mid >> 32;
    hi |= ((u32)lo | (u32)mid) != 0;
    if (hi >> 63) {
        hi = hi >> 1 | (hi & 1);
        p++;
    }
    return pack(sign, p, hi);
}

ABI double F(ddiv)(double x, double y)
{
    u64 a = bits_of(x), b = bits_of(y), sign = (a ^ b) & SIGN, m, n, q = 0;
    int p = POWER(a) - POWER(b) + 1023, i;

    a &= ~SIGN;
    b &= ~SIGN;
    if (a > INF || b > INF || (a == INF && b == INF) || (!POWER(a) && !POWER(b))) {
        return as_double(NONE);
    }
    if (a == INF || !POWER(b)) {
        return as_double(sign | INF);
    }
    if (b == INF || !POWER(a)) {
        return as_double(sign);
    }
    m = number(a);
    n = number(b);
    if (m < n) {
        m <<= 1;
        p--;
    }
    for (i = 0; i < 63; i++) {
        q <<= 1;
        if (m >= n) {
            m -= n;
            q |= 1;
        }
        m <<= 1;
    }
    return pack(sign, p, q | (m != 0));
}

/* -1, 0, 1, or 2 if one is no number */
static int compare(double x, double y)
{
    u64 a = bits_of(x), b = bits_of(y);

    if ((a & ~SIGN) > INF || (b & ~SIGN) > INF) {
        return 2;
    }
    a = POWER(a) ? a : 0;
    b = POWER(b) ? b : 0;
    if (a == b) {
        return 0;
    }
    if ((a ^ b) & SIGN) {
        return a & SIGN ? -1 : 1;
    }
    return (a < b) == !(a & SIGN) ? -1 : 1;
}

ABI int F(dcmpeq)(double a, double b) { return compare(a, b) == 0; }
ABI int F(dcmplt)(double a, double b) { return compare(a, b) == -1; }
ABI int F(dcmple)(double a, double b) { return compare(a, b) <= 0; }
ABI int F(dcmpge)(double a, double b) { return (compare(a, b) & ~1) == 0; }
ABI int F(dcmpgt)(double a, double b) { return compare(a, b) == 1; }
ABI int F(dcmpun)(double a, double b) { return compare(a, b) == 2; }

ABI double F(ul2d)(u64 v)
{
    int p = 1023 + 62;

    if (!v) {
        return 0.0;
    }
    if (v >> 63) {
        v = v >> 1 | (v & 1);
        p++;
    }
    while (!(v >> 62)) {
        v <<= 1;
        p--;
    }
    return pack(0, p, v);
}

ABI double F(l2d)(s64 v)
{
    double d = F(ul2d)(v < 0 ? 0 - (u64)v : (u64)v);

    return v < 0 ? as_double(bits_of(d) | SIGN) : d;
}

ABI double F(ui2d)(u32 v) { return F(ul2d)(v); }
ABI double F(i2d)(int v) { return F(l2d)(v); }

ABI u64 F(d2ulz)(double d)
{
    u64 v = bits_of(d);
    int p = POWER(v) - 1023;

    if (v & SIGN || p < 0) {
        return 0;
    }
    if (p > 63) {
        return ~0ull;
    }
    v = (v & (ONE - 1)) | ONE;
    return p > 52 ? v << (p - 52) : v >> (52 - p);
}

ABI s64 F(d2lz)(double d)
{
    u64 v = bits_of(d), m = F(d2ulz)(as_double(v & ~SIGN));

    if (m >> 63) {
        return v & SIGN ? (s64)SIGN : (s64)~SIGN;
    }
    return v & SIGN ? -(s64)m : (s64)m;
}

ABI u32 F(d2uiz)(double d)
{
    u64 v = F(d2ulz)(d);

    return v >> 32 ? ~0u : (u32)v;
}

ABI int F(d2iz)(double d)
{
    s64 v = F(d2lz)(d);

    return v > 0x7FFFFFFF ? 0x7FFFFFFF : v < -0x7FFFFFFF - 1 ? -0x7FFFFFFF - 1
                                                             : (int)v;
}

ABI float F(d2f)(double d)
{
    u64 v = bits_of(d), m = v & (ONE - 1);
    int p = POWER(v) - 1023 + 127;
    u32 sign = (u32)(v >> 32) & 0x80000000u, r;
    Single s;

    if (POWER(v) == 0x7FF) {
        s.v = sign | 0x7F800000u | (m ? 0x400000u : 0);
    } else if (p <= 0) {
        s.v = sign;
    } else {
        r = (u32)(m >> 29);
        m &= 0x1FFFFFFF;
        r += m > 0x10000000 || (m == 0x10000000 && r & 1); /* may go over into the exponent */
        r += (u32)p << 23;
        s.v = sign | (p >= 0xFF || r > 0x7F800000u ? 0x7F800000u : r);
    }
    return s.f;
}

ABI double F(f2d)(float f)
{
    Single s;
    u64 sign, m;
    u32 p;

    s.f = f;
    sign = (u64)(s.v >> 31) << 63;
    p = s.v >> 23 & 0xFF;
    m = (u64)(s.v & 0x7FFFFF) << 29;
    return as_double(p == 0xFF ? sign | INF | m : p ? sign | (u64)(p - 127 + 1023) << 52 | m
                                                    : sign);
}

/* float, by way of double. That has room for more than twice the digits, so what is
 * rounded there and then again is the same as rounded once. Only a number of 64 bits has
 * to lose some before: whether there was anything is enough to know. */
ABI float F(i2f)(int v) { return F(d2f)(F(i2d)(v)); }
ABI float F(ui2f)(u32 v) { return F(d2f)(F(ui2d)(v)); }

ABI float F(l2f)(s64 v)
{
    u64 m = v < 0 ? 0 - (u64)v : (u64)v;
    double d;

    if (m >> 53) {
        m = (m & ~0x7FFull) | (u64)((m & 0x7FF) != 0) << 11;
    }
    d = F(ul2d)(m);
    return F(d2f)(v < 0 ? as_double(bits_of(d) | SIGN) : d);
}

ABI float F(fadd)(float a, float b) { return F(d2f)(F(dadd)(F(f2d)(a), F(f2d)(b))); }
ABI float F(fsub)(float a, float b) { return F(d2f)(F(dsub)(F(f2d)(a), F(f2d)(b))); }
ABI float F(fmul)(float a, float b) { return F(d2f)(F(dmul)(F(f2d)(a), F(f2d)(b))); }
ABI float F(fdiv)(float a, float b) { return F(d2f)(F(ddiv)(F(f2d)(a), F(f2d)(b))); }
ABI int F(fcmpeq)(float a, float b) { return compare(F(f2d)(a), F(f2d)(b)) == 0; }
ABI int F(fcmplt)(float a, float b) { return compare(F(f2d)(a), F(f2d)(b)) == -1; }
ABI int F(fcmple)(float a, float b) { return compare(F(f2d)(a), F(f2d)(b)) <= 0; }
ABI int F(fcmpge)(float a, float b) { return (compare(F(f2d)(a), F(f2d)(b)) & ~1) == 0; }
ABI int F(fcmpgt)(float a, float b) { return compare(F(f2d)(a), F(f2d)(b)) == 1; }
ABI int F(fcmpun)(float a, float b) { return compare(F(f2d)(a), F(f2d)(b)) == 2; }
ABI int F(f2iz)(float f) { return F(d2iz)(F(f2d)(f)); }
ABI s64 F(f2lz)(float f) { return F(d2lz)(F(f2d)(f)); }
