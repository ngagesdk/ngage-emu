/* The front-end's options, readings and monitor client (src/gui), the
 * client against the emulator's own monitor server on 127.0.0.1. */
#include "client.h"
#include "host.h"
#include "monnet.h"
#include "msgname.h"
#include "options.h"
#include "readings.h"

#include <stdio.h>
#include <stdlib.h>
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
    gui_options_parse(&back, "scale=99\r\nnothing\nunknown=1\nadc12=5000\nadc14=1\nadc6=14\nfresh=1\nadsp_firmware=0\ngdb=x\ncard=a=b");
    CHECK("gui: bad scale", back.scale, 1);
    CHECK("gui: bad reading", back.adc[12], -1);
    CHECK("gui: reading", back.adc[6], 14);
    CHECK("gui: number", back.fresh, 1);
    CHECK("gui: the audio DSP's firmware runs, whatever older files say", back.adsp_stand_in, 0);
    CHECK("gui: not a number", back.gdb, GUI_GDB_OFF);
    CHECK("gui: = in a text", strcmp(back.card, "a=b"), 0);

    /* the audio DSP's stand-in */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    o.adsp_stand_in = 1;
    check_command("gui: stand-in for the audio DSP", &o, "ngage-emu run --adsp-stand-in --monitor 2347");

    /* the cellular DSP's program */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    o.cdsp_firmware = 1;
    check_command("gui: the cellular DSP's own program", &o, "ngage-emu run --cdsp-firmware --monitor 2347");

    /* the interpreter */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    o.interpreter = 1;
    check_command("gui: interpreter", &o, "ngage-emu run --interpreter --monitor 2347");

    /* another CPU speed */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    SDL_strlcpy(o.cpu_mhz, "149.5", sizeof o.cpu_mhz);
    check_command("gui: CPU speed", &o, "ngage-emu run --cpu-mhz 149.5 --monitor 2347");
    SDL_strlcpy(o.cpu_mhz, "20", sizeof o.cpu_mhz);
    CHECK("gui: CPU speed too low", refused(&o), 1);
    SDL_strlcpy(o.cpu_mhz, "156x", sizeof o.cpu_mhz);
    CHECK("gui: CPU speed no number", refused(&o), 1);

    /* the battery model, which sets the voltage itself */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    o.battery = 1;
    o.battery_charge = 30;
    o.adc[12] = 420;
    check_command("gui: battery", &o,
                  "ngage-emu run --battery \"charge 30 load auto speed 1\" --monitor 2347");
    o.battery_load = 350;
    check_command("gui: battery load", &o,
                  "ngage-emu run --battery \"charge 30 load 350 speed 1\" --monitor 2347");
    o.adc[9] = 300;
    o.charger = 1;
    check_command("gui: charger", &o,
                  "ngage-emu run --battery \"charge 30 load 350 speed 1 charger on\" --monitor 2347");
    o.charger_mv = 4500;
    check_command("gui: another charger", &o,
                  "ngage-emu run --battery \"charge 30 load 350 speed 1 volts 4.500 limit 800 charger on\" "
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

    /* Linux instead of a firmware: the one next to the program, or another */
    gui_options_default(&o);
    SDL_strlcpy(o.emulator, "ngage-emu", sizeof o.emulator);
    SDL_strlcpy(o.linux_image, "other.bin", sizeof o.linux_image);
    check_command("gui: a firmware, not Linux", &o, "ngage-emu run --monitor 2347");
    o.run_linux = 1;
    check_command("gui: another Linux", &o, "ngage-emu run --linux other.bin --monitor 2347");
    o.linux_image[0] = 0;
    check_command("gui: Linux", &o, "ngage-emu run --linux nglinux.bin --monitor 2347");
    SDL_strlcpy(o.emulator, "C:\\a b/bin\\ngage-emu.exe", sizeof o.emulator);
    check_command("gui: Linux next to the program", &o,
                  "\"C:\\a b/bin\\ngage-emu.exe\" run --linux \"C:\\a b/bin\\nglinux.bin\" --monitor 2347");
    SDL_strlcpy(o.app, "game.app", sizeof o.app);
    CHECK("gui: Linux with an application", refused(&o), 1);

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
    for (i = 0; i < NG_HOST_PRESSES + 1; i++) {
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

/* The least that tasks.c takes for a kernel. */
static void map_tasks(NgMachine *m)
{
    static u8 data[0x7000];
    static const u32 set[][2] = {
        { 0x398, 0x1000 }, { 0x39C, 0x1020 }, { 0x3A0, 0x1040 }, { 0x6740, 0x1400 }, /* globals */
        { 0x1010, 0x1080 },
        { 0x1030, 0x1084 },
        { 0x1050, 0x1088 }, /* slots */
        { 0x1080, 0x1200 },
        { 0x1084, 0x1400 }, /* a process, a thread */
        { 0x120C, 0x1000 },
        { 0x1210, 0x1100 },
        { 0x140C, 0x1020 },
        { 0x1418, 0x1200 }
    };
    static const char name[] = "A, b";
    int i, k;
    for (i = 0; i < (int)SDL_arraysize(set); i++) {
        for (k = 0; k < 4; k++) {
            data[set[i][0] + (u32)k] = (u8)((0x80000000u + set[i][1]) >> (8 * k));
        }
    }
    data[0x1008] = data[0x1028] = data[0x1048] = 1;
    data[0x1200 + 0x78] = 7;
    data[0x1400 + 0x98] = 8;
    data[0x1400 + 0xFC] = NG_TASK_RUNNING;
    memset(data + 0x1400 + 0x10C, 0xFF, 4);
    data[0x1400 + 0x10C] = (u8)-30;
    data[0x1100] = 4;
    for (i = 0; i < 4; i++) {
        data[0x1104 + 2 * i] = (u8)name[i];
    }
    ng_bus_map(&m->bus, "kdata", 0x80000000u, sizeof data, data, 1, 1, 1);
}

static void test_client(void)
{
    static GuiClient client;
    static GuiMsgs msgs;
    static const Uint8 message[10] = { 0x12, 0x00, 0x7C, 0xF0, 0xFF, 0xFF, 0x03, 0x01, 0x00, 0xA0 }, big[NG_PN_BYTES] = { 0x12 };
    int i;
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
    m->model = ng_model(NG_MODEL_NEM4);
    ng_battery_init(&m->battery, ng_model(NG_MODEL_NEM4));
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

    /* tasks: none, then a kernel's lists with one process and its thread */
    CHECK("gui: ask tasks", gui_client_tasks(&client), 1);
    UNTIL(client.asked_n == 0);
    CHECK("gui: no tasks", client.have_tasks && !client.tasks.n, 1);
    map_tasks(m);
    gui_client_tasks(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: tasks", client.tasks.n, 2);
    CHECK("gui: a process", client.tasks.task[0].state == NG_TASK_PROCESS && client.tasks.task[0].id == 7 && !strcmp(client.tasks.task[0].name, "A, b"), 1);
    CHECK("gui: its thread", client.tasks.task[1].state == NG_TASK_RUNNING && client.tasks.task[1].id == 8 && client.tasks.task[1].current, 1);
    CHECK("gui: thread without name or memory", !client.tasks.task[1].name[0] && client.tasks.task[1].bytes == -1, 1);
    CHECK("gui: thread's priority", client.tasks.task[1].priority, -30);
    CHECK("gui: no share of the CPU without counts", client.task_cpu[0] < 0.0f && client.task_cpu[1] < 0.0f, 1);

    /* messages with the radio side */
    client.msgs = &msgs;
    gui_client_msgs(&client);
    gui_client_ask_level(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: no messages", msgs.n, 0);
    CHECK("gui: level", client.have_level && client.level == -60, 1);
    CHECK("gui: too short", gui_client_send(&client, message, 5), 0);
    gui_client_send(&client, message, (int)sizeof message);
    UNTIL(client.asked_n == 0);
    CHECK("gui: nobody listens", client.error[0] != 0, 1);
    client.error[0] = 0;
    m->asic.dsp_m2d_msgs = 1;
    gui_client_send(&client, message, (int)sizeof message);
    gui_client_level(&client, -99);
    CHECK("gui: level at once", client.level, -99);
    gui_client_msgs(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: level set", ng_cell_level(&m->asic.cell), -99);
    CHECK("gui: message", msgs.n == 1 && msgs.msg[0].way == NG_PN_PUT_IN && msgs.msg[0].n == sizeof message, 1);
    CHECK("gui: its length made right", msgs.msg[0].data[5], sizeof message - NG_PN_HEAD);
    for (i = 0; i < 200; i++) {
        ng_pnlog_add(m->asic.pn_log, NG_PN_FROM_PHONE, 1, 1, big, sizeof big);
    }
    gui_client_msgs(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: more than fit in a line", msgs.n == 201 && msgs.lost == 0 && client.msg_next == 201, 1);
    for (i = 0; i < 300; i++) {
        ng_pnlog_add(m->asic.pn_log, NG_PN_FROM_PHONE, 1, 1, big, sizeof big);
    }
    gui_client_msgs(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: missed ones", msgs.lost, 300 - NG_PN_MSGS);

    /* test points */
    gui_client_points(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: test points", client.have_points, 1);
    for (i = 0; ng_testpoint(i)->j != 113; i++) {
    }
    CHECK("gui: a quiet one", client.point[i].known && client.point[i].rate == 0.0, 1);
    m->asic.lcd_words += 1000;
    m->asic.clock32k += 32768;
    gui_client_points(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: its rate", client.point[i].value == 1000 && client.point[i].rate == 1000.0, 1);
    m->asic.lcd_words = 3; /* the phone has started again */
    gui_client_points(&client);
    UNTIL(client.asked_n == 0);
    CHECK("gui: its rate starts again", client.point[i].value == 3 && client.point[i].rate == 0.0, 1);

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

static void named(const char *hex, int from_phone, const char *want, int routine)
{
    u8 b[64];
    char name[128];
    int n = 0;
    for (; hex[0]; hex += 2) {
        char two[3] = { hex[0], hex[1], 0 };
        b[n++] = (u8)strtoul(two, NULL, 16);
    }
    gui_msg_name(b, n, from_phone, name, sizeof name);
    if (strcmp(name, want) != 0) {
        printf("name: \"%s\", want \"%s\"\n", name, want);
    }
    CHECK(want, strcmp(name, want), 0);
    CHECK(want, gui_msg_routine(b, n, from_phone), routine);
}

/* Messages of a run of the phone, and what they are. */
static void test_names(void)
{
    char name[128];
    u8 b[64] = { 0x12, 0x00, 0x7C, 0xF0 };
    int id, way, n, empty = 0;
    named("00007CD000020400", 0, "Registers with the phone", 0);
    named("127C00D000020500", 1, "Registration accepted", 0);
    named("12007CF000050301008680", 0, "Asks for a block to send", 0);
    named("127C00F000A80103005601000000FFFFFFFF", 1, "Synchronise to carrier 0", 0);
    named("12007CF00012030100804000000014E1000000004C023E00", 0, "Synchronised to carrier 0", 0);
    named("127C00F0003801030002041303000000005050000000", 1, "Cell set-up: broadcast channel", 0);
    named("12007CF00025030100806013000014E2000000001506210001F02B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B", 0, "Paging channel: paging request 1", 1);
    named("12007CF00025030100806013000014E2000000001506210109F02B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B", 0, "Paging channel: paging request 1", 0);
    named("12007CF00025030100805013000014ED0000000059061A0000000000000000000000000000000000000000", 0, "Broadcast: system information 2", 1);
    named("12007CF00025030100805013000015860000000001060080005858EF802B2B2B2B2B2B2B2B2B2B2B2B2B2B", 0, "Broadcast: system information 13", 1);
    named("12007CF0000C030100A00000C4C400000000", 0, "Signal level -60 dBm", 1);
    named("127C00F0000C0103000C0000006A00000000", 1, "Send an access burst, value 00", 0);
    named("12007CF00008030100840000165A", 0, "Access burst sent, value 00", 0);
    named("12007CF000250301008060130000165C000000002D063F004160000921632B2B2B2B2B2B2B2B2B2B2B2B2B", 0, "Paging channel: immediate assignment", 0);
    named("127C00F000200103001B00800000013F4905087000F110FFFE330809101010325476982B2B00", 1, "To the network: link set-up (SABM), location updating request", 0);
    named("12007CF00025030100808013000016B60000000001734905087000F110FFFE330809101010325476982B2B", 0, "From the network: acknowledged (UA), location updating request", 0);
    named("12007CF00025030100808013000016E90000000003001D050200F11000012B2B2B2B2B2B2B2B2B2B2B2B2B", 0, "From the network: location updating accept", 0);
    named("12007CF000250301008080130000171C0000000003020D060D002B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B", 0, "From the network: channel release", 0);
    named("127C00F000200103001B008000000103012B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B2B00", 1, "To the network: nothing to send", 0);
    named("127C00F3001A0129000000E15FFF1B800000", 1, "Tone on, 1760 Hz", 0);
    named("127C00F3001A0129000100000507002200", 1, "Volume 5, 7", 0);
    named("127C00F20006013600035555", 1, "(not known)", 0);
    /* nothing reads past a message cut short */
    for (id = 0; id < 256; id++) {
        for (way = 0; way < 2; way++) {
            for (n = 0; n < 64; n++) {
                u8 *cut = (u8 *)malloc((size_t)n + 1);
                b[9] = (u8)id;
                b[10] = (u8)(n * 16);
                memcpy(cut, b, (size_t)n);
                gui_msg_name(cut, n, way, name, sizeof name);
                empty += !name[0];
                free(cut);
            }
        }
    }
    CHECK("gui: always a name", empty, 0);
}

void test_gui(int *checks, int *failures)
{
    g_checks = checks;
    g_failures = failures;
    test_options();
    test_readings();
    test_names();
    if (!NET_Init()) {
        printf("FAIL gui: %s\n", SDL_GetError());
        (*failures)++;
        return;
    }
    test_client();
    NET_Quit();
}
