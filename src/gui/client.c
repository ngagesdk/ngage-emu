#include "client.h"
#include "monnet.h"
#include "msgname.h"

#include <string.h>

#define RETRY_MS 200u

enum
{
    ASK_HELLO,
    ASK_STATUS,
    ASK_REGS,
    ASK_SENSE,
    ASK_SET, /* changes readings: answered as ASK_SENSE */
    ASK_MEM,
    ASK_POKE,
    ASK_FAULTS,
    ASK_BATTERY,
    ASK_BATTERY_SET,
    ASK_MSGS,
    ASK_LEVEL,
    ASK_LEVEL_SET,
    ASK_POINTS,
    ASK_TASKS,
    ASK_OK, /* nothing in the answer */
    ASK_QUIT
};

static void drop(GuiClient *c)
{
    if (c->sock) {
        NET_DestroyStreamSocket(c->sock);
        c->sock = NULL;
    }
    c->asked_n = 0;
    c->setting = c->setting_battery = c->setting_level = 0;
    c->have_level = c->have_points = c->have_tasks = 0;
    c->tasks.n = c->tasks_more = c->have_task_base = 0;
    c->len = 0;
    c->have_status = c->have_regs = c->have_sense = c->have_battery = 0;
    c->mem_len = 0;
    c->fault_n = 0;
    c->lost_bits = 0;
}

void gui_client_open(GuiClient *c, int port)
{
    gui_client_close(c);
    c->port = (Uint16)port;
    c->state = GUI_CLIENT_CONNECTING;
    c->retry_at = 0;
    c->error[0] = 0;
    c->poked = -1;
}

void gui_client_close(GuiClient *c)
{
    drop(c);
    if (c->addr) {
        NET_UnrefAddress(c->addr);
        c->addr = NULL;
    }
    c->state = GUI_CLIENT_OFF;
}

static int ask(GuiClient *c, int kind, const char *line)
{
    if (!c->sock || c->asked_n == GUI_CLIENT_QUEUE ||
        (kind != ASK_HELLO && c->state != GUI_CLIENT_ON) ||
        !NET_WriteToStreamSocket(c->sock, line, (int)SDL_strlen(line))) {
        return 0;
    }
    c->asked[(c->asked_first + c->asked_n++) % GUI_CLIENT_QUEUE] = (Uint8)kind;
    c->setting += kind == ASK_SET;
    c->setting_battery += kind == ASK_BATTERY_SET;
    c->setting_level += kind == ASK_LEVEL_SET;
    return 1;
}

int gui_client_status(GuiClient *c) { return ask(c, ASK_STATUS, "status\n"); }
int gui_client_regs(GuiClient *c) { return ask(c, ASK_REGS, "regs\n"); }
int gui_client_sense(GuiClient *c) { return ask(c, ASK_SENSE, "sense\n"); }
int gui_client_sense_default(GuiClient *c) { return ask(c, ASK_SET, "sense default\n"); }
int gui_client_ask_battery(GuiClient *c) { return ask(c, ASK_BATTERY, "battery\n"); }
int gui_client_points(GuiClient *c) { return ask(c, ASK_POINTS, "points\n"); }
int gui_client_tasks(GuiClient *c) { return ask(c, ASK_TASKS, "tasks\n"); }
int gui_client_faults(GuiClient *c) { return ask(c, ASK_FAULTS, "faults\n"); }
int gui_client_pause(GuiClient *c, int pause) { return ask(c, ASK_STATUS, pause ? "pause\n" : "run\n"); }
int gui_client_quit(GuiClient *c) { return ask(c, ASK_QUIT, "quit\n"); }

int gui_client_fault(GuiClient *c, const char *what)
{
    char s[160];
    SDL_snprintf(s, sizeof s, "fault %s\n", what);
    return ask(c, ASK_FAULTS, s);
}

int gui_client_mem(GuiClient *c, int virt, Uint32 addr, int len)
{
    char s[48];
    SDL_snprintf(s, sizeof s, "mem %c %08X %d\n", virt ? 'v' : 'p', (unsigned)addr, len);
    return ask(c, ASK_MEM, s);
}

int gui_client_poke(GuiClient *c, int virt, Uint32 addr, const Uint8 *data, int len)
{
    char s[2 * 256 + 32];
    int n = SDL_snprintf(s, sizeof s, "poke %c %08X ", virt ? 'v' : 'p', (unsigned)addr), i;
    if (len < 1 || len > 256) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        n += SDL_snprintf(s + n, sizeof s - (size_t)n, "%02X", (unsigned)data[i]);
    }
    SDL_strlcat(s, "\n", sizeof s);
    if (!ask(c, ASK_POKE, s)) {
        return 0;
    }
    c->poked = -1;
    c->poke_want = len;
    return 1;
}

/* The new reading shows at once; the answers to requests sent before it
 * do not put the old one back (see setting). */
int gui_client_set_adc(GuiClient *c, int channel, int value)
{
    char s[32];
    SDL_snprintf(s, sizeof s, "adc %d %d\n", channel, value);
    if (!ask(c, ASK_SET, s)) {
        return 0;
    }
    c->sense.adc[channel] = (u16)value;
    return 1;
}

int gui_client_set_zocus(GuiClient *c, int ref, int sample)
{
    char s[32];
    SDL_snprintf(s, sizeof s, "zocus %d %d\n", ref, sample);
    if (!ask(c, ASK_SET, s)) {
        return 0;
    }
    c->sense.zocus_ref = (u16)ref;
    c->sense.zocus_sample = (u16)sample;
    return 1;
}

/* The change shows at once, as a reading does. */
int gui_client_battery(GuiClient *c, const char *what)
{
    char s[NG_BATTERY_TEXT + 16], why[8];
    NgSense unused;
    SDL_snprintf(s, sizeof s, "battery %s\n", what);
    if (!ask(c, ASK_BATTERY_SET, s)) {
        return 0;
    }
    ng_asic_sense_defaults(&unused, gui_client_model(c));
    ng_battery_set(&c->battery, &unused, what, why, (int)sizeof why);
    return 1;
}

int gui_client_msgs(GuiClient *c)
{
    char s[32];
    SDL_snprintf(s, sizeof s, "msgs %lu\n", (unsigned long)c->msg_next);
    return ask(c, ASK_MSGS, s);
}

int gui_client_send(GuiClient *c, const Uint8 *data, int n)
{
    char s[2 * NG_PN_BYTES + 8] = "msg ";
    int i, k = 4;
    if (n < (int)NG_PN_HEAD || n > (int)NG_PN_BYTES) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        int v = i == 4 ? (n - (int)NG_PN_HEAD) >> 8 : i == 5 ? (n - (int)NG_PN_HEAD) & 255
                                                             : data[i];
        k += SDL_snprintf(s + k, sizeof s - (size_t)k, "%02X", (unsigned)v);
    }
    SDL_strlcat(s, "\n", sizeof s);
    return ask(c, ASK_OK, s);
}

int gui_client_ask_level(GuiClient *c) { return ask(c, ASK_LEVEL, "level\n"); }

int gui_client_level(GuiClient *c, int dbm)
{
    char s[24];
    SDL_snprintf(s, sizeof s, "level %d\n", dbm);
    if (!ask(c, ASK_LEVEL_SET, s)) {
        return 0;
    }
    c->level = dbm;
    return 1;
}

void gui_msgs_clear(GuiMsgs *m)
{
    m->first = m->n = 0;
    m->lost = 0;
    m->serial++;
}

const NgPnMsg *gui_msgs_get(const GuiMsgs *m, int i) { return &m->msg[(m->first + i) % GUI_MSGS]; }

/* ---- answers ---- */

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    return ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
}

/* n numbers with commas between them; the text after them, or NULL. */
static const char *numbers(const char *s, unsigned long *v, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        char *end;
        if (i && *s++ != ',') {
            return NULL;
        }
        v[i] = SDL_strtoul(s, &end, 10);
        if (end == s) {
            return NULL;
        }
        s = end;
    }
    return s;
}

static int take_sense(GuiClient *c, const char *s)
{
    unsigned long adc[NG_ADC_CHANNELS], reads[NG_ADC_CHANNELS], z[3];
    unsigned i;
    if (SDL_strncmp(s, "ok sense adc=", 13) || !(s = numbers(s + 13, adc, (int)NG_ADC_CHANNELS)) ||
        SDL_strncmp(s, " reads=", 7) || !(s = numbers(s + 7, reads, (int)NG_ADC_CHANNELS)) ||
        SDL_strncmp(s, " zocus=", 7) || !numbers(s + 7, z, 3)) {
        return 0;
    }
    for (i = 0; i < NG_ADC_CHANNELS; i++) {
        c->sense.adc_reads[i] = (u32)reads[i];
        if (!c->setting) {
            c->sense.adc[i] = (u16)adc[i];
        }
    }
    c->sense.zocus_reads = (u32)z[2];
    if (!c->setting) {
        c->sense.zocus_ref = (u16)z[0];
        c->sense.zocus_sample = (u16)z[1];
    }
    c->have_sense = 1;
    return 1;
}

const NgModel *gui_client_model(const GuiClient *c) { return c->model ? c->model : ng_model(NG_MODEL_NEM4); }

static int take_status(GuiClient *c, const char *s)
{
    char run[16], type[16] = "";
    unsigned long long cycles, ticks;
    unsigned long hz;
    int i;
    if (SDL_sscanf(s, "ok status state=%15s cycles=%llu hz=%lu ticks=%llu model=%15s", run, &cycles, &hz, &ticks, type) < 4) {
        return 0;
    }
    for (i = 0; i < NG_MODEL_COUNT; i++) {
        if (!SDL_strcmp(type, ng_model((NgModelId)i)->type)) {
            c->model = ng_model((NgModelId)i);
        }
    }
    SDL_strlcpy(c->run, run, sizeof c->run);
    c->cycles = cycles;
    c->hz = hz;
    c->ticks = ticks;
    c->have_status = 1;
    return 1;
}

static int take_regs(GuiClient *c, const char *s)
{
    int i;
    if (SDL_strncmp(s, "ok regs", 7)) {
        return 0;
    }
    s += 7;
    for (i = 0; i < 18; i++) {
        char *end;
        unsigned long v = SDL_strtoul(s, &end, 16);
        if (end == s) {
            return 0;
        }
        c->reg[i] = (Uint32)v;
        s = end;
    }
    c->have_regs = 1;
    return 1;
}

static int take_mem(GuiClient *c, const char *s)
{
    char *end;
    int n = 0;
    if (SDL_strncmp(s, "ok mem ", 7)) {
        return 0;
    }
    c->mem_addr = (Uint32)SDL_strtoul(s + 7, &end, 16);
    s = end + (*end == ' ');
    for (; s[0] && s[1] && n < (int)NG_MON_MAX_MEM; s += 2) {
        int hi = hex_digit(s[0]), lo = hex_digit(s[1]);
        c->mem[n++] = (Sint16)(hi < 0 || lo < 0 ? -1 : hi << 4 | lo);
    }
    c->mem_len = n;
    c->mem_serial++;
    return 1;
}

static int take_faults(GuiClient *c, const char *s)
{
    int used, n, i, at = 0;
    unsigned long long bits;
    if (SDL_sscanf(s, "ok faults used=%d bits=%llu n=%d%n", &used, &bits, &n, &at) < 3 || n < 0 || n > NG_FAULT_MAX) {
        return 0;
    }
    c->lost_bits = bits;
    c->fault_n = n;
    s += at;
    for (i = 0; i < n; i++) {
        size_t len;
        if (!*s) {
            return 0;
        }
        s++; /* the space, or the bar */
        len = strcspn(s, "|");
        SDL_strlcpy(c->fault[i], s, SDL_min(sizeof c->fault[i], len + 1));
        s += len;
    }
    return 1;
}

static int take_battery(GuiClient *c, const char *s)
{
    NgBattery b;
    SDL_zero(b);
    if (SDL_sscanf(s, "ok battery on=%d charge=%lf capacity=%lf load=%lf auto=%d speed=%d open=%lf mv=%lf charger=%d volts=%lf limit=%lf charging=%lf",
                   &b.on, &b.charge, &b.capacity_mah, &b.load_ma, &b.load_auto, &b.speed, &b.open_mv, &b.mv, &b.charger,
                   &b.charger_mv, &b.charger_ma, &b.charging_ma) != 12 ||
        b.speed < 1) {
        return 0;
    }
    b.charge /= 100.0;
    b.charger_mv *= 1000.0; /* it comes in volts */
    if (!c->setting_battery) {
        c->battery = b;
        c->have_battery = 1;
    }
    return 1;
}

static int take_msgs(GuiClient *c, const char *s)
{
    unsigned long first, next;
    int at = 0;
    if (SDL_sscanf(s, "ok msgs first=%lu next=%lu%n", &first, &next, &at) < 2) {
        return 0;
    }
    s += at;
    c->msg_more = SDL_strlen(s) > NG_MON_LINE / 2u;
    if (c->msgs && c->msg_next && first > c->msg_next) {
        c->msgs->lost += (unsigned)(first - c->msg_next);
    }
    c->msg_next = (Uint32)next;
    while (c->msgs && *s == ' ') {
        GuiMsgs *l = c->msgs;
        NgPnMsg m;
        unsigned long long cycle, ticks;
        unsigned way;
        int n = 0;
        if (SDL_sscanf(s, " %llu,%llu,%u,%n", &cycle, &ticks, &way, &at) < 3) {
            return 0;
        }
        for (s += at; n < (int)NG_PN_BYTES && hex_digit(s[0]) >= 0 && hex_digit(s[1]) >= 0; s += 2) {
            m.data[n++] = (u8)(hex_digit(s[0]) << 4 | hex_digit(s[1]));
        }
        if (!l->routine && gui_msg_routine(m.data, n, way == NG_PN_FROM_PHONE)) {
            continue;
        }
        m.cycle = cycle;
        m.ticks = ticks;
        m.way = (u8)way;
        m.n = (u16)n;
        if (l->n == GUI_MSGS) {
            l->first = (l->first + 1) % GUI_MSGS;
        } else {
            l->n++;
        }
        l->msg[(l->first + l->n - 1) % GUI_MSGS] = m;
        l->serial++;
    }
    return 1;
}

static int take_level(GuiClient *c, const char *s)
{
    int v;
    if (SDL_sscanf(s, "ok level %d", &v) != 1) {
        return 0;
    }
    if (!c->setting_level) {
        c->level = v;
    }
    c->have_level = 1;
    return 1;
}

#define RATE_TICKS 16384u /* half a second */

static int take_points(GuiClient *c, const char *s)
{
    unsigned long long ticks, v;
    int i, at = 0;
    if (SDL_sscanf(s, "ok points ticks=%llu%n", &ticks, &at) != 1) {
        return 0;
    }
    s += at;
    for (i = 0; i < NG_TESTPOINTS; i++) {
        GuiPoint *p = &c->point[i];
        char *end;
        if (*s != ' ' || SDL_strtoul(s + 1, &end, 10) != ng_testpoint(i)->j || *end != '=') {
            return 0;
        }
        s = end + 1;
        if (*s == '-') {
            SDL_zerop(p);
            s++;
            continue;
        }
        v = SDL_strtoull(s, &end, 10);
        if (end == s) {
            return 0;
        }
        s = end;
        /* A phone that has started again counts from 0. */
        if (!c->have_points || !p->known || v < p->rate_value || ticks < p->rate_ticks) {
            p->rate = 0.0;
            p->rate_value = v;
            p->rate_ticks = ticks;
        } else if (ticks - p->rate_ticks >= RATE_TICKS) {
            p->rate = (double)(v - p->rate_value) * 32768.0 / (double)(ticks - p->rate_ticks);
            p->rate_value = v;
            p->rate_ticks = ticks;
        }
        p->known = 1;
        p->value = v;
    }
    c->have_points = 1;
    return 1;
}

/* The threads' shares of the CPU, from what their counts grew by in about a
 * second of the phone's time; until that is over the last ones stay. */
static void task_shares(GuiClient *c)
{
    const NgTasks *t = &c->tasks;
    const Uint64 window = c->have_status && c->hz ? c->hz : NG_CPU_MAX_HZ;
    const int known = t->cycles && c->have_task_base && t->cycles >= c->task_base_cycles;
    const Uint64 grown = known ? t->cycles - c->task_base_cycles : 0;
    const int over = grown >= window, stale = grown > 4 * window; /* nobody asked for a while */
    int i, k, process = -1;
    for (i = 0; i < t->n; i++) {
        c->task_cpu[i] = -1.0f;
        if (t->task[i].state == NG_TASK_PROCESS) {
            process = i;
            continue;
        }
        for (k = 0; k < c->task_base_n && c->task_base[k].id != t->task[i].id; k++) {
        }
        if (over && !stale) {
            const Uint64 before = k < c->task_base_n ? c->task_base[k].cycles : 0; /* 0: it has started since */
            const Uint64 own = t->task[i].cycles >= before ? t->task[i].cycles - before : 0;
            c->task_cpu[i] = (float)((double)own * 100.0 / (double)grown);
        } else if (known && !stale && k < c->task_base_n) {
            c->task_cpu[i] = c->task_base[k].cpu;
        }
        if (process >= 0 && c->task_cpu[i] >= 0.0f) {
            c->task_cpu[process] = SDL_max(c->task_cpu[process], 0.0f) + c->task_cpu[i];
        }
    }
    if (known && !over) {
        return;
    }
    c->have_task_base = t->cycles != 0;
    c->task_base_cycles = t->cycles;
    c->task_base_n = 0;
    for (i = 0; i < t->n; i++) {
        if (t->task[i].state != NG_TASK_PROCESS) {
            c->task_base[c->task_base_n].id = t->task[i].id;
            c->task_base[c->task_base_n].cycles = t->task[i].cycles;
            c->task_base[c->task_base_n++].cpu = c->task_cpu[i];
        }
    }
}

static int take_tasks(GuiClient *c, const char *s)
{
    static const char linux_mark[] = " os=linux";
    unsigned long long cycles;
    unsigned shared;
    int at = 0, n = 0, more;
    if (SDL_sscanf(s, "ok tasks more=%d cycles=%llu shared=%u%n", &more, &cycles, &shared, &at) != 3) {
        return 0;
    }
    c->tasks.n = 0;
    s += at;
    c->tasks.os = NG_TASKS_SYMBIAN;
    if (!SDL_strncmp(s, linux_mark, sizeof linux_mark - 1)) {
        c->tasks.os = NG_TASKS_LINUX;
        s += sizeof linux_mark - 1;
    }
    while (*s) {
        NgTask *t = &c->tasks.task[n];
        unsigned long long own = 0;
        unsigned id;
        int bytes = 0, stack = -1, heap = -1;
        size_t len;
        if (n == NG_TASKS_MAX || *s != (n ? '|' : ' ')) {
            return 0;
        }
        s++;
        SDL_zerop(t);
        at = 0;
        if (*s == 'p') {
            if (SDL_sscanf(s, "p,%u,%d,%n", &id, &bytes, &at) != 2 || !at) {
                return 0;
            }
        } else {
            if (SDL_sscanf(s, "t,%u,%d,%d,%d,%d,%llu,%d,%n", &id, &t->state, &t->priority, &stack, &heap, &own, &t->current, &at) != 7 || !at) {
                return 0;
            }
            bytes = stack < 0 ? -1 : stack + SDL_max(heap, 0);
        }
        t->id = id;
        t->bytes = bytes;
        t->stack = stack;
        t->heap = heap;
        t->cycles = own;
        s += at;
        len = strcspn(s, "|");
        SDL_strlcpy(t->name, s, SDL_min(len + 1, sizeof t->name));
        s += len;
        n++;
    }
    c->tasks.n = n;
    c->tasks.cycles = cycles;
    c->tasks.shared = shared;
    c->tasks_more = more;
    c->have_tasks = 1;
    task_shares(c);
    return 1;
}

/* One answer; 0 when it is not what was asked for. */
static int answer(GuiClient *c, const char *s)
{
    int kind;
    if (!c->asked_n) {
        return 0;
    }
    kind = c->asked[c->asked_first];
    c->asked_first = (c->asked_first + 1) % GUI_CLIENT_QUEUE;
    c->asked_n--;
    c->setting -= kind == ASK_SET;
    c->setting_battery -= kind == ASK_BATTERY_SET;
    c->setting_level -= kind == ASK_LEVEL_SET;
    if (!SDL_strncmp(s, "err ", 4) && kind != ASK_HELLO) {
        SDL_strlcpy(c->error, s + 4, sizeof c->error);
        return 1;
    }
    switch (kind) {
    case ASK_HELLO:
        if (SDL_strcmp(s, "ok ngage-emu") != 0) {
            return 0;
        }
        c->state = GUI_CLIENT_ON;
        return 1;
    case ASK_STATUS:
        return take_status(c, s);
    case ASK_REGS:
        return take_regs(c, s);
    case ASK_SENSE:
    case ASK_SET:
        return take_sense(c, s);
    case ASK_MEM:
        return take_mem(c, s);
    case ASK_BATTERY:
    case ASK_BATTERY_SET:
        return take_battery(c, s);
    case ASK_FAULTS:
        return take_faults(c, s);
    case ASK_MSGS:
        return take_msgs(c, s) && (!c->msg_more || gui_client_msgs(c));
    case ASK_POINTS:
        return take_points(c, s);
    case ASK_TASKS:
        return take_tasks(c, s);
    case ASK_LEVEL:
    case ASK_LEVEL_SET:
        return take_level(c, s);
    case ASK_POKE:
        return SDL_sscanf(s, "ok poke %d", &c->poked) == 1;
    default:
        return 1;
    }
}

/* The next try a moment later, unless there was a connection. */
static int lost(GuiClient *c)
{
    int was_on = c->state == GUI_CLIENT_ON;
    drop(c);
    if (was_on) {
        gui_client_close(c);
        return 0;
    }
    c->retry_at = SDL_GetTicks() + RETRY_MS;
    return 1;
}

static int connecting(GuiClient *c)
{
    NET_Status st;
    if (!c->addr) {
        c->addr = NET_ResolveHostname("127.0.0.1");
    }
    if (!c->addr || NET_GetAddressStatus(c->addr) != NET_SUCCESS) {
        return 1;
    }
    if (!c->sock) {
        if (SDL_GetTicks() < c->retry_at) {
            return 1;
        }
        c->sock = NET_CreateClient(c->addr, c->port, 0);
        c->retry_at = SDL_GetTicks() + RETRY_MS;
        return 1;
    }
    st = NET_GetConnectionStatus(c->sock);
    if (st == NET_FAILURE) {
        return lost(c);
    }
    if (st == NET_SUCCESS && !c->asked_n && !ask(c, ASK_HELLO, NG_MON_GREETING "\n")) {
        return lost(c);
    }
    return 1;
}

int gui_client_poll(GuiClient *c)
{
    char buf[4096];
    int got = 0, i;
    if (c->state == GUI_CLIENT_OFF) {
        return 1;
    }
    if (c->state == GUI_CLIENT_CONNECTING) {
        if (!connecting(c)) {
            return 0;
        }
        if (!c->sock || !c->asked_n) {
            return 1;
        }
    }
    while ((got = NET_ReadFromStreamSocket(c->sock, buf, (int)sizeof buf)) > 0) {
        for (i = 0; i < got; i++) {
            if (buf[i] != '\n') {
                if (c->len + 1 >= sizeof c->line) {
                    return lost(c);
                }
                c->line[c->len++] = buf[i];
                continue;
            }
            c->line[c->len] = 0;
            c->len = 0;
            if (!answer(c, c->line)) {
                return lost(c);
            }
        }
    }
    return got < 0 ? lost(c) : 1;
}

int gui_port_free(int port)
{
    NET_Address *addr = NET_ResolveHostname("127.0.0.1");
    NET_Server *s = NULL;
    SDL_PropertiesID props = ng_mon_server_props();
    if (addr && NET_WaitUntilResolved(addr, 2000) == NET_SUCCESS) {
        s = NET_CreateServer(addr, (Uint16)port, props);
    }
    SDL_DestroyProperties(props);
    if (addr) {
        NET_UnrefAddress(addr);
    }
    if (!s) {
        return 0;
    }
    NET_DestroyServer(s);
    return 1;
}
