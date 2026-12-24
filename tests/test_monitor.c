/* The monitor's protocol (src/frontend/monitor.c) against a machine with
 * a little RAM and a read-only region, and no firmware. */
#include "monitor.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAM_PA  0x0A000000u
#define ROM_PA  0x00000000u
#define MEM_LEN 0x100u

static NgMonitor mon;
static u8 ram[MEM_LEN], rom[MEM_LEN];
static char out[3 * NG_MON_LINE];
static size_t out_len;

static void capture(void *ctx, const char *data, size_t len)
{
    (void)ctx;
    if (out_len + len < sizeof out) {
        memcpy(out + out_len, data, len);
        out_len += len;
    }
    out[out_len] = 0;
}

static const char *say(const char *line)
{
    out_len = 0;
    out[0] = 0;
    ng_mon_input(&mon, line, strlen(line));
    return out;
}

/* Does the answer to line start with want? */
static void check_line(const char *line, const char *want)
{
    CHECK_EQ(line, strncmp(say(line), want, strlen(want)), 0);
}

/* The state of test point j as "points" gives it: a number, -1 for none,
 * -2 when it is missing. */
static long point(unsigned j)
{
    char name[16];
    const char *s;
    snprintf(name, sizeof name, " %u=", j);
    s = strstr(say("points\n"), name);
    if (!s) {
        return -2;
    }
    s += strlen(name);
    return *s == '-' ? -1 : strtol(s, NULL, 10);
}

/* The service manual's test points. */
static void test_points(NgMachine *m)
{
    int i, k, twice = 0, split = 0;
    for (i = 0; i < NG_TESTPOINTS; i++) {
        const NgTestPoint *t = ng_testpoint(i);
        u64 v;
        for (k = 0; k < i; k++) {
            twice += ng_testpoint(k)->j == t->j;
            split += !strcmp(ng_testpoint(k)->group, t->group) && strcmp(ng_testpoint(i - 1)->group, t->group);
        }
        if (t->kind == NG_TP_NONE) {
            CHECK_EQ("points: none has no state, but a reason", !ng_testpoint_read(m, i, &v) && t->high, 1);
        } else {
            CHECK_EQ(t->signal, ng_testpoint_read(m, i, &v), !ng_testpoint_dsp(i));
            CHECK_EQ("points: a count has a unit", t->kind != NG_TP_BUS || t->high, 1);
        }
    }
    CHECK_EQ("points: each once", twice, 0);
    CHECK_EQ("points: groups in one piece", split, 0);
    check_line("points\n", "ok points ticks=0 398=");

    CHECK_EQ("points: battery", point(398), m->asic.sense.adc[NG_ADC_VBAT]);
    CHECK_EQ("points: phone on", point(904), 1);
    m->asic.power_off = 1;
    CHECK_EQ("points: phone off", point(904), 0);
    m->asic.power_off = 0;

    /* GENIO25 as an output, driven high and low */
    m->asic.genio_dir[1] = 0x200u;
    m->asic.genio_latch[1] = 0x200u;
    CHECK_EQ("points: VAUD on", point(901), 1);
    m->asic.genio_latch[1] = 0;
    CHECK_EQ("points: VAUD off", point(901), 0);

    /* the joystick pulls its line low; a key joins its row to its column */
    CHECK_EQ("points: up not pressed", point(181), 1);
    ng_asic_set_keys(&m->asic, NG_KEY_BIT(NG_KEY_UP));
    CHECK_EQ("points: up pressed", point(181), 0);
    ng_asic_set_keys(&m->asic, 0);
    m->asic.port_mode[0][0] = 0x1Fu; /* columns 0-4 driven low, as when idle */
    CHECK_EQ("points: column 2", point(177), 0);
    CHECK_EQ("points: row 3", point(119), 1);
    ng_asic_set_keys(&m->asic, NG_KEY_BIT(NG_KEY_1));
    CHECK_EQ("points: row 3 with 1 held", point(119), 0);
    CHECK_EQ("points: row 4 with 1 held", point(175), 1);
    ng_asic_set_keys(&m->asic, 0);
    m->asic.gpio_input = ~0x80000u;
    CHECK_EQ("points: column 5 driven low", point(116), 0);

    /* clocks and counts */
    CHECK_EQ("points: SIM clock stands", point(405), 0);
    m->asic.sim_pins = NG_SIM_PIN_CLOCK;
    CHECK_EQ("points: SIM clock runs", point(405), NG_SIM_CLK_HZ);
    CHECK_EQ("points: SIM card held", point(406), 0);
    m->asic.lcd_words = 5;
    CHECK_EQ("points: display", point(113), 5);
    CHECK_EQ("points: not the stand-in's", point(560), -1);
    m->adsp_real = 1;
    m->adsp.dac_words = 7;
    CHECK_EQ("points: sound", point(560), 7);
    m->adsp_real = 0;
    m->asic.mmc.bytes_written = 512;
    m->asic.mmc.ext_bytes = 100;
    CHECK_EQ("points: card data at the processor", point(593), 512);
    CHECK_EQ("points: card data at the card", point(914), 612);
    ng_asic_reset(&m->asic);
    CHECK_EQ("points: counts start again", point(914), 0);
}

void test_monitor(void)
{
    NgMachine *m = (NgMachine *)calloc(1, sizeof *m);
    static char big[NG_MON_LINE + 8];
    CHECK_EQ("monitor: machine", m != NULL, 1);
    if (!m) {
        return;
    }
    ng_bus_init(&m->bus);
    ng_bus_map(&m->bus, "ram", RAM_PA, MEM_LEN, ram, 1, 1, 1);
    ng_bus_map(&m->bus, "rom", ROM_PA, MEM_LEN, rom, 0, 1, 1);
    arm_init(&m->cpu, &m->bus);
    ng_asic_init(&m->asic, &m->bus, &m->cpu);
    ng_mon_init(&mon, m, capture, NULL);

    /* no greeting, no service */
    ng_mon_attach(&mon);
    say("POST / HTTP/1.1\r\nstatus\n");
    CHECK_EQ("monitor: HTTP refused", mon.refused, 1);
    CHECK_EQ("monitor: and not answered", out_len, 0);
    ng_mon_attach(&mon);
    check_line("NGMON 1\r\n", "ok ngage-emu\n");

    check_line("status\n", "ok status state=running cycles=0 hz=26000000 ticks=0\n");
    m->cpu.r[1] = 0x1234ABCDu;
    m->cpu.next_pc = 0x50000000u;
    check_line("regs\n", "ok regs 00000000 1234ABCD ");
    CHECK_EQ("monitor: pc", strstr(out, " 50000000 ") != NULL, 1);

    /* memory: the MMU is off, so virtual addresses are physical ones */
    memset(ram, 0, sizeof ram);
    memset(rom, 0x5A, sizeof rom);
    ram[0xFF] = 0xE7;
    check_line("poke p 0A000010 12aBff\n", "ok poke 3\n");
    CHECK_EQ("monitor: poked", ram[0x11], 0xAB);
    check_line("mem p 0A000010 4\n", "ok mem 0A000010 12ABFF00\n");
    check_line("mem v A000010 2\n", "ok mem 0A000010 12AB\n");
    check_line("mem p 0A0000FF 2\n", "ok mem 0A0000FF E7--\n");
    check_line("mem p FFFFFFFF 2\n", "ok mem FFFFFFFF --5A\n"); /* wraps round */
    check_line("poke v 0A0000FE 0102 \n", "ok poke 2\n");
    check_line("poke p 0A0000FE 010203\n", "ok poke 2\n");
    check_line("poke p 0 00\n", "ok poke 0\n");
    CHECK_EQ("monitor: read-only kept", rom[0], 0x5A);
    /* device registers: neither read nor written */
    check_line("mem p 0C150420 2\n", "ok mem 0C150420 ----\n");
    check_line("poke p 0C150420 00\n", "ok poke 0\n");
    check_line("mem p 0A000000 4097\n", "err ");
    check_line("mem x 0A000000 4\n", "err ");
    check_line("mem p 0A000000\n", "err ");
    check_line("mem p -1 4\n", "err ");
    check_line("poke p 0A000000 123\n", "err ");
    check_line("poke p 0A000000 zz\n", "err ");

    /* readings */
    check_line("sense\n", "ok sense adc=0,288,1007,1010,682,5,461,505,328,1,14,0,650,1002 reads=0,0,");
    check_line("adc 12 500\n", "ok sense adc=0,288,1007,1010,682,5,461,505,328,1,14,0,500,1002 ");
    CHECK_EQ("monitor: adc", m->asic.sense.adc[NG_ADC_VBAT], 500);
    check_line("adc 12 1024\n", "err ");
    check_line("adc 14 1\n", "err ");
    check_line("adc 12\n", "err ");
    check_line("zocus 1400 700\n", "ok sense ");
    CHECK_EQ("monitor: zocus", strstr(out, " zocus=1400,700,0\n") != NULL, 1);
    ng_asic_reset(&m->asic);
    CHECK_EQ("monitor: readings stay through a reset", m->asic.sense.adc[NG_ADC_VBAT], 500);
    check_line("sense default\n", "ok sense adc=0,288,1007,1010,682,5,461,505,328,1,14,0,650,1002 ");
    CHECK_EQ("monitor: zocus default", strstr(out, " zocus=1437,795,0\n") != NULL, 1);

    /* the battery model */
    ng_battery_init(&m->battery);
    check_line("battery\n", "ok battery on=0 ");
    check_line("battery charge 50 load 350\n", "ok battery on=1 charge=50.000 capacity=1020 load=350 auto=0 speed=1 open=3");
    check_line("adc 12 500\n", "err ");
    check_line("zocus 1400 700\n", "err ");
    check_line("adc 9 500\n", "err ");
    check_line("battery charger on volts 5.25\n", "ok battery on=1 ");
    CHECK_EQ("monitor: charger", strstr(out, " charger=1 volts=5.25 limit=800 charging=0\n") != NULL, 1);
    check_line("sense default\n", "ok sense ");
    CHECK_EQ("monitor: the battery's reading stays", m->asic.sense.adc[NG_ADC_VBAT] < 520, 1);
    check_line("adc 6 14\n", "ok sense ");
    check_line("sense default\n", "ok sense ");
    check_line("battery charge\n", "err ");
    check_line("battery off\n", "ok battery on=0 ");
    check_line("sense\n", "ok sense adc=0,288,1007,1010,682,5,461,505,328,1,14,0,650,1002 ");

    /* messages with the DSP */
    check_line("msgs 0\n", "ok msgs first=0 next=0\n");
    check_line("msgs 7\n", "ok msgs first=0 next=0\n");
    check_line("msgs\n", "err ");
    check_line("msg 12007CF00004030100A0\n", "err the phone does not listen");
    m->asic.dsp_m2d_msgs = 1;
    check_line("msg 12007CF00003030100A0\n", "err the length");
    check_line("msg 12007CF000\n", "err ");
    check_line("msg 12007CF0000\n", "err ");
    check_line("msg xx007CF00004030100A0\n", "err ");
    m->cpu.cycles = 77;
    check_line("msg 12007CF00004030100a0\n", "ok msg\n");
    check_line("msg 12007CF00005030100A0FF\n", "ok msg\n");
    check_line("msgs 0\n", "ok msgs first=0 next=2 77,0,2,12007CF00004030100A0 77,0,2,12007CF00005030100A0FF\n");
    check_line("msgs 1\n", "ok msgs first=1 next=2 77,0,2,12007CF00005030100A0FF\n");
    {
        int i;
        for (i = 0; i < 400 && !strncmp(say("msg 12007CF00004030100A0\n"), "ok", 2); i++) {
        }
        CHECK_EQ("monitor: the mailbox fills up", i > 30 && i < 50 && strstr(out, "has not taken") != NULL, 1);
        for (i = 0; i < 300; i++) {
            u8 b[NG_PN_BYTES + 20] = { 0 };
            ng_pnlog_add(&mon.pn, NG_PN_TO_PHONE, 1, 1, b, sizeof b);
        }
        check_line("msgs 5\n", "ok msgs first=");
        CHECK_EQ("monitor: old ones are gone", atoi(out + 14), (int)mon.pn.next - (int)NG_PN_MSGS);
        CHECK_EQ("monitor: as many as fit", atoi(strstr(out, "next=") + 5) - atoi(out + 14) > 10 && out_len < NG_MON_LINE, 1);
    }

    /* the signal */
    check_line("level\n", "ok level -60\n");
    check_line("level -101\n", "ok level -101\n");
    ng_asic_reset(&m->asic);
    check_line("level\n", "ok level -101\n");
    check_line("level 60\n", "err ");
    check_line("level -46\n", "err ");
    check_line("level -111\n", "err ");
    CHECK_EQ("monitor: still recorded after a reset", m->asic.pn_log == &mon.pn, 1);

    test_points(m);

    /* running and not */
    check_line("pause\n", "ok status state=paused ");
    CHECK_EQ("monitor: paused", mon.paused, 1);
    mon.debugger = 1;
    check_line("status\n", "ok status state=debugger ");
    mon.stopped = 1;
    check_line("status\n", "ok status state=stopped ");
    check_line("run\n", "ok status ");
    CHECK_EQ("monitor: runs", mon.paused, 0);
    say("pause\n");
    ng_mon_detach(&mon);
    CHECK_EQ("monitor: runs on without its client", mon.paused, 0);

    /* lines in pieces, several at once, and what is no command */
    say("NGMON 1\nsta");
    check_line("tus\nregs\n", "ok status ");
    CHECK_EQ("monitor: two answers", strstr(out, "\nok regs ") != NULL, 1);
    check_line("\n", "err ");
    check_line("nonsense\n", "err ");
    check_line("a b c d e f\n", "err ");
    CHECK_EQ("monitor: no quit yet", mon.quit, 0);
    check_line("quit\n", "ok quit\n");
    CHECK_EQ("monitor: quit", mon.quit, 1);

    /* a longest poke fits a line, a longer line ends the connection */
    memset(big, 'A', sizeof big - 1);
    say(big);
    CHECK_EQ("monitor: endless line refused", mon.refused, 1);
    free(m);
}
