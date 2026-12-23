#include "monitor.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The UEM's ADC and the sensor's registers are this wide. */
#define ZOCUS_MAX 0xFFFFu

void ng_mon_init(NgMonitor *mon, NgMachine *m, NgMonSend send, void *ctx)
{
    memset(mon, 0, sizeof *mon);
    mon->m = m;
    mon->send = send;
    mon->ctx = ctx;
}

void ng_mon_attach(NgMonitor *mon)
{
    mon->len = 0;
    mon->greeted = 0;
    mon->refused = 0;
}

void ng_mon_detach(NgMonitor *mon)
{
    ng_mon_attach(mon);
    mon->paused = 0;
}

static void reply(NgMonitor *mon, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    if (n > (int)sizeof buf - 2) {
        n = (int)sizeof buf - 2;
    }
    buf[n++] = '\n';
    mon->send(mon->ctx, buf, (size_t)n);
}

static void reply_status(NgMonitor *mon)
{
    const NgMachine *m = mon->m;
    reply(mon, "ok status state=%s cycles=%llu hz=%lu ticks=%llu",
          mon->stopped    ? "stopped"
          : mon->debugger ? "debugger"
          : mon->paused   ? "paused"
                          : "running",
          (unsigned long long)m->cpu.cycles, (unsigned long)m->asic.cpu_hz, (unsigned long long)m->asic.clock32k);
}

/* The registers as the program sees them between two instructions: r15 is
 * the address of the next one. */
static void reply_regs(NgMonitor *mon)
{
    const ArmCpu *c = &mon->m->cpu;
    char text[18 * 9 + 1];
    int i, n = 0;
    for (i = 0; i < 18; i++) {
        u32 v = i < 15 ? c->r[i] : i == 15 ? c->next_pc
                               : i == 16   ? c->cpsr
                                           : c->spsr;
        n += snprintf(text + n, sizeof text - (size_t)n, " %08lX", (unsigned long)v);
    }
    reply(mon, "ok regs%s", text);
}

static void reply_sense(NgMonitor *mon)
{
    const NgSense *s = &mon->m->asic.sense;
    char adc[NG_ADC_CHANNELS * 6 + 1], reads[NG_ADC_CHANNELS * 11 + 1];
    unsigned i;
    int n = 0, k = 0;
    for (i = 0; i < NG_ADC_CHANNELS; i++) {
        n += snprintf(adc + n, sizeof adc - (size_t)n, "%s%u", i ? "," : "", (unsigned)s->adc[i]);
        k += snprintf(reads + k, sizeof reads - (size_t)k, "%s%lu", i ? "," : "", (unsigned long)s->adc_reads[i]);
    }
    reply(mon, "ok sense adc=%s reads=%s zocus=%u,%u,%lu", adc, reads, (unsigned)s->zocus_ref,
          (unsigned)s->zocus_sample, (unsigned long)s->zocus_reads);
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    return ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
}

/* A whole word as a number up to max. */
static int number(const char *s, int base, unsigned long max, u32 *out)
{
    char *end;
    unsigned long v;
    if (!s || hex_digit(*s) < 0) {
        return 0;
    }
    v = strtoul(s, &end, base);
    if (*end || end - s > 10 || v > max) {
        return 0;
    }
    *out = (u32)v;
    return 1;
}

/* "v" or "p": 1 or 0, -1 for anything else. */
static int address_space(const char *s)
{
    if (!s || (strcmp(s, "v") != 0 && strcmp(s, "p") != 0)) {
        return -1;
    }
    return s[0] == 'v';
}

static void cmd_mem(NgMonitor *mon, char **arg)
{
    static const char digit[] = "0123456789ABCDEF";
    char out[2u * NG_MON_MAX_MEM + 1u];
    int virt = address_space(arg[0]);
    u32 addr, len, i, v;
    if (virt < 0 || !number(arg[1], 16, 0xFFFFFFFFul, &addr) || !number(arg[2], 10, NG_MON_MAX_MEM, &len)) {
        reply(mon, "err give v or p, an address and a length up to %u", NG_MON_MAX_MEM);
        return;
    }
    for (i = 0; i < len; i++) {
        int ok = virt ? arm_peek(&mon->m->cpu, addr + i, 1, &v) : ng_bus_peek(&mon->m->bus, addr + i, 1, &v);
        out[2 * i] = ok ? digit[(v >> 4) & 15u] : '-';
        out[2 * i + 1] = ok ? digit[v & 15u] : '-';
    }
    out[2 * len] = '\n';
    {
        char head[24];
        int n = snprintf(head, sizeof head, "ok mem %08lX ", (unsigned long)addr);
        mon->send(mon->ctx, head, (size_t)n);
        mon->send(mon->ctx, out, 2u * len + 1u);
    }
}

/* A physical write goes to memory alone, as a DMA transfer's does: code
 * the I-cache already holds runs on as it was. */
static int poke_physical(NgBus *bus, u32 addr, u32 v)
{
    const NgRegion *r;
    u32 avail = 0;
    u8 *p = ng_bus_direct(bus, addr, 1, &avail, &r);
    if (!p || !avail) {
        return 0;
    }
    *p = (u8)v;
    return 1;
}

static void cmd_poke(NgMonitor *mon, char **arg)
{
    int virt = address_space(arg[0]);
    const char *hex = arg[2];
    size_t digits = hex ? strlen(hex) : 0, i;
    u32 addr;
    if (virt < 0 || !number(arg[1], 16, 0xFFFFFFFFul, &addr) || !digits || digits % 2 ||
        digits > 2u * NG_MON_MAX_MEM || strspn(hex, "0123456789ABCDEFabcdef") != digits) {
        reply(mon, "err give v or p, an address and up to %u bytes in hex", NG_MON_MAX_MEM);
        return;
    }
    for (i = 0; i < digits / 2; i++) {
        u32 v = (u32)(hex_digit(hex[2 * i]) << 4 | hex_digit(hex[2 * i + 1])), at = addr + (u32)i;
        if (!(virt ? arm_poke(&mon->m->cpu, at, v, 1) : poke_physical(&mon->m->bus, at, v))) {
            break;
        }
    }
    reply(mon, "ok poke %lu", (unsigned long)i);
}

static void command(NgMonitor *mon, char *line)
{
    NgSense *s = &mon->m->asic.sense;
    char *word[5] = { NULL, NULL, NULL, NULL, NULL };
    int n = 0;
    u32 a, b;
    char *p = line;
    while (*p) { /* one space or more between words */
        while (*p == ' ') {
            *p++ = 0;
        }
        if (!*p) {
            break;
        }
        if (n == 4) {
            reply(mon, "err too many words");
            return;
        }
        word[n++] = p;
        p += strcspn(p, " ");
    }
    if (!n) {
        reply(mon, "err empty line");
    } else if (!strcmp(word[0], "status") && n == 1) {
        reply_status(mon);
    } else if (!strcmp(word[0], "regs") && n == 1) {
        reply_regs(mon);
    } else if (!strcmp(word[0], "mem")) {
        cmd_mem(mon, word + 1);
    } else if (!strcmp(word[0], "poke")) {
        cmd_poke(mon, word + 1);
    } else if (!strcmp(word[0], "sense") && n == 1) {
        reply_sense(mon);
    } else if (!strcmp(word[0], "sense") && n == 2 && !strcmp(word[1], "default")) {
        NgSense d;
        ng_asic_sense_defaults(&d);
        memcpy(s->adc, d.adc, sizeof s->adc); /* the counts go on */
        s->zocus_ref = d.zocus_ref;
        s->zocus_sample = d.zocus_sample;
        reply_sense(mon);
    } else if (!strcmp(word[0], "adc")) {
        if (n != 3 || !number(word[1], 10, NG_ADC_CHANNELS - 1u, &a) || !number(word[2], 10, NG_ADC_MAX, &b)) {
            reply(mon, "err give a channel, 0-%u, and a reading, 0-%u", NG_ADC_CHANNELS - 1u, NG_ADC_MAX);
            return;
        }
        s->adc[a] = (u16)b;
        reply_sense(mon);
    } else if (!strcmp(word[0], "zocus")) {
        if (n != 3 || !number(word[1], 10, ZOCUS_MAX, &a) || !number(word[2], 10, ZOCUS_MAX, &b)) {
            reply(mon, "err give the reference and the sample, 0-%u", ZOCUS_MAX);
            return;
        }
        s->zocus_ref = (u16)a;
        s->zocus_sample = (u16)b;
        reply_sense(mon);
    } else if ((!strcmp(word[0], "pause") || !strcmp(word[0], "run")) && n == 1) {
        mon->paused = word[0][0] == 'p';
        reply_status(mon);
    } else if (!strcmp(word[0], "quit") && n == 1) {
        mon->quit = 1;
        reply(mon, "ok quit");
    } else {
        reply(mon, "err unknown command");
    }
}

void ng_mon_input(NgMonitor *mon, const char *data, size_t len)
{
    size_t i;
    for (i = 0; i < len && !mon->refused; i++) {
        char ch = data[i];
        if (ch != '\n') {
            if (mon->len + 1 >= sizeof mon->line) {
                mon->refused = 1;
            } else {
                mon->line[mon->len++] = ch;
            }
            continue;
        }
        if (mon->len && mon->line[mon->len - 1] == '\r') {
            mon->len--;
        }
        mon->line[mon->len] = 0;
        mon->len = 0;
        if (mon->greeted) {
            command(mon, mon->line);
        } else if (!strcmp(mon->line, NG_MON_GREETING)) {
            mon->greeted = 1;
            reply(mon, "ok ngage-emu");
        } else {
            mon->refused = 1;
        }
    }
}
