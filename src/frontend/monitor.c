#include "monitor.h"

#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The UEM's ADC and the sensor's registers are this wide. */
#define ZOCUS_MAX 0xFFFFu

void ng_mon_init(NgMonitor *mon, NgMachine *m, NgMonSend send, void *ctx)
{
    memset(mon, 0, sizeof *mon);
    mon->m = m;
    mon->send = send;
    mon->ctx = ctx;
    m->asic.pn_log = &mon->pn;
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
    ng_task_times_stop(&mon->times, &mon->m->cpu);
}

NG_PRINTF(2, 3)
static void reply(NgMonitor *mon, const char *fmt, ...)
{
    char buf[2048];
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
    reply(mon, "ok status state=%s cycles=%llu hz=%lu ticks=%llu model=%s",
          mon->stopped    ? "stopped"
          : mon->debugger ? "debugger"
          : mon->paused   ? "paused"
                          : "running",
          (unsigned long long)m->cpu.cycles, (unsigned long)m->asic.cpu_hz, (unsigned long long)m->asic.clock32k,
          m->model->type);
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

static void reply_battery(NgMonitor *mon)
{
    const NgBattery *b = &mon->m->battery;
    reply(mon, "ok battery on=%d charge=%.3f capacity=%.0f load=%.0f auto=%d speed=%d open=%.0f mv=%.0f charger=%d volts=%.2f limit=%.0f charging=%.0f", b->on,
          b->charge * 100.0, b->capacity_mah, b->load_ma, b->load_auto, b->speed, b->open_mv, b->mv,
          b->charger, b->charger_mv / 1000.0, b->charger_ma, b->charging_ma);
}

static void cmd_battery(NgMonitor *mon, const char *arg)
{
    char err[128];
    if (ng_battery_set(&mon->m->battery, &mon->m->asic.sense, arg, err, (int)sizeof err)) {
        reply_battery(mon);
    } else {
        reply(mon, "err %s", err);
    }
}

/* The faults in force and those still to come. */
static void reply_faults(NgMonitor *mon)
{
    const NgFaults *l = &mon->m->faults;
    char text[NG_FAULT_MAX * (NG_FAULT_TEXT + 26) + 1];
    int i, n = 0;
    text[0] = 0;
    for (i = 0; i < l->n; i++) {
        n += snprintf(text + n, sizeof text - (size_t)n, "%s", i ? "|" : " ");
        if (l->f[i].waiting) {
            n += snprintf(text + n, sizeof text - (size_t)n, "at %llu ", (unsigned long long)l->f[i].at);
        }
        n += snprintf(text + n, sizeof text - (size_t)n, "%s", l->f[i].text);
    }
    reply(mon, "ok faults used=%d bits=%llu n=%d%s", l->used, (unsigned long long)mon->m->cpu.fault.hits, l->n, text);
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
    u8 *p = ng_bus_direct_write(bus, addr, &avail, &r);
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

/* "fault clear", "fault remove N" or "fault" and what fault.h takes. */
static void cmd_fault(NgMonitor *mon, const char *arg)
{
    char err[128];
    u32 i;
    if (!strcmp(arg, "clear")) {
        ng_fault_clear(mon->m);
    } else if (!strncmp(arg, "remove ", 7)) {
        if (!number(arg + 7, 10, NG_FAULT_MAX, &i) || !ng_fault_remove(mon->m, (int)i)) {
            reply(mon, "err there is no such fault");
            return;
        }
    } else if (!ng_fault_add(mon->m, arg, err, (int)sizeof err)) {
        reply(mon, "err %s", err);
        return;
    }
    reply_faults(mon);
}

static int put_hex(char *out, const u8 *data, u32 n)
{
    static const char digit[] = "0123456789ABCDEF";
    u32 i;
    for (i = 0; i < n; i++) {
        *out++ = digit[data[i] >> 4];
        *out++ = digit[data[i] & 15u];
    }
    return (int)(2u * n);
}

static void cmd_msgs(NgMonitor *mon, u32 from)
{
    char list[NG_MON_LINE - 64u];
    const NgPnLog *l = &mon->pn;
    u32 first = ng_pnlog_first(l), i;
    int n = 0;
    if (from > l->next) {
        from = l->next; /* a number of an earlier run */
    }
    if (from < first) {
        from = first;
    }
    for (i = from; i < l->next; i++) {
        const NgPnMsg *p = ng_pnlog_get(l, i);
        if (n + 48 + 2 * (int)p->n >= (int)sizeof list) {
            break;
        }
        n += snprintf(list + n, sizeof list - (size_t)n, " %llu,%llu,%u,", (unsigned long long)p->cycle,
                      (unsigned long long)p->ticks, (unsigned)p->way);
        n += put_hex(list + n, p->data, p->n);
    }
    {
        char head[64];
        int k = snprintf(head, sizeof head, "ok msgs first=%lu next=%lu", (unsigned long)from, (unsigned long)i);
        list[n++] = '\n';
        mon->send(mon->ctx, head, (size_t)k);
        mon->send(mon->ctx, list, (size_t)n);
    }
}

static void cmd_msg(NgMonitor *mon, const char *hex)
{
    u8 data[NG_PN_BYTES];
    char err[128];
    size_t digits = hex ? strlen(hex) : 0, i;
    if (!digits || digits % 2 || digits > 2u * sizeof data || strspn(hex, "0123456789ABCDEFabcdef") != digits) {
        reply(mon, "err give a message of up to %u bytes in hex", NG_PN_BYTES);
        return;
    }
    for (i = 0; i < digits / 2; i++) {
        data[i] = (u8)(hex_digit(hex[2 * i]) << 4 | hex_digit(hex[2 * i + 1]));
    }
    if (ng_asic_dsp_inject(&mon->m->asic, data, (u32)(digits / 2), err, (int)sizeof err)) {
        reply(mon, "ok msg");
    } else {
        reply(mon, "err %s", err);
    }
}

static void reply_points(NgMonitor *mon)
{
    char text[NG_TESTPOINTS * 28 + 1];
    int i, n = 0;
    for (i = 0; i < NG_TESTPOINTS; i++) {
        u64 v;
        n += snprintf(text + n, sizeof text - (size_t)n, " %u=", (unsigned)ng_testpoint(i)->j);
        if (ng_testpoint_read(mon->m, i, &v)) {
            n += snprintf(text + n, sizeof text - (size_t)n, "%llu", (unsigned long long)v);
        } else {
            n += snprintf(text + n, sizeof text - (size_t)n, "-");
        }
    }
    reply(mon, "ok points ticks=%llu%s", (unsigned long long)mon->m->asic.clock32k, text);
}

static void reply_tasks(NgMonitor *mon)
{
    static NgTasks tasks; /* one monitor at a time, on one thread */
    char text[NG_MON_LINE - 64u], one[160], *p;
    size_t n;
    int i, len, count;
    ng_task_times_start(&mon->times, &mon->m->cpu);
    count = ng_tasks_read(&mon->m->cpu, &tasks, &mon->times);
    n = (size_t)snprintf(text, sizeof text, "ok tasks more=0 cycles=%llu shared=%lu%s", (unsigned long long)tasks.cycles,
                         (unsigned long)tasks.shared, tasks.os == NG_TASKS_LINUX ? " os=linux" : "");
    for (i = 0; i < count; i++) {
        const NgTask *t = &tasks.task[i];
        if (t->state == NG_TASK_PROCESS) {
            len = snprintf(one, sizeof one, "%cp,%lu,%ld,%s", i ? '|' : ' ', (unsigned long)t->id, (long)t->bytes, t->name);
        } else {
            len = snprintf(one, sizeof one, "%ct,%lu,%d,%d,%ld,%ld,%llu,%d,%s", i ? '|' : ' ', (unsigned long)t->id, t->state,
                           t->priority, (long)t->stack, (long)t->heap, (unsigned long long)t->cycles, t->current, t->name);
        }
        if (n + (size_t)len >= sizeof text) {
            break;
        }
        for (p = one + 1; (p = strchr(p, '|')) != NULL;) {
            *p = '?';
        }
        memcpy(text + n, one, (size_t)len);
        n += (size_t)len;
    }
    if (i < count || count == NG_TASKS_MAX) {
        text[sizeof "ok tasks more=" - 1u] = '1';
    }
    text[n++] = '\n';
    mon->send(mon->ctx, text, n);
}

static void cmd_level(NgMonitor *mon, const char *dbm)
{
    NgCell *c = &mon->m->asic.cell;
    u32 v;
    if (dbm) {
        if (dbm[0] != '-' || !number(dbm + 1, 10, -NG_CELL_LEVEL_MIN, &v) || (int)v < -NG_CELL_LEVEL_MAX) {
            reply(mon, "err give a level in dBm, %d to %d", NG_CELL_LEVEL_MIN, NG_CELL_LEVEL_MAX);
            return;
        }
        c->level = (s8) - (int)v;
    }
    reply(mon, "ok level %d", ng_cell_level(c));
}

/* call: the state; call from [NUMBER]: rings the phone; call end */
static void cmd_call(NgMonitor *mon, const char *what, const char *number)
{
    static const char *const states[] = { "none", "paging", "setup", "ringing", "active", "ending" };
    NgCell *c = &mon->m->asic.cell;
    if (what && !strcmp(what, "from")) {
        if (!ng_cell_call(c, number ? number : "")) {
            reply(mon, "err no call: a wrong number, a call is on, or the phone is not registered");
            return;
        }
    } else if (what && !strcmp(what, "end") && !number) {
        if (!ng_cell_hang_up(c)) {
            reply(mon, "err no call");
            return;
        }
    } else if (what) {
        reply(mon, "err call, call from [NUMBER] or call end");
        return;
    }
    reply(mon, "ok call state=%s way=%s number=%s", states[c->call],
          c->call == NG_CALL_NONE ? "-" : c->call_in ? "in"
                                                     : "out",
          c->call == NG_CALL_NONE ? "" : c->call_number);
}

/* The computer's local time; 0 if it has none. */
static int local_time(struct tm *t)
{
    const time_t now = time(NULL);
#ifdef _MSC_VER
    return !localtime_s(t, &now);
#else
    const struct tm *it = localtime(&now);
    if (it) {
        *t = *it;
    }
    return it != NULL;
#endif
}

/* sms: the state; sms NUMBER TEXT: a text message for the phone */
static void cmd_sms(NgMonitor *mon, char *rest)
{
    static const char *const states[] = { "none", "paging", "sending", "done", "failed" };
    NgCell *c = &mon->m->asic.cell;
    char *p;
    size_t n = strcspn(rest, " ");
    if (rest[n]) {
        struct tm t;
        int v[6], i;
        u8 stamp[7] = { 0 }; /* year to second, digits swapped, no time zone */
        rest[n] = 0;
        if (local_time(&t)) {
            v[0] = t.tm_year % 100;
            v[1] = t.tm_mon + 1;
            v[2] = t.tm_mday;
            v[3] = t.tm_hour;
            v[4] = t.tm_min;
            v[5] = t.tm_sec;
            for (i = 0; i < 6; i++) {
                stamp[i] = (u8)(v[i] % 10 << 4 | v[i] / 10);
            }
        }
        if (!ng_cell_sms(c, rest, rest + n + 1, stamp)) {
            reply(mon, "err no message: a wrong number or character, too long, one is on its way, or the phone is not registered");
            return;
        }
    } else if (n) {
        reply(mon, "err sms or sms NUMBER TEXT");
        return;
    }
    for (p = c->sms_text; *p; p++) { /* a reply is one line */
        if (*p == '\n') {
            *p = ' ';
        }
    }
    reply(mon, "ok sms state=%s got=%lu number=%s text=%s", states[c->sms], (unsigned long)c->sms_got, c->sms_number,
          c->sms_text);
}

static void command(NgMonitor *mon, char *line)
{
    NgSense *s = &mon->m->asic.sense;
    char *word[5] = { NULL, NULL, NULL, NULL, NULL };
    int n = 0;
    u32 a, b;
    char *p = line;
    if (!strncmp(line, "fault ", 6)) {
        cmd_fault(mon, line + 6);
        return;
    }
    if (!strcmp(line, "sms") || !strncmp(line, "sms ", 4)) {
        cmd_sms(mon, line + (line[3] ? 4 : 3));
        return;
    }
    if (!strncmp(line, "battery ", 8)) {
        cmd_battery(mon, line + 8);
        return;
    }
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
    } else if (!strcmp(word[0], "faults") && n == 1) {
        reply_faults(mon);
    } else if (!strcmp(word[0], "battery") && n == 1) {
        reply_battery(mon);
    } else if (!strcmp(word[0], "msgs")) {
        if (n != 2 || !number(word[1], 10, 0xFFFFFFFFul, &a)) {
            reply(mon, "err give the number of the first message");
            return;
        }
        cmd_msgs(mon, a);
    } else if (!strcmp(word[0], "msg") && n == 2) {
        cmd_msg(mon, word[1]);
    } else if (!strcmp(word[0], "call") && n <= 3) {
        cmd_call(mon, word[1], word[2]);
    } else if (!strcmp(word[0], "level") && n <= 2) {
        cmd_level(mon, word[1]);
    } else if (!strcmp(word[0], "points") && n == 1) {
        reply_points(mon);
    } else if (!strcmp(word[0], "tasks") && n == 1) {
        reply_tasks(mon);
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
        ng_asic_sense_defaults(&d, mon->m->model);
        if (mon->m->battery.on) { /* its readings are not to be set */
            d.adc[NG_ADC_VBAT] = s->adc[NG_ADC_VBAT];
            d.adc[NG_ADC_VCHAR] = s->adc[NG_ADC_VCHAR];
            d.adc[NG_ADC_ICHAR] = s->adc[NG_ADC_ICHAR];
            d.zocus_ref = s->zocus_ref;
            d.zocus_sample = s->zocus_sample;
        }
        memcpy(s->adc, d.adc, sizeof s->adc); /* the counts go on */
        s->zocus_ref = d.zocus_ref;
        s->zocus_sample = d.zocus_sample;
        reply_sense(mon);
    } else if (!strcmp(word[0], "adc")) {
        if (n != 3 || !number(word[1], 10, NG_ADC_CHANNELS - 1u, &a) || !number(word[2], 10, NG_ADC_MAX, &b)) {
            reply(mon, "err give a channel, 0-%u, and a reading, 0-%u", NG_ADC_CHANNELS - 1u, NG_ADC_MAX);
            return;
        }
        if (mon->m->battery.on && ng_battery_channel((unsigned)a)) {
            reply(mon, "err the battery model sets this reading");
            return;
        }
        s->adc[a] = (u16)b;
        reply_sense(mon);
    } else if (!strcmp(word[0], "zocus")) {
        if (n != 3 || !number(word[1], 10, ZOCUS_MAX, &a) || !number(word[2], 10, ZOCUS_MAX, &b)) {
            reply(mon, "err give the reference and the sample, 0-%u", ZOCUS_MAX);
            return;
        }
        if (mon->m->battery.on) {
            reply(mon, "err the battery model sets the current");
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
