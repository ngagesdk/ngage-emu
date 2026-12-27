#include "gdbstub.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char TARGET_XML[] =
    "<?xml version=\"1.0\"?>\n<!DOCTYPE target SYSTEM \"gdb-target.dtd\">\n"
    "<target><architecture>arm</architecture><feature name=\"org.gnu.gdb.arm.core\">"
    "<reg name=\"r0\" bitsize=\"32\"/><reg name=\"r1\" bitsize=\"32\"/><reg name=\"r2\" bitsize=\"32\"/>"
    "<reg name=\"r3\" bitsize=\"32\"/><reg name=\"r4\" bitsize=\"32\"/><reg name=\"r5\" bitsize=\"32\"/>"
    "<reg name=\"r6\" bitsize=\"32\"/><reg name=\"r7\" bitsize=\"32\"/><reg name=\"r8\" bitsize=\"32\"/>"
    "<reg name=\"r9\" bitsize=\"32\"/><reg name=\"r10\" bitsize=\"32\"/><reg name=\"r11\" bitsize=\"32\"/>"
    "<reg name=\"r12\" bitsize=\"32\"/><reg name=\"sp\" bitsize=\"32\" type=\"data_ptr\"/>"
    "<reg name=\"lr\" bitsize=\"32\"/><reg name=\"pc\" bitsize=\"32\" type=\"code_ptr\"/>"
    "<reg name=\"cpsr\" bitsize=\"32\"/></feature></target>\n";

#define NREGS      17
#define SIGINT_    2
#define SIGTRAP_   5
#define SIGSEGV_   11
#define MAX_MEMREQ 0x1000u

static int hexval(int c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void put_raw(GdbStub *g, const char *s, size_t n)
{
    g->send(g->ctx, (const u8 *)s, n);
}

/* Sends one packet: $data#checksum. */
static void reply_n(GdbStub *g, const char *data, size_t n)
{
    char tail[4];
    unsigned sum = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        sum += (u8)data[i];
    }
    put_raw(g, "$", 1);
    put_raw(g, data, n);
    snprintf(tail, sizeof tail, "#%02x", sum & 0xFFu);
    put_raw(g, tail, 3);
}

static void reply(GdbStub *g, const char *s)
{
    reply_n(g, s, strlen(s));
}

static void hex_u32le(char *out, u32 v)
{
    static const char d[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 4; i++) {
        u8 b = (u8)(v >> (8 * i));
        out[2 * i] = d[b >> 4];
        out[2 * i + 1] = d[b & 15];
    }
}

static u32 le32_hex(const char *s, int *ok)
{
    u32 v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        int h = hexval(s[2 * i]), l = h < 0 ? -1 : hexval(s[2 * i + 1]);
        if (h < 0 || l < 0) {
            *ok = 0;
            return 0;
        }
        v |= (u32)(h * 16 + l) << (8 * i);
    }
    return v;
}

static u32 reg_get(const ArmCpu *c, int n)
{
    if (n == 15) {
        return c->next_pc; /* where the target resumes */
    }
    if (n == 16) {
        return c->cpsr;
    }
    return c->r[n];
}

static void reg_set(ArmCpu *c, int n, u32 v)
{
    if (n == 15) {
        c->next_pc = v & ~1u;
    } else if (n == 16) {
        arm_set_cpsr(c, v);
    } else {
        c->r[n] = v;
    }
}

static void stop_reply(GdbStub *g, int sig)
{
    char s[32];
    snprintf(s, sizeof s, "T%02xthread:1;", sig);
    reply(g, s);
}

/* Lets the target go; the next stop (gdb_stopped) or Ctrl-C ends it. */
static void resume(GdbStub *g, int step)
{
    ArmCpu *c = g->cpu;
    int i;
    if (!(c->cpsr & PSR_T)) {
        c->next_pc &= ~3u; /* the debugger may have written either register */
    }
    c->dbg_skip = 0;
    for (i = 0; i < c->nbp; i++) {
        if (c->bp[i] == c->next_pc) {
            c->dbg_skip = 1; /* the breakpoint it stopped at does not stop it again */
            c->dbg_skip_pc = c->next_pc;
        }
    }
    c->dbg_step = step ? 1 : 0;
    c->dbg_away = 0;
    g->stepping = step;
    g->running = 1;
}

/* "HEX,HEX": how many of the two numbers were there (0 to 2). */
static int hex_pair(const char *p, unsigned long *a, unsigned long *b)
{
    char *end;
    if (hexval((u8)p[0]) < 0) {
        return 0;
    }
    *a = strtoul(p, &end, 16);
    if (*end != ',' || hexval((u8)end[1]) < 0) {
        return 1;
    }
    *b = strtoul(end + 1, NULL, 16);
    return 2;
}

static void do_memread(GdbStub *g, const char *p)
{
    unsigned long addr = 0, len = 0;
    static char out[2 * MAX_MEMREQ + 1];
    static const char d[] = "0123456789abcdef";
    size_t n = 0;
    if (hex_pair(p, &addr, &len) != 2) {
        reply(g, "E01");
        return;
    }
    if (len > MAX_MEMREQ) {
        len = MAX_MEMREQ;
    }
    while (n < len) {
        u32 v;
        if (!arm_peek(g->cpu, (u32)(addr + n), 1, &v)) {
            break;
        }
        out[2 * n] = d[(v >> 4) & 15];
        out[2 * n + 1] = d[v & 15];
        n++;
    }
    if (len && !n) {
        reply(g, "E14");
    } else {
        reply_n(g, out, 2 * n);
    }
}

/* M (hex) and X (binary, already unescaped) */
static void do_memwrite(GdbStub *g, char *p, size_t plen, int binary)
{
    unsigned long addr = 0, len = 0, i;
    char *colon = memchr(p, ':', plen);
    if (!colon || hex_pair(p + 1, &addr, &len) != 2) {
        reply(g, "E01");
        return;
    }
    colon++;
    if (binary ? (size_t)(p + plen - colon) < len : (size_t)(p + plen - colon) / 2 < len) {
        reply(g, "E01");
        return;
    }
    for (i = 0; i < len; i++) {
        u32 v;
        if (binary) {
            v = (u8)colon[i];
        } else {
            int h = hexval(colon[2 * i]), l = hexval(colon[2 * i + 1]);
            if (h < 0 || l < 0) {
                reply(g, "E01");
                return;
            }
            v = (u32)(h * 16 + l);
        }
        if (!arm_poke(g->cpu, (u32)(addr + i), v, 1)) {
            reply(g, "E14");
            return;
        }
    }
    reply(g, "OK");
}

static void do_monitor(GdbStub *g, const char *p)
{
    static const char d[] = "0123456789abcdef";
    char cmd[64], text[160], out[400];
    size_t n = 0, i, t;
    while (n < sizeof cmd - 1 && hexval(p[0]) >= 0 && hexval(p[1]) >= 0) {
        cmd[n++] = (char)(hexval(p[0]) * 16 + hexval(p[1]));
        p += 2;
    }
    cmd[n] = 0;
    if (strcmp(cmd, "info") != 0) {
        reply(g, "");
        return;
    }
    snprintf(text, sizeof text, "pc %08X cpsr %08X cycle %llu, %d breakpoints\n", g->cpu->next_pc, g->cpu->cpsr,
             (unsigned long long)g->cpu->cycles, g->cpu->nbp);
    t = strlen(text);
    for (i = 0; i < t; i++) {
        out[2 * i] = d[((u8)text[i]) >> 4];
        out[2 * i + 1] = d[((u8)text[i]) & 15];
    }
    reply_n(g, out, 2 * t);
}

static void packet(GdbStub *g, char *p, size_t plen)
{
    ArmCpu *c = g->cpu;
    char out[2 * NREGS * 4 + 8];
    int i;

    if (!strncmp(p, "qSupported", 10)) {
        reply(g, "PacketSize=4000;qXfer:features:read+;QStartNoAckMode+;vContSupported+");
    } else if (!strcmp(p, "QStartNoAckMode")) {
        reply(g, "OK");
        g->noack = 1;
    } else if (!strncmp(p, "qXfer:features:read:target.xml:", 31)) {
        unsigned long off = 0, len = 0;
        size_t total = strlen(TARGET_XML);
        char *buf;
        (void)hex_pair(p + 31, &off, &len);
        if (off >= total) {
            reply(g, "l");
        } else {
            size_t n = total - off < len ? total - off : len;
            buf = (char *)malloc(n + 1);
            if (!buf) {
                reply(g, "E01");
                return;
            }
            buf[0] = n < total - off ? 'm' : 'l';
            memcpy(buf + 1, TARGET_XML + off, n);
            reply_n(g, buf, n + 1);
            free(buf);
        }
    } else if (!strcmp(p, "qAttached")) {
        reply(g, "1");
    } else if (!strcmp(p, "qOffsets")) {
        snprintf(out, sizeof out, "Text=%x;Data=%x;Bss=%x", (unsigned)g->text_offset,
                 (unsigned)g->data_offset, (unsigned)g->data_offset);
        reply(g, out);
    } else if (!strcmp(p, "?")) {
        stop_reply(g, SIGTRAP_);
    } else if (!strcmp(p, "qfThreadInfo")) {
        reply(g, "m1");
    } else if (!strcmp(p, "qsThreadInfo")) {
        reply(g, "l");
    } else if (!strcmp(p, "qC")) {
        reply(g, "QC1");
    } else if (p[0] == 'H' || p[0] == 'T' || !strcmp(p, "qSymbol::")) {
        reply(g, "OK");
    } else if (!strcmp(p, "g")) {
        for (i = 0; i < NREGS; i++) {
            hex_u32le(out + 8 * i, reg_get(c, i));
        }
        reply_n(g, out, 8 * NREGS);
    } else if (p[0] == 'G') {
        int ok = 1;
        u32 v[NREGS];
        if (plen < 1 + 8 * NREGS) {
            reply(g, "E01");
            return;
        }
        for (i = 0; i < NREGS; i++) {
            v[i] = le32_hex(p + 1 + 8 * i, &ok);
        }
        if (!ok) {
            reply(g, "E01");
            return;
        }
        for (i = 0; i < NREGS; i++) {
            reg_set(c, i, v[i]);
        }
        reply(g, "OK");
    } else if (p[0] == 'p') {
        unsigned long n = strtoul(p + 1, NULL, 16);
        if (n >= NREGS) {
            reply(g, "E01");
            return;
        }
        hex_u32le(out, reg_get(c, (int)n));
        reply_n(g, out, 8);
    } else if (p[0] == 'P') {
        unsigned long n = strtoul(p + 1, NULL, 16);
        char *eq = strchr(p, '=');
        int ok = 1;
        u32 v = eq ? le32_hex(eq + 1, &ok) : 0;
        if (n >= NREGS || !eq || !ok) {
            reply(g, "E01");
            return;
        }
        reg_set(c, (int)n, v);
        reply(g, "OK");
    } else if (p[0] == 'm') {
        do_memread(g, p + 1);
    } else if (p[0] == 'M' || p[0] == 'X') {
        do_memwrite(g, p, plen, p[0] == 'X');
    } else if ((p[0] == 'Z' || p[0] == 'z') && (p[1] == '0' || p[1] == '1') && p[2] == ',') {
        unsigned long addr = 0, kind = 4;
        (void)hex_pair(p + 3, &addr, &kind);
        if (p[0] == 'Z') {
            reply(g, arm_bp_add(c, (u32)addr & ~1u) ? "OK" : "E01");
        } else {
            arm_bp_remove(c, (u32)addr & ~1u);
            reply(g, "OK");
        }
    } else if (!strcmp(p, "vCont?")) {
        reply(g, "vCont;c;C;s;S");
    } else if (!strncmp(p, "vCont;", 6)) {
        resume(g, p[6] == 's' || p[6] == 'S');
    } else if (p[0] == 'c' || p[0] == 'C') {
        resume(g, 0);
    } else if (p[0] == 's' || p[0] == 'S') {
        resume(g, 1);
    } else if (!strncmp(p, "vKill", 5) || !strcmp(p, "k")) {
        if (p[0] == 'v') {
            reply(g, "OK");
        }
        gdb_detach(g);
    } else if (p[0] == 'D') {
        reply(g, "OK");
        gdb_detach(g);
    } else if (!strncmp(p, "qRcmd,", 6)) {
        do_monitor(g, p + 6);
    } else {
        reply(g, ""); /* not supported */
    }
}

void gdb_init(GdbStub *g, ArmCpu *cpu, GdbSend send, void *ctx)
{
    memset(g, 0, sizeof *g);
    g->cpu = cpu;
    g->send = send;
    g->ctx = ctx;
}

void gdb_attach(GdbStub *g)
{
    g->in_len = 0;
    g->in_state = 0;
    g->noack = 0;
    g->attached = 1;
    g->running = 0;
    g->stepping = 0;
    g->cpu->dbg_step = 0;
}

void gdb_detach(GdbStub *g)
{
    ArmCpu *c = g->cpu;
    while (c->nbp) {
        arm_bp_remove(c, c->bp[0]);
    }
    c->dbg_step = 0;
    c->dbg_skip = 0;
    c->dbg_app_context = 0;
    g->attached = 0;
    g->running = 1;
    g->stepping = 0;
}

void gdb_input(GdbStub *g, const u8 *data, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) {
        u8 b = data[i];
        switch (g->in_state) {
        case 0:
            if (b == '$') {
                g->in_state = 1;
                g->in_len = 0;
                g->in_sum = 0;
            } else if (b == 0x03 && g->running) { /* Ctrl-C */
                g->running = 0;
                g->cpu->dbg_step = 0;
                g->stepping = 0;
                stop_reply(g, SIGINT_);
            }
            break;
        case 1:
            if (b == '#') {
                g->in[g->in_len] = 0;
                g->in_state = 2;
            } else {
                g->in_sum += b;
                if (g->in_len + 1 < sizeof g->in) {
                    g->in[g->in_len++] = b;
                }
            }
            break;
        case 2: /* first checksum digit */
            g->in_hi = hexval(b);
            g->in_state = 3;
            break;
        case 3:
        {
            int lo = hexval(b);
            g->in_state = 0;
            {
                if (g->in_hi < 0 || lo < 0 || (unsigned)(g->in_hi * 16 + lo) != (unsigned)(g->in_sum & 0xFF)) {
                    if (!g->noack) {
                        put_raw(g, "-", 1);
                    }
                } else {
                    char *p = (char *)g->in;
                    size_t n = g->in_len, k, w = 0;
                    if (!g->noack) {
                        put_raw(g, "+", 1);
                    }
                    /* unescape: } x -> x ^ 0x20 */
                    for (k = 0; k < n; k++) {
                        if (p[k] == '}' && k + 1 < n) {
                            p[w++] = (char)(p[k + 1] ^ 0x20);
                            k++;
                        } else {
                            p[w++] = p[k];
                        }
                    }
                    p[w] = 0;
                    packet(g, p, w);
                }
            }
            break;
        }
        default:
            g->in_state = 0;
            break;
        }
    }
}

int gdb_runnable(const GdbStub *g)
{
    return g->running;
}

int gdb_stopped(GdbStub *g, ArmStop s)
{
    if (!g->attached || !g->running) {
        return 0;
    }
    g->running = 0;
    g->cpu->dbg_step = 0;
    g->stepping = 0;
    stop_reply(g, s == ARM_STOP_BREAK ? SIGTRAP_ : SIGSEGV_);
    return 1;
}
