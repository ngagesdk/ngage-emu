#include "options.h"
#include "battery.h"
#include "fault.h"
#include "fbusnet.h"
#include "gdbnet.h"
#include "host.h"
#include "keys.h"
#include "monnet.h"

#include <SDL3/SDL.h>

#include <string.h>

typedef struct Field
{
    const char *name;
    size_t at;
    size_t text;  /* room for a text, 0 for a number */
    int min, max; /* of a number */
} Field;

#define TEXT(f)                                                         \
    {                                                                   \
        #f, offsetof(GuiOptions, f), sizeof(((GuiOptions *)0)->f), 0, 0 \
    }
#define NUMBER(f, low, top)                      \
    {                                            \
        #f, offsetof(GuiOptions, f), 0, low, top \
    }

static const Field fields[] = {
    TEXT(emulator),
    TEXT(data_dir),
    NUMBER(run_linux, 0, 1),
    TEXT(linux_image),
    TEXT(card),
    TEXT(app),
    TEXT(recognizer),
    TEXT(imei),
    TEXT(cid),
    TEXT(modem),
    TEXT(bluetooth),
    TEXT(wav),
    TEXT(screenshot),
    TEXT(cycles),
    TEXT(cpu_mhz),
    TEXT(trace_from),
    TEXT(presses),
    TEXT(faults),
    NUMBER(keep_damage, 0, 1),
    NUMBER(dark, 0, 1),
    NUMBER(headless, 0, 1),
    NUMBER(fullscreen, 0, 1),
    NUMBER(scale, 1, 8),
    NUMBER(screen, GUI_SCREEN_BEZEL, GUI_SCREEN_FIT),
    NUMBER(writable, 0, 1),
    NUMBER(fresh, 0, 1),
    NUMBER(adsp_stand_in, 0, 1),
    NUMBER(cdsp_firmware, 0, 1),
    NUMBER(network, GUI_NET_KEPT, GUI_NET_OFF),
    NUMBER(log, GUI_LOG_NORMAL, GUI_LOG_TRACE),
    NUMBER(trace_mmcif, 0, 1),
    NUMBER(profile, 0, 1),
    NUMBER(lenient, 0, 1),
    NUMBER(no_idle_skip, 0, 1),
    NUMBER(interpreter, 0, 1),
    NUMBER(gdb, GUI_GDB_OFF, GUI_GDB_APP),
    NUMBER(gdb_port, 1, 65535),
    NUMBER(fbus, 0, 1),
    NUMBER(fbus_port, 1, 65535),
    NUMBER(mon_port, 1, 65535),
    NUMBER(battery, 0, 1),
    NUMBER(battery_charge, 0, 100),
    NUMBER(battery_mah, 0, 5000),
    NUMBER(battery_load, -1, 2000),
    NUMBER(battery_speed, 1, 1000),
    NUMBER(charger, 0, 1),
    NUMBER(charger_mv, 0, 20000),
    NUMBER(charger_ma, 0, 2000),
};

/* The start readings are kept as adc0 to adc13. */
#define ADC_NAME "adc"

void gui_options_default(GuiOptions *o)
{
    int i;
    SDL_zerop(o);
    o->scale = 1;
    o->gdb_port = NG_GDB_DEFAULT_PORT;
    o->fbus_port = NG_FBUS_DEFAULT_PORT;
    o->mon_port = NG_MON_DEFAULT_PORT;
    o->battery_charge = 100;
    o->battery_mah = 0;
    o->battery_load = -1;
    o->battery_speed = 1;
    o->charger_mv = NG_CHARGER_MV;
    o->charger_ma = NG_CHARGER_MA;
    for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
        o->adc[i] = -1;
    }
}

static int whole_number(const char *s, int min, int max, int *out)
{
    char *end;
    long v = SDL_strtol(s, &end, 10);
    if (!*s || *end || v < min || v > max) {
        return 0;
    }
    *out = (int)v;
    return 1;
}

static void set_field(GuiOptions *o, const char *name, const char *value)
{
    size_t i;
    int n;
    if (!SDL_strncmp(name, ADC_NAME, sizeof ADC_NAME - 1) &&
        whole_number(name + sizeof ADC_NAME - 1, 0, (int)NG_ADC_CHANNELS - 1, &n)) {
        whole_number(value, -1, (int)NG_ADC_MAX, &o->adc[n]);
        return;
    }
    for (i = 0; i < SDL_arraysize(fields); i++) {
        const Field *f = &fields[i];
        if (SDL_strcmp(name, f->name) != 0) {
            continue;
        }
        if (f->text) {
            SDL_strlcpy((char *)o + f->at, value, f->text);
        } else if (whole_number(value, f->min, f->max, &n)) {
            SDL_memcpy((char *)o + f->at, &n, sizeof n);
        }
        return;
    }
}

void gui_options_parse(GuiOptions *o, const char *text)
{
    char line[GUI_PATH + 32];
    while (*text) {
        size_t n = strcspn(text, "\r\n");
        if (n < sizeof line) {
            char *eq;
            SDL_memcpy(line, text, n);
            line[n] = 0;
            eq = SDL_strchr(line, '=');
            if (eq) {
                *eq = 0;
                set_field(o, line, eq + 1);
            }
        }
        text += n;
        text += strspn(text, "\r\n");
    }
}

char *gui_options_text(const GuiOptions *o)
{
    size_t cap = sizeof *o + SDL_arraysize(fields) * 48 + NG_ADC_CHANNELS * 16, n = 0, i;
    char *out = (char *)SDL_malloc(cap);
    if (!out) {
        return NULL;
    }
    for (i = 0; i < SDL_arraysize(fields); i++) {
        const Field *f = &fields[i];
        const char *at = (const char *)o + f->at;
        if (f->text) {
            n += (size_t)SDL_snprintf(out + n, cap - n, "%s=%s\n", f->name, at);
        } else {
            int v;
            SDL_memcpy(&v, at, sizeof v);
            n += (size_t)SDL_snprintf(out + n, cap - n, "%s=%d\n", f->name, v);
        }
    }
    for (i = 0; i < NG_ADC_CHANNELS; i++) {
        n += (size_t)SDL_snprintf(out + n, cap - n, ADC_NAME "%d=%d\n", (int)i, o->adc[i]);
    }
    return out;
}

/* ---- the command line ---- */

typedef struct Args
{
    char **v;
    int n, failed;
} Args;

static void add(Args *a, const char *s)
{
    char *copy = a->n < GUI_MAX_ARGS ? SDL_strdup(s) : NULL;
    if (copy) {
        a->v[a->n++] = copy;
    } else {
        a->failed = 1;
    }
}

static void add_number(Args *a, const char *name, int v)
{
    char s[16];
    SDL_snprintf(s, sizeof s, "%d", v);
    add(a, name);
    add(a, s);
}

static void add_flag(Args *a, const char *name, int on)
{
    if (on) {
        add(a, name);
    }
}

static void add_text(Args *a, const char *name, const char *value)
{
    if (value[0]) {
        add(a, name);
        add(a, value);
    }
}

/* Decimal digits; ngage-emu takes a leading 0 as octal. */
static int is_count(const char *s) { return *s && (*s != '0' || !s[1]) && strspn(s, "0123456789") == SDL_strlen(s); }

static int key_known(const char *name)
{
    int k;
    for (k = 0; k < NG_KEY_COUNT; k++) {
        if (!SDL_strcmp(ng_key_name((NgKey)k), name)) {
            return 1;
        }
    }
    return 0;
}

/* "4300000000 left softkey; 5000000000 menu" as --press options. */
static int add_presses(Args *a, const char *text, char *err, int errlen)
{
    int count = 0;
    while (*text) {
        char one[96], *key;
        size_t n = strcspn(text, ";"), len;
        const char *from = text + strspn(text, " ");
        len = from < text + n ? (size_t)(text + n - from) : 0;
        text += n + (text[n] == ';');
        while (len && from[len - 1] == ' ') {
            len--;
        }
        if (!len) {
            continue;
        }
        if (len >= sizeof one) {
            len = sizeof one - 1;
        }
        SDL_memcpy(one, from, len);
        one[len] = 0;
        key = SDL_strchr(one, ' ');
        if (key) {
            *key++ = 0;
            key += strspn(key, " ");
        }
        if (!key || !is_count(one) || !key_known(key)) {
            SDL_snprintf(err, (size_t)errlen, "Key presses: give a CPU cycle and a key, such as \"4300000000 left softkey\"");
            return 0;
        }
        if (++count > NG_HOST_PRESSES) {
            SDL_snprintf(err, (size_t)errlen, "Key presses: at most %d", NG_HOST_PRESSES);
            return 0;
        }
        add(a, "--press");
        add(a, one);
        add(a, key);
    }
    return 1;
}

/* "cbus uem low; at 5000000000 power cut" as --fault options. */
static int add_faults(Args *a, const char *text, char *err, int errlen)
{
    int count = 0;
    while (*text) {
        char one[2 * NG_FAULT_TEXT], why[128];
        size_t n = strcspn(text, ";");
        SDL_strlcpy(one, text, SDL_min(sizeof one, n + 1));
        text += n + (text[n] == ';');
        if (strspn(one, " ") == strlen(one)) {
            continue;
        }
        if (!ng_fault_check(one, why, (int)sizeof why)) {
            SDL_snprintf(err, (size_t)errlen, "Faults: %s", why);
            return 0;
        }
        if (++count > NG_FAULT_MAX) {
            SDL_snprintf(err, (size_t)errlen, "Faults: at most %d", NG_FAULT_MAX);
            return 0;
        }
        add(a, "--fault");
        add(a, one + strspn(one, " "));
    }
    return 1;
}

void gui_linux_path(const GuiOptions *o, char *out, size_t cap)
{
    const char *p, *name = o->emulator;
    if (o->linux_image[0]) {
        SDL_strlcpy(out, o->linux_image, cap);
        return;
    }
    for (p = o->emulator; *p; p++) {
        if (*p == '/' || *p == '\\') {
            name = p + 1;
        }
    }
    SDL_snprintf(out, cap, "%.*snglinux.bin", (int)(name - o->emulator), o->emulator);
}

const char *gui_battery_text(const GuiOptions *o, char *out, int cap)
{
    char load[16] = "auto", charger[48] = "", capacity[24] = "";
    if (o->battery_mah) {
        SDL_snprintf(capacity, sizeof capacity, " capacity %d", o->battery_mah);
    }
    if (o->charger_mv != NG_CHARGER_MV || o->charger_ma != NG_CHARGER_MA) {
        SDL_snprintf(charger, sizeof charger, " volts %d.%03d limit %d", o->charger_mv / 1000, o->charger_mv % 1000,
                     o->charger_ma);
    }
    if (o->battery_load >= 0) {
        SDL_snprintf(load, sizeof load, "%d", o->battery_load);
    }
    SDL_snprintf(out, (size_t)cap, "charge %d%s load %s speed %d%s%s", o->battery_charge, capacity,
                 load, o->battery_speed, charger, o->charger ? " charger on" : "");
    return out;
}

static int is_clock(const char *s)
{
    char *end;
    u32 hz;
    double mhz = SDL_strtod(s, &end);
    return end != s && !*end && ng_cpu_dpll(mhz, &hz) != 0;
}

/* What ngage-emu would refuse, said before it is started. */
static int check(const GuiOptions *o, char *err, int errlen)
{
    const char *why = NULL;
    const char *ext = SDL_strrchr(o->app, '.');
    if (!o->emulator[0]) {
        why = "Choose the ngage-emu program first";
    } else if (o->card[0] == '-') {
        why = "The memory card's path cannot start with a dash";
    } else if (o->run_linux && o->app[0]) {
        why = "An application needs a firmware: choose one instead of Linux, or leave the application empty";
    } else if (o->writable && !o->card[0]) {
        why = "Writing changes back needs a memory card folder";
    } else if (o->writable && o->app[0]) {
        why = "Writing changes back does not go with a staged application";
    } else if (o->recognizer[0] && !o->app[0]) {
        why = "A recognizer needs an application";
    } else if (o->gdb == GUI_GDB_APP && (!ext || SDL_strcasecmp(ext, ".exe") != 0)) {
        why = "Waiting for the application needs a debug-built .exe as application";
    } else if (o->cycles[0] && !is_count(o->cycles)) {
        why = "Stop after: give a number of CPU cycles";
    } else if (o->cpu_mhz[0] && !is_clock(o->cpu_mhz)) {
        why = "CPU speed: give 52 to 312 MHz";
    } else if (o->log == GUI_LOG_TRACE && o->trace_from[0] && !is_count(o->trace_from)) {
        why = "Trace from: give a CPU cycle";
    }
    if (why) {
        SDL_strlcpy(err, why, (size_t)errlen);
    }
    return !why;
}

char **gui_args(const GuiOptions *o, int mon_port, char *err, int errlen)
{
    Args a = { NULL, 0, 0 };
    int i;
    if (!check(o, err, errlen)) {
        return NULL;
    }
    a.v = (char **)SDL_calloc(GUI_MAX_ARGS + 1, sizeof *a.v);
    if (!a.v) {
        SDL_strlcpy(err, "Out of memory", (size_t)errlen);
        return NULL;
    }
    add(&a, o->emulator);
    add(&a, "run");
    if (o->headless) {
        add(&a, "--headless");
        if (!add_presses(&a, o->presses, err, errlen)) {
            gui_args_free(a.v);
            return NULL;
        }
    } else {
        if (o->scale > 1) {
            add_number(&a, "--scale", o->scale);
        }
        add_flag(&a, "--fullscreen", o->fullscreen);
        add_flag(&a, "--lcd-only", o->screen == GUI_SCREEN_LCD);
        add_flag(&a, "--lcd-fit", o->screen == GUI_SCREEN_FIT);
    }
    if (o->run_linux) {
        char path[GUI_PATH + 16];
        gui_linux_path(o, path, sizeof path);
        add_text(&a, "--linux", path);
    }
    add_text(&a, "--cycles", o->cycles);
    add_text(&a, "--app", o->app);
    add_text(&a, "--recognizer", o->recognizer);
    add_text(&a, "--imei", o->imei);
    add_text(&a, "--cid", o->cid);
    add_text(&a, "--modem", o->modem);
    add_text(&a, "--bluetooth", o->bluetooth);
    if (o->network != GUI_NET_KEPT) {
        add_text(&a, "--network", o->network == GUI_NET_ON ? "on" : "off");
    }
    add_flag(&a, "--mmc-writable", o->writable);
    add_flag(&a, "--fresh", o->fresh);
    add_flag(&a, "--adsp-stand-in", o->adsp_stand_in);
    add_flag(&a, "--cdsp-firmware", o->cdsp_firmware);
    add_text(&a, "--cpu-mhz", o->cpu_mhz);
    for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
        if (o->adc[i] >= 0 && !(o->battery && ng_battery_channel((unsigned)i))) { /* the model sets those */
            char v[16];
            add_number(&a, "--adc", i);
            SDL_snprintf(v, sizeof v, "%d", o->adc[i]);
            add(&a, v);
        }
    }
    if (o->battery) {
        char s[NG_BATTERY_TEXT];
        add_text(&a, "--battery", gui_battery_text(o, s, (int)sizeof s));
    }
    if (!add_faults(&a, o->faults, err, errlen)) {
        gui_args_free(a.v);
        return NULL;
    }
    add_flag(&a, "--keep-damage", o->keep_damage);
    add_flag(&a, "--verbose", o->log == GUI_LOG_VERBOSE);
    if (o->log == GUI_LOG_TRACE) {
        if (o->trace_from[0]) {
            add_text(&a, "--trace-from", o->trace_from);
        } else {
            add(&a, "--trace");
        }
    }
    add_flag(&a, "--trace-mmcif", o->trace_mmcif);
    add_flag(&a, "--profile", o->profile);
    add_flag(&a, "--lenient", o->lenient);
    add_flag(&a, "--no-idle-skip", o->no_idle_skip);
    add_flag(&a, "--interpreter", o->interpreter);
    add_text(&a, "--wav", o->wav);
    add_text(&a, "--screenshot", o->screenshot);
    if (o->gdb != GUI_GDB_OFF) {
        add_number(&a, o->gdb == GUI_GDB_ON ? "--gdb" : o->gdb == GUI_GDB_WAIT ? "--gdb-wait"
                                                                               : "--gdb-app",
                   o->gdb_port);
    }
    if (o->fbus) {
        add_number(&a, "--fbus", o->fbus_port);
    }
    add_number(&a, "--monitor", mon_port);
    if (o->card[0]) {
        add(&a, o->card);
    }
    if (a.failed) {
        SDL_strlcpy(err, "Out of memory", (size_t)errlen);
        gui_args_free(a.v);
        return NULL;
    }
    return a.v;
}

void gui_args_free(char **args)
{
    int i;
    for (i = 0; args && args[i]; i++) {
        SDL_free(args[i]);
    }
    SDL_free(args);
}

void gui_args_show(char *const *args, char *out, size_t cap)
{
    out[0] = 0;
    for (; *args; args++) {
        int quote = !**args || SDL_strpbrk(*args, " \t&;()'#*") != NULL;
        SDL_strlcat(out, out[0] ? " " : "", cap);
        SDL_strlcat(out, quote ? "\"" : "", cap);
        SDL_strlcat(out, *args, cap);
        SDL_strlcat(out, quote ? "\"" : "", cap);
    }
}
