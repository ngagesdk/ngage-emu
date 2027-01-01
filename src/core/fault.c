#include "fault.h"
#include "log.h"
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    FAULT_CBUS,
    FAULT_FLASH_STUCK,
    FAULT_FLASH_LOCK,
    FAULT_FLASH_FAIL,
    FAULT_RAM_STUCK,
    FAULT_RAM_FLIP,
    FAULT_LOAD,
    FAULT_GLITCH,
    FAULT_SIM,
    FAULT_CARD,
    FAULT_KEY,
    FAULT_POWER
};

#define MAX_WORDS 8
#define RAM_PA    0x0A000000u
#define RAM_SIZE  0x01000000u

static const char *const key_names[NG_KEY_COUNT] = {
    "up", "down", "left", "right", "select", "lsoft", "rsoft", "send", "end", "menu", "c", "edit", "power",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "star", "hash",
    "radio", "music"
};

const char *ng_fault_key_name(int key) { return key >= 0 && key < NG_KEY_COUNT ? key_names[key] : "?"; }

/* ---- the text ---- */

/* The place of s in list, or -1. */
static int which(const char *s, const char *const *list, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        if (!strcmp(s, list[i])) {
            return i;
        }
    }
    return -1;
}

static int number(const char *s, int base, u32 most, u32 *out)
{
    char *end;
    unsigned long v;
    size_t len = strlen(s);
    if (!len || len > 10 || strspn(s, "0123456789abcdefABCDEFxX") != len) {
        return 0;
    }
    v = strtoul(s, &end, base);
    if (*end || v > most) {
        return 0;
    }
    *out = (u32)v;
    return 1;
}

static int cycle(const char *s, u64 *out)
{
    u64 v = 0;
    if (!*s || strlen(s) > 18 || strspn(s, "0123456789") != strlen(s)) {
        return 0;
    }
    for (; *s; s++) {
        v = v * 10u + (u64)(*s - '0');
    }
    *out = v;
    return 1;
}

/* The largest chip of any model (model.c); ng_fault_add checks it against the
 * phone at hand. */
#define FLASH_PART_MAX 0x01000000u

static const char *parse_flash(NgFault *f, char *const *w, int n)
{
    if (!number(w[1], 10, NG_FLASH_CHIPS - 1u, &f->v[0]) || !number(w[3], 16, FLASH_PART_MAX - 1u, &f->v[1])) {
        return "flash: give the chip, 0-2, and an offset below 1000000";
    }
    if (n == 6 && !strcmp(w[2], "stuck")) {
        f->kind = FAULT_FLASH_STUCK;
        f->v[1] &= ~1u;
        if (number(w[4], 10, 15, &f->v[2]) && number(w[5], 10, 1, &f->v[3])) {
            return NULL;
        }
        return "flash stuck: give a bit, 0-15, and 0 or 1";
    }
    if (n == 4 && (!strcmp(w[2], "lock") || !strcmp(w[2], "fail"))) {
        f->kind = w[2][0] == 'l' ? FAULT_FLASH_LOCK : FAULT_FLASH_FAIL;
        return NULL;
    }
    return "flash: give stuck OFFSET BIT 0|1, lock OFFSET or fail OFFSET";
}

static const char *parse_ram(NgFault *f, char *const *w, int n)
{
    if (!number(w[2], 16, 0xFFFFFFFFu, &f->v[0]) || f->v[0] - RAM_PA >= RAM_SIZE || !number(w[3], 10, 7, &f->v[1])) {
        return "ram: give a physical address, A000000-AFFFFFF, and a bit, 0-7";
    }
    if (n == 5 && !strcmp(w[1], "stuck") && number(w[4], 10, 1, &f->v[2])) {
        f->kind = FAULT_RAM_STUCK;
        return NULL;
    }
    if (n == 4 && !strcmp(w[1], "flip")) {
        f->kind = FAULT_RAM_FLIP;
        return NULL;
    }
    return "ram: give stuck ADDRESS BIT 0|1 or flip ADDRESS BIT";
}

static const char *parse_glitch(NgFault *f, char *const *w, int n)
{
    static const char *const whats[] = { "skip", "load", "code" };
    int i = which(w[3], whats, 3);
    f->kind = FAULT_GLITCH;
    if (!number(w[1], 16, 0xFFFFFFFEu, &f->v[0]) || (f->v[0] & 1u) || !number(w[2], 10, 0x7FFFFFFFu, &f->v[1]) ||
        !f->v[1]) {
        return "glitch: give the instruction's address and which time it runs, from 1";
    }
    if (i < 0 || n != (i ? 5 : 4) || (i && !number(w[4], 10, 31, &f->v[3]))) {
        return "glitch: give skip, load BIT or code BIT";
    }
    f->v[2] = (u32)i + ARM_GLITCH_SKIP;
    return NULL;
}

/* What the n words w say, into f; NULL, or what is wrong with them. */
static const char *parse(NgFault *f, char *const *w, int n)
{
    static const char *const chips[] = { "uem", "zocus", "bt", "all" };
    static const char *const levels[] = { "low", "high" };
    static const char *const contacts[] = { "stuck", "dead" };
    static const char *const powers[] = { "cut", "cycle" };
    if (n == 3 && !strcmp(w[0], "cbus")) {
        int chip = which(w[1], chips, 4), level = which(w[2], levels, 2);
        f->kind = FAULT_CBUS;
        f->v[0] = (u32)chip;
        f->v[1] = (u32)level;
        return chip < 0 || level < 0 ? "cbus: give uem, zocus, bt or all, and low or high" : NULL;
    }
    if (n >= 4 && !strcmp(w[0], "flash")) {
        return parse_flash(f, w, n);
    }
    if (n >= 4 && !strcmp(w[0], "ram")) {
        return parse_ram(f, w, n);
    }
    if (n >= 4 && !strcmp(w[0], "glitch")) {
        return parse_glitch(f, w, n);
    }
    if (n == 3 && !strcmp(w[0], "load")) {
        f->kind = FAULT_LOAD;
        if (number(w[1], 10, 31, &f->v[0]) && number(w[2], 10, 1000000u, &f->v[1])) {
            return NULL;
        }
        return "load: give a bit, 0-31, and how often in a million";
    }
    if (n == 2 && !strcmp(w[1], "open") && (!strcmp(w[0], "sim") || !strcmp(w[0], "card"))) {
        f->kind = w[0][0] == 's' ? FAULT_SIM : FAULT_CARD;
        return NULL;
    }
    if (n == 3 && !strcmp(w[0], "key")) {
        int key = which(w[1], key_names, NG_KEY_COUNT), what = which(w[2], contacts, 2);
        f->kind = FAULT_KEY;
        f->v[0] = (u32)key;
        f->v[1] = (u32)what;
        return key < 0 || what < 0 ? "key: give a key, such as 5, select or lsoft, and stuck or dead" : NULL;
    }
    if (n == 2 && !strcmp(w[0], "power")) {
        int what = which(w[1], powers, 2);
        f->kind = FAULT_POWER;
        f->v[0] = (u32)what;
        return what < 0 ? "power: give cut or cycle" : NULL;
    }
    return "unknown fault, or words missing";
}

/* ---- the parts ---- */

/* Whether the phone has the chip and offset of a flash fault. */
static int has_flash(const NgMachine *m, const NgFault *f)
{
    return f->v[0] < (u32)m->model->chips && f->v[1] < m->model->chip[f->v[0]].size;
}

void ng_fault_apply(NgMachine *m)
{
    static const u8 device[] = { 1, 4, 5 }; /* UEM, Zocus, Bluetooth */
    const NgFaults *l = &m->faults;
    NgRegion *ram = NULL;
    u32 stuck = 0, dead = 0;
    int i, k, sim = 0, card = 0;
    for (i = 0; i < m->bus.count; i++) {
        if (m->bus.region[i].mem && m->bus.region[i].base == RAM_PA) {
            ram = &m->bus.region[i];
            ram->stuck.n = 0;
        }
    }
    for (i = 0; i < NG_FLASH_CHIPS; i++) {
        m->flash[i].stuck.n = 0;
        m->flash[i].bad_n = 0;
    }
    memset(m->asic.sbus_fault, 0, sizeof m->asic.sbus_fault);
    m->cpu.fault.load_rate = 0;
    for (i = 0; i < l->n; i++) {
        const NgFault *f = &l->f[i];
        if (f->waiting) {
            continue;
        }
        switch (f->kind) {
        case FAULT_CBUS:
            for (k = 0; k < 8; k++) {
                if (f->v[0] == 3u || device[f->v[0]] == k) {
                    m->asic.sbus_fault[k] = (u8)(f->v[1] + 1u);
                }
            }
            break;
        case FAULT_FLASH_STUCK:
            if (!has_flash(m, f)) {
                break;
            }
            ng_stuck_add(&m->flash[f->v[0]].stuck, f->v[1] + (f->v[2] >> 3), f->v[2] & 7u, (int)f->v[3]);
            break;
        case FAULT_FLASH_LOCK:
        case FAULT_FLASH_FAIL:
            if (!has_flash(m, f)) {
                break;
            }
            ng_flash_bad_sector(&m->flash[f->v[0]], f->v[1],
                                f->kind == FAULT_FLASH_LOCK ? NG_FLASH_LOCKED : NG_FLASH_FAILS);
            break;
        case FAULT_RAM_STUCK:
            if (ram) {
                ng_stuck_add(&ram->stuck, f->v[0] - RAM_PA, f->v[1], (int)f->v[2]);
            }
            break;
        case FAULT_LOAD:
            m->cpu.fault.load_mask = 1u << f->v[0];
            m->cpu.fault.load_rate = f->v[1];
            break;
        case FAULT_SIM:
            sim = 1;
            break;
        case FAULT_CARD:
            card = 1;
            break;
        case FAULT_KEY:
            if (f->v[1]) {
                dead |= NG_KEY_BIT(f->v[0]);
            } else {
                stuck |= NG_KEY_BIT(f->v[0]);
            }
            break;
        default:
            break;
        }
    }
    ng_asic_sim_contact(&m->asic, !sim);
    ng_mmc_contact(&m->asic.mmc, !card);
    m->keys_stuck = stuck;
    m->keys_dead = dead;
    if (m->asic.keys != ((m->keys | stuck) & ~dead)) {
        ng_asic_set_keys(&m->asic, (m->keys | stuck) & ~dead);
    }
    ng_bus_changed(&m->bus);
    m->bus.effects++;
}

/* ---- the list ---- */

static void drop(NgFaults *l, int i)
{
    memmove(&l->f[i], &l->f[i + 1], (size_t)(l->n - i - 1) * sizeof l->f[0]);
    l->n--;
}

/* Fault i happens now. Returns 1 if it is then over. */
static int start(NgMachine *m, int i)
{
    NgFault *f = &m->faults.f[i];
    f->waiting = 0;
    m->faults.used = 1;
    ng_log(NG_LOG_INFO, "fault: %s, at cycle %llu", f->text, (unsigned long long)m->cpu.cycles);
    switch (f->kind) {
    case FAULT_RAM_FLIP:
        if (m->sdram) {
            m->sdram[f->v[0] - RAM_PA] ^= (u8)(1u << f->v[1]);
        }
        return 1;
    case FAULT_GLITCH:
        m->cpu.fault.pc = f->v[0];
        m->cpu.fault.count = f->v[1];
        m->cpu.fault.what = (int)f->v[2];
        m->cpu.fault.mask = 1u << f->v[3];
        return 0;
    case FAULT_POWER:
        ng_machine_power_cut(m, (int)f->v[0]);
        return 1;
    default:
        return 0;
    }
}

/* The fault spec describes; NULL, or what is wrong with it. */
static const char *read_spec(NgFault *f, const char *spec)
{
    char words[NG_FAULT_TEXT], *w[MAX_WORDS], *p;
    const char *wrong = NULL;
    size_t len = strlen(spec), used = 0;
    int n = 0, i, first = 0;
    memset(f, 0, sizeof *f);
    if (len >= sizeof words) {
        return "too long";
    }
    memcpy(words, spec, len + 1);
    for (p = words;;) {
        while (*p == ' ') {
            *p++ = 0;
        }
        if (!*p) {
            break;
        }
        if (n == MAX_WORDS) {
            wrong = "too many words";
            break;
        }
        w[n++] = p;
        p += strcspn(p, " ");
    }
    if (!wrong && n >= 2 && !strcmp(w[0], "at")) {
        first = 2;
        if (!cycle(w[1], &f->at)) {
            wrong = "at: give a CPU cycle";
        }
    }
    if (!wrong) {
        wrong = n > first ? parse(f, w + first, n - first) : "no fault given";
    }
    for (i = first; i < n && !wrong; i++) {
        used += (size_t)snprintf(f->text + used, sizeof f->text - used, "%s%s", i > first ? " " : "", w[i]);
    }
    f->waiting = 1;
    return wrong;
}

int ng_fault_check(const char *spec, char *err, int errlen)
{
    NgFault f;
    const char *wrong = read_spec(&f, spec);
    snprintf(err, (size_t)errlen, "%s", wrong ? wrong : "");
    return !wrong;
}

int ng_fault_add(NgMachine *m, const char *spec, char *err, int errlen)
{
    NgFaults *l = &m->faults;
    NgFault f;
    const char *wrong = read_spec(&f, spec);
    int i;
    if (!wrong && (f.kind == FAULT_FLASH_STUCK || f.kind == FAULT_FLASH_LOCK || f.kind == FAULT_FLASH_FAIL) &&
        !has_flash(m, &f)) {
        wrong = "flash: this phone has no such chip or offset";
    }
    if (!wrong && l->n == NG_FAULT_MAX) {
        wrong = "too many faults";
    }
    for (i = 0; !wrong && i < l->n; i++) {
        /* One underfed core, one glitch at a time. */
        if (l->f[i].kind == f.kind && f.kind == FAULT_LOAD) {
            wrong = "there is a load fault already: remove it first";
        } else if (l->f[i].kind == f.kind && f.kind == FAULT_GLITCH) {
            wrong = "there is a glitch already: remove it first";
        }
    }
    if (wrong) {
        snprintf(err, (size_t)errlen, "%s", wrong);
        return 0;
    }
    l->f[l->n++] = f;
    ng_fault_advance(m);
    return 1;
}

int ng_fault_remove(NgMachine *m, int i)
{
    if (i < 0 || i >= m->faults.n) {
        return 0;
    }
    if (m->faults.f[i].kind == FAULT_GLITCH) {
        m->cpu.fault.count = 0;
        m->cpu.fault.pc = ARM_NO_PC;
    }
    drop(&m->faults, i);
    ng_fault_apply(m);
    return 1;
}

void ng_fault_clear(NgMachine *m)
{
    while (ng_fault_remove(m, 0)) {
    }
}

u64 ng_fault_next(const NgMachine *m)
{
    u64 next = ~(u64)0;
    int i;
    for (i = 0; i < m->faults.n; i++) {
        if (m->faults.f[i].waiting && m->faults.f[i].at < next) {
            next = m->faults.f[i].at;
        }
    }
    return next;
}

void ng_fault_advance(NgMachine *m)
{
    NgFaults *l = &m->faults;
    int i, changed = 0;
    for (i = 0; i < l->n; i++) {
        const NgFault *f = &l->f[i];
        if (f->waiting && f->at <= m->cpu.cycles) {
            changed = 1;
            if (start(m, i)) {
                drop(l, i--);
            }
        } else if (f->kind == FAULT_GLITCH && !f->waiting && !m->cpu.fault.count) {
            drop(l, i--); /* it has happened */
        }
    }
    if (changed) {
        ng_fault_apply(m);
    }
}
