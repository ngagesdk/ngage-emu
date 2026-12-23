/* The front-end's options, readings and monitor client (src/gui), the
 * client against the emulator's own monitor server on 127.0.0.1. */
#include "client.h"
#include "monnet.h"
#include "options.h"
#include "readings.h"

#include <stdio.h>
#include <string.h>

void test_gui(int *checks, int *failures);

static int *g_checks, *g_failures;

#define CHECK(name, got, want)                                    \
    do {                                                          \
        long g_ = (long)(got), w_ = (long)(want);                 \
        (*g_checks)++;                                            \
        if (g_ != w_) {                                           \
            (*g_failures)++;                                      \
            printf("FAIL %s: got %lX, want %lX\n", name, g_, w_); \
        }                                                         \
    } while (0)

/* ---- options ---- */

/* The command line of o, or the reason there is none. */
static const char *command(const GuiOptions *o)
{
    static char s[4096];
    char err[256], **args = gui_args(o, o->mon_port, err, (int)sizeof err);
    if (!args) {
        SDL_snprintf(s, sizeof s, "error: %s", err);
        return s;
    }
    gui_args_show(args, s, sizeof s);
    gui_args_free(args);
    return s;
}

static void check_command(const char *name, const GuiOptions *o, const char *want)
{
    const char *got = command(o);
    CHECK(name, strcmp(got, want), 0);
    if (strcmp(got, want)) {
        printf("  got  %s\n  want %s\n", got, want);
    }
}

static int refused(const GuiOptions *o) { return !strncmp(command(o), "error: ", 7); }

static void test_options(void)
{
    static GuiOptions o, back;
    char *text;
    int i;

    gui_options_default(&o);
    CHECK("gui: light theme", o.dark, 0);
    CHECK("gui: no program", refused(&o), 1);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    check_command("gui: defaults", &o, "ngage-emu run --monitor 2347");

    SDL_strlcpy(o.card, "C:/My games", sizeof o.card);
    o.writable = 1;
    o.scale = 2;
    o.screen = GUI_SCREEN_FIT;
    o.network = GUI_NET_OFF;
    o.gdb = GUI_GDB_WAIT;
    o.adc[12] = 420;
    o.adc[0] = 0;
    o.log = GUI_LOG_TRACE;
    o.dark = 1;
    SDL_strlcpy(o.trace_from, "1000", sizeof o.trace_from);
    check_command("gui: many", &o,
                  "ngage-emu run --scale 2 --lcd-fit --network off --mmc-writable --adc 0 0 --adc 12 420 "
                  "--trace-from 1000 --gdb-wait 2345 --monitor 2347 \"C:/My games\"");

    /* kept and read back */
    text = gui_options_text(&o);
    CHECK("gui: text", text != NULL, 1);
    if (text) {
        gui_options_default(&back);
        gui_options_parse(&back, text);
        CHECK("gui: round trip", memcmp(&o, &back, sizeof o), 0);
        SDL_free(text);
    }
    gui_options_default(&back);
    gui_options_parse(&back, "scale=99\r\nnothing\nunknown=1\nadc12=5000\nadc14=1\nadc6=14\nfresh=1\ngdb=x\ncard=a=b");
    CHECK("gui: bad scale", back.scale, 1);
    CHECK("gui: bad reading", back.adc[12], -1);
    CHECK("gui: reading", back.adc[6], 14);
    CHECK("gui: number", back.fresh, 1);
    CHECK("gui: not a number", back.gdb, GUI_GDB_OFF);
    CHECK("gui: = in a text", strcmp(back.card, "a=b"), 0);

    /* the battery model, which sets the voltage itself */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    o.battery = 1;
    o.battery_charge = 30;
    o.adc[12] = 420;
    check_command("gui: battery", &o,
                  "ngage-emu run --battery \"charge 30 capacity 1020 load auto speed 1\" --monitor 2347");
    o.battery_load = 350;
    check_command("gui: battery load", &o,
                  "ngage-emu run --battery \"charge 30 capacity 1020 load 350 speed 1\" --monitor 2347");
    o.adc[9] = 300;
    o.charger = 1;
    check_command("gui: charger", &o,
                  "ngage-emu run --battery \"charge 30 capacity 1020 load 350 speed 1 charger on\" --monitor 2347");
    o.charger_mv = 4500;
    check_command("gui: another charger", &o,
                  "ngage-emu run --battery \"charge 30 capacity 1020 load 350 speed 1 volts 4.500 limit 800 charger on\" "
                  "--monitor 2347");

    /* faults */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    SDL_strlcpy(o.faults, " cbus uem low;; at 5000 power cut ", sizeof o.faults);
    o.keep_damage = 1;
    check_command("gui: faults", &o,
                  "ngage-emu run --fault \"cbus uem low\" --fault \"at 5000 power cut \" --keep-damage --monitor 2347");
    SDL_strlcpy(o.faults, "cbus uem", sizeof o.faults);
    CHECK("gui: bad fault", refused(&o), 1);

    /* key presses, only without a window */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    SDL_strlcpy(o.presses, " 4300000000 left softkey ;5000000000 5;", sizeof o.presses);
    check_command("gui: presses need headless", &o, "ngage-emu run --monitor 2347");
    o.headless = 1;
    o.scale = 2;
    check_command("gui: presses", &o,
                  "ngage-emu run --headless --press 4300000000 \"left softkey\" --press 5000000000 5 --monitor 2347");
    SDL_strlcpy(o.presses, "5000000000 nokey", sizeof o.presses);
    CHECK("gui: unknown key", refused(&o), 1);
    SDL_strlcpy(o.presses, "menu", sizeof o.presses);
    CHECK("gui: press without a cycle", refused(&o), 1);
    o.presses[0] = 0;
    for (i = 0; i < 33; i++) {
        SDL_strlcat(o.presses, "1 5;", sizeof o.presses);
    }
    CHECK("gui: too many presses", refused(&o), 1);

    /* what ngage-emu refuses */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    o.writable = 1;
    CHECK("gui: writable without a card", refused(&o), 1);
    SDL_strlcpy(o.card, "card", sizeof o.card);
    CHECK("gui: writable card", refused(&o), 0);
    SDL_strlcpy(o.app, "game.app", sizeof o.app);
    CHECK("gui: writable with an application", refused(&o), 1);
    o.writable = 0;
    o.gdb = GUI_GDB_APP;
    CHECK("gui: wait for an .app", refused(&o), 1);
    SDL_strlcpy(o.app, "game.EXE", sizeof o.app);
    CHECK("gui: wait for an .exe", refused(&o), 0);
    o.app[0] = 0;
    o.gdb = GUI_GDB_OFF;
    SDL_strlcpy(o.recognizer, "a.mdl", sizeof o.recognizer);
    CHECK("gui: recognizer alone", refused(&o), 1);
    o.recognizer[0] = 0;
    SDL_strlcpy(o.cycles, "1e9", sizeof o.cycles);
    CHECK("gui: cycles", refused(&o), 1);
    SDL_strlcpy(o.cycles, "010", sizeof o.cycles); /* octal to ngage-emu */
    CHECK("gui: leading zero", refused(&o), 1);
}

/* ---- readings ---- */

static void test_readings(void)
{
    char s[32];
    int ch, raw;
    CHECK("gui: battery", gui_reading_value(12, 650), 4270);
    CHECK("gui: battery back", gui_reading_raw(12, 4270), 650);
    CHECK("gui: charger", gui_reading_value(9, 1), 15);
    CHECK("gui: BSI", gui_reading_value(6, 480), 883);
    CHECK("gui: BSI text", strcmp(gui_reading_text(6, 480, s, (int)sizeof s), "88.3 kOhm"), 0);
    CHECK("gui: temperature", gui_reading_value(1, 288), 302);
    CHECK("gui: temperature 0", gui_reading_value(1, 0), 0);
    CHECK("gui: temperature 1023", gui_reading_value(1, 1023), 0);
    CHECK("gui: no unit", gui_reading_text(2, 5, s, (int)sizeof s)[0], 0);
    for (ch = 0; ch < (int)NG_ADC_CHANNELS; ch++) {
        for (raw = 0; raw <= (int)NG_ADC_MAX; raw += 93) {
            int v = gui_reading_value(ch, raw);
            CHECK("gui: there and back", gui_reading_value(ch, gui_reading_raw(ch, v)), v);
        }
    }
    CHECK("gui: current", gui_current_ma(1437, 795), 117);
    CHECK("gui: current back", gui_current_sample(1437, 117), 795);
}

/* ---- client ---- */

#define RAM_PA  0x0A000000u
#define MEM_LEN 0x100u

/* Lets client and server run until cond, for two seconds at most. */
#define UNTIL(cond)                                    \
    do {                                               \
        Uint64 end_ = SDL_GetTicks() + 2000;           \
        while (!(cond) && SDL_GetTicks() < end_) {     \
            ng_monnet_poll(server, 0, 0);              \
            alive = gui_client_poll(&client) && alive; \
            SDL_Delay(1);                              \
        }                                              \
    } while (0)

static void test_client(void)
{
    static GuiClient client;
    static u8 ram[MEM_LEN];
    static const Uint8 data[3] = { 0xDE, 0xAD, 0x42 };
    NgMachine *m = (NgMachine *)SDL_calloc(1, sizeof *m);
    NgMonNet *server = NULL;
    unsigned serial;
    int port, alive = 1;
    CHECK("gui: machine", m != NULL, 1);
    if (!m) {
        return;
    }
    ng_bus_init(&m->bus);
    ng_bus_map(&m->bus, "ram", RAM_PA, MEM_LEN, ram, 1, 1, 1);
    arm_init(&m->cpu, &m->bus);
    ng_battery_init(&m->battery);
    ng_asic_init(&m->asic, &m->bus, &m->cpu);
    for (port = 23470; port < 23500 && !gui_port_free(port); port++) {
    }

    /* the client may come first */
    gui_client_open(&client, port);
    SDL_Delay(5);
    CHECK("gui: nobody there", gui_client_poll(&client), 1);
    CHECK("gui: no request yet", gui_client_status(&client), 0);
    server = ng_monnet_open(m, port);
    CHECK("gui: server", server != NULL, 1);
    if (!server) {
        SDL_free(m);
        return;
    }
#ifdef SDL_PLATFORM_WINDOWS
    CHECK("gui: port taken", gui_port_free(port), 0);
#endif
    UNTIL(client.state == GUI_CLIENT_ON);
    CHECK("gui: connected", client.state, GUI_CLIENT_ON);

    CHECK("gui: ask status", gui_client_status(&client), 1);
    CHECK("gui: ask registers", gui_client_regs(&client), 1);
    CHECK("gui: ask readings", gui_client_sense(&client), 1);
    UNTIL(client.have_sense);
    CHECK("gui: status", client.have_status && !strcmp(client.run, "running"), 1);
    CHECK("gui: registers", client.have_regs && client.reg[15] == m->cpu.r[15], 1);
    CHECK("gui: reading", client.sense.adc[12], 650);

    /* the new reading stays although an older answer still comes */
    gui_client_sense(&client);
    CHECK("gui: set reading", gui_client_set_adc(&client, 12, 420), 1);
    CHECK("gui: shown at once", client.sense.adc[12], 420);
    UNTIL(client.asked_n == 1);
    CHECK("gui: kept", client.sense.adc[12], 420);
    UNTIL(client.asked_n == 0);
    CHECK("gui: at the phone", m->asic.sense.adc[12], 420);
    gui_client_set_zocus(&client, 1000, 600);
    UNTIL(client.asked_n == 0);
    CHECK("gui: current sample", m->asic.sense.zocus_sample, 600);
    gui_client_sense_default(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: defaults", client.sense.adc[12], 650);

    /* the battery model */
    gui_client_ask_battery(&client);
    CHECK("gui: set battery", gui_client_battery(&client, "charge 40 load 350"), 1);
    CHECK("gui: battery at once", client.battery.on == 1 && client.battery.load_ma == 350.0, 1);
    UNTIL(client.asked_n == 1);
    CHECK("gui: battery kept", client.battery.on, 1);
    UNTIL(client.asked_n == 0);
    CHECK("gui: battery at the phone", m->battery.on == 1 && m->battery.charge == 0.4, 1);
    CHECK("gui: battery's voltage", client.battery.mv > 3700.0 && client.battery.mv < 3800.0, 1);
    gui_client_battery(&client, "charger on volts 5.500");
    UNTIL(client.asked_n == 0);
    CHECK("gui: charger at the phone", m->battery.charger == 1 && m->battery.charger_mv == 5500.0, 1);
    CHECK("gui: charger", client.battery.charger == 1 && client.battery.charger_mv == 5500.0, 1);
    gui_client_battery(&client, "off");
    UNTIL(client.asked_n == 0);
    CHECK("gui: battery off", client.battery.on || m->battery.on, 0);

    /* faults */
    gui_client_fault(&client, "key 5 stuck");
    gui_client_fault(&client, "at 900 sim open");
    UNTIL(client.asked_n == 0);
    CHECK("gui: faults", client.fault_n, 2);
    CHECK("gui: a fault", strcmp(client.fault[0], "key 5 stuck"), 0);
    CHECK("gui: a later fault", strcmp(client.fault[1], "at 900 sim open"), 0);
    CHECK("gui: at the phone, too", m->asic.keys, NG_KEY_BIT(NG_KEY_5));
    gui_client_fault(&client, "remove 0");
    gui_client_faults(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: one left", client.fault_n == 1 && !strcmp(client.fault[0], "at 900 sim open"), 1);
    gui_client_fault(&client, "nonsense");
    UNTIL(client.asked_n == 0);
    CHECK("gui: a refused fault", client.error[0] != 0, 1);
    client.error[0] = 0;
    gui_client_fault(&client, "clear");
    UNTIL(client.asked_n == 0);
    CHECK("gui: no faults", client.fault_n, 0);

    /* memory */
    gui_client_poke(&client, 0, RAM_PA + 1, data, 3);
    serial = client.mem_serial;
    gui_client_mem(&client, 0, RAM_PA + MEM_LEN - 2, 4);
    gui_client_mem(&client, 0, RAM_PA, 8);
    UNTIL(client.mem_serial == serial + 2);
    CHECK("gui: written", client.poked, 3);
    CHECK("gui: in RAM", ram[1] == 0xDE && ram[2] == 0xAD && ram[3] == 0x42, 1);
    CHECK("gui: read", client.mem_len == 8 && client.mem[1] == 0xDE && client.mem[3] == 0x42, 1);
    gui_client_mem(&client, 0, RAM_PA + MEM_LEN - 2, 4);
    UNTIL(client.asked_n == 0);
    CHECK("gui: beyond RAM", client.mem[1] == 0 && client.mem[2] == -1, 1);

    /* pause, a refusal, the end */
    gui_client_pause(&client, 1);
    UNTIL(client.asked_n == 0);
    CHECK("gui: paused", !strcmp(client.run, "paused") && !ng_monnet_runnable(server), 1);
    gui_client_set_adc(&client, 12, 9999);
    UNTIL(client.asked_n == 0);
    CHECK("gui: error", client.error[0] != 0, 1);
    CHECK("gui: still connected", client.state == GUI_CLIENT_ON && alive, 1);
    gui_client_quit(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: quit", ng_monnet_quit(server), 1);
    ng_monnet_close(server);
    for (port = 0; port < 1000 && gui_client_poll(&client); port++) {
        SDL_Delay(1);
    }
    CHECK("gui: end seen", client.state, GUI_CLIENT_OFF);
    gui_client_close(&client);
    SDL_free(m);
}

void test_gui(int *checks, int *failures)
{
    g_checks = checks;
    g_failures = failures;
    test_options();
    test_readings();
    if (!NET_Init()) {
        printf("FAIL gui: %s\n", SDL_GetError());
        (*failures)++;
        return;
    }
    test_client();
    NET_Quit();
}
