/* Fuzzing with libFuzzer: whatever a file, the network, a debugger or a
 * program in the phone sends, the emulator must neither touch memory that is
 * not its own nor hang.
 *
 * Which part is tried is in the environment variable NGFUZZ, a name of the
 * table at the end. docs/BUILD.md says how to build and run it. */
#include "fuzz.h"

#include "adsp.h"
#include "arm915t.h"
#include "asic.h"
#include "atcmd.h"
#include "bus.h"
#include "c5509.h"
#include "card.h"
#include "ecp.h"
#include "fatimg.h"
#include "gdbstub.h"
#include "log.h"
#include "machine.h"
#include "monitor.h"
#include "nokiafw.h"
#include "romimage.h"
#include "simcard.h"
#include "zipread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) ((u32)(sizeof(a) / sizeof *(a)))

int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const u8 *data, size_t size);

const u8 *fz_p;
size_t fz_n;

static NgBus bus;
static ArmCpu cpu;
static const u8 cid[16] = { 1 };

u32 fz8(void)
{
    if (!fz_n) {
        return 0;
    }
    fz_n--;
    return *fz_p++;
}

u32 fz16(void)
{
    u32 v = fz8();
    return v | fz8() << 8;
}

u32 fz32(void)
{
    u32 v = fz16();
    return v | fz16() << 16;
}

static void *need(size_t n)
{
    void *p = calloc(1, n);
    if (!p) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    return p;
}

/* Reads what the emulator sends, so that bytes it does not own are found. */
static void take(void *ctx, const u8 *data, size_t n)
{
    static volatile u8 seen;
    (void)ctx;
    while (n--) {
        seen ^= data[n];
    }
}

static void take_text(void *ctx, const char *data, size_t n) { take(ctx, (const u8 *)data, n); }

/* --- files --------------------------------------------------------------- */

#define CARD_SECTORS 16384u

static int read_entry(void *ctx, const NgFatEntry *e)
{
    (void)ng_card_path_ok(e->path);
    if (!e->is_dir) {
        u8 *out = (u8 *)need(e->size ? e->size : 1u);
        ng_fat_read((const NgFat *)ctx, e, out);
        free(out);
    }
    return 1;
}

/* A memory card as the phone may leave it: a sound one with bytes changed in
 * its boot sector, FAT and folders. */
static void fuzz_fat(void)
{
    static u8 *sound, *img;
    static NgFat made;
    static u32 changed[4096];
    u32 n = 0;
    NgFat f;
    if (!sound) {
        int i;
        sound = (u8 *)need((size_t)CARD_SECTORS * NG_FAT_SECTOR);
        img = (u8 *)need((size_t)CARD_SECTORS * NG_FAT_SECTOR);
        ng_fat_format(&made, sound, CARD_SECTORS, "FUZZ");
        ng_fat_mkdir(&made, "Aaaa/Bbbb/Cccc");
        for (i = 0; i < 30; i++) {
            char name[64];
            snprintf(name, sizeof name, "Aaaa/Long file name %d.dat", i);
            ng_fat_write(&made, name, (const u8 *)name, sizeof name);
        }
        memcpy(img, sound, (size_t)CARD_SECTORS * NG_FAT_SECTOR);
    }
    while (fz_n >= 4 && n < COUNT(changed)) {
        u32 op = fz8(), at;
        switch (op & 3u) {
        case 0:
            at = (op & 4u ? 0x1BEu : made.part * NG_FAT_SECTOR) + fz8() % 64u;
            break;
        case 1:
            at = made.fat * NG_FAT_SECTOR + fz16() % 256u;
            break;
        case 2:
            at = made.root * NG_FAT_SECTOR + fz16() % 1024u;
            break;
        default:
            at = made.data * NG_FAT_SECTOR + fz16() % 8192u;
            break;
        }
        img[at] = (u8)fz8();
        changed[n++] = at;
    }
    if (ng_fat_open(&f, img, CARD_SECTORS)) {
        ng_fat_walk(&f, read_entry, &f);
    }
    while (n--) {
        img[changed[n]] = sound[changed[n]];
    }
}

static void fuzz_zip(void)
{
    static u8 out[1u << 20];
    NgZip z;
    NgZipEntry e;
    u32 pos = 0;
    ng_inflate(fz_p, fz_n, out, 1000);
    if (ng_zip_open(&z, fz_p, fz_n)) {
        while (ng_zip_next(&z, &pos, &e)) {
            (void)ng_card_path_ok(e.name);
            if (e.usize <= sizeof out) {
                ng_zip_extract(&z, &e, out);
            }
        }
    }
}

/* The firmware files, and a protected game's own. */
static void fuzz_firmware(void)
{
    static u8 *image, *module;
    NgFwInfo fw;
    NgAdspInfo adsp;
    NgRomInfo rom;
    char err[160];
    if (!image) {
        image = (u8 *)need(NG_FLASH_IMAGE_SIZE);
        module = (u8 *)need(NG_BT_FW_MAX);
    }
    if (ng_fw_check(fz_p, fz_n, &fw, err, (int)sizeof err)) {
        ng_fw_apply(fz_p, fz_n, fw.hw ? fw.hw : ng_model(NG_MODEL_NEM4), image);
        ng_fw_bt_firmware(fz_p, fz_n, module);
    }
    ng_adsp_check(fz_p, fz_n, &adsp, err, (int)sizeof err);
    ng_rom_parse(fz_p, fz_n, &rom, err, sizeof err);
    if (fz_n > 40) {
        u8 plain[16], token[NG_ECP_TOKEN];
        size_t k = fz8();
        k = k < fz_n ? k : fz_n;
        if (ng_ecp_decrypt(fz_p, k, fz_p + k, fz_n - k, plain, err, (int)sizeof err)) {
            ng_ecp_affine(plain, token, err, (int)sizeof err);
        }
    }
}

/* --- links ---------------------------------------------------------------- */

#define RAM_SIZE 0x10000u

/* A CPU with a little RAM at address 0. */
static u8 *small_machine(void)
{
    static u8 *ram;
    if (!ram) {
        ram = (u8 *)need(RAM_SIZE);
    }
    memset(ram, 0, RAM_SIZE);
    ng_bus_init(&bus);
    ng_bus_map(&bus, "ram", 0, RAM_SIZE, ram, 1, 1, 1);
    arm_init(&cpu, &bus);
    return ram;
}

/* The debugger's packets, one to a line, given their checksums. */
static void fuzz_gdb(void)
{
    static GdbStub g;
    small_machine();
    gdb_init(&g, &cpu, take, NULL);
    gdb_attach(&g);
    while (fz_n) {
        char frame[2100];
        size_t n = 1;
        unsigned sum = 0;
        frame[0] = '$';
        while (fz_n && n < 2048) {
            u8 c = (u8)fz8();
            if (c == '\n') {
                break;
            }
            frame[n++] = (char)c;
            sum += c;
        }
        snprintf(frame + n, 4, "#%02x", sum & 0xFFu);
        gdb_input(&g, (const u8 *)frame, n + 3);
        if (gdb_runnable(&g)) {
            ArmStop s = arm_run(&cpu, 200);
            if (s != ARM_STOP_BUDGET) {
                gdb_stopped(&g, s);
            } else {
                gdb_input(&g, (const u8 *)"\003", 1);
            }
            if (!g.attached) {
                gdb_attach(&g);
            }
        }
    }
}

static void fuzz_monitor(void)
{
    static NgMachine *m;
    static NgMonitor mon;
    static u8 *ram;
    if (!m) {
        m = (NgMachine *)need(sizeof *m);
        ram = (u8 *)need(RAM_SIZE);
        ng_bus_init(&m->bus);
        ng_bus_map(&m->bus, "ram", 0x0A000000u, RAM_SIZE, ram, 1, 1, 1);
        arm_init(&m->cpu, &m->bus);
        ng_asic_init(&m->asic, &m->bus, &m->cpu);
        m->model = m->asic.model = ng_model(NG_MODEL_NEM4);
    }
    ng_mon_init(&mon, m, take_text, NULL);
    ng_mon_attach(&mon);
    ng_mon_input(&mon, "NGMON 1\n", 8);
    while (fz_n) {
        size_t n = fz8() + 1u;
        n = n < fz_n ? n : fz_n;
        ng_mon_input(&mon, (const char *)fz_p, n);
        fz_p += n;
        fz_n -= n;
    }
    ng_mon_input(&mon, "\n", 1);
    ng_mon_detach(&mon);
}

static int modem_read(void *ctx, void *buf, int cap, int timeout_ms)
{
    size_t n = fz8() % ((u32)cap + 1u);
    (void)ctx;
    (void)timeout_ms;
    n = n < fz_n ? n : fz_n;
    memcpy(buf, fz_p, n);
    fz_p += n;
    fz_n -= n;
    return (int)n;
}

static int modem_write(void *ctx, const void *buf, int n)
{
    take(ctx, (const u8 *)buf, (size_t)n);
    return n;
}

static void fuzz_modem(void)
{
    NgAtLink link;
    NgAtConsole console;
    NgModemInfo info;
    char err[100], line[300];
    u32 i;
    link.ctx = NULL;
    link.read = modem_read;
    link.write = modem_write;
    ng_at_identify(&link, &info, err, (int)sizeof err);
    for (i = 0; i + 1 < sizeof line && fz_n; i++) {
        line[i] = (char)fz8();
    }
    line[i] = 0;
    ng_at_harmless(line);
    ng_at_console_init(&console, &link);
    ng_at_console_send(&console, line);
    while (fz_n) {
        ng_at_console_poll(&console, 1);
    }
}

/* --- what a program in the phone does ------------------------------------- */

static void fuzz_arm(void)
{
    size_t n = fz_n < RAM_SIZE / 2u ? fz_n : RAM_SIZE / 2u;
    u8 *ram = small_machine();
    int i;
    memcpy(ram, fz_p, n);
    arm_set_cpsr(&cpu, n && (fz_p[n - 1] & 1u) ? 0xF3u : 0xD3u); /* Thumb or ARM */
    for (i = 0; i < 40; i++) {
        cpu.stop = ARM_STOP_NONE;
        arm_run(&cpu, 100);
    }
}

static void fuzz_sim(void)
{
    NgSimCard sim;
    ng_simcard_init(&sim, NULL, NULL);
    while (fz_n) {
        u8 *out = (u8 *)need(NG_SIM_MAX_OUT);
        ng_simcard_byte(&sim, (u8)fz8(), out);
        free(out);
    }
}

/* A message for the cellular DSP, put in its mailbox as ENOS does. */
static void send_dsp(u32 op)
{
    static const u8 resource[] = { 0xF0, 0xFD, 0xE8, 0xF3, 0xF2, 0xEF, 0x82 };
    u8 f[190] = { 0x12 };
    u32 n = 6u + fz8() % 180u, i, w = ng_bus_read(&bus, NG_MDI_PA + 0x3E8u, 2, NULL);
    f[3] = op & 16u ? (u8)fz8() : resource[fz8() % COUNT(resource)];
    f[5] = (u8)(n - 6u);
    for (i = 6; i < n; i++) {
        f[i] = (u8)fz8();
    }
    if ((op & 32u) && n > 9u) {
        f[7] = 1;
        f[8] = 0;
    }
    for (i = 0; i < n && w < 250u; i += 2) {
        ng_bus_write(&bus, NG_MDI_PA + 2u * w, (u32)f[i] << 8 | f[i + 1], 2, NULL);
        w = (w + 1u) % 250u;
    }
    ng_bus_write(&bus, NG_MDI_PA + 0x3E8u, w, 2, NULL);
}

/* Register accesses, with time going on between them. */
static void fuzz_asic(void)
{
    static const u32 block[] = {
        0x0C120000u, 0x0C120300u, 0x0C120400u, 0x0C120A00u, 0x0C120C00u, 0x0C140000u, 0x0C148000u,
        0x0C149000u, 0x0C150000u, 0x0C150100u, 0x0C150200u, 0x0C1503E0u, 0x0C150400u, 0x0C150420u,
        0x0C150500u, 0x0C150800u, 0x0C150900u, 0x0C150A00u, 0x0C150B00u, 0x0C151000u, 0x0C160000u,
        0x08000000u, 0x0C000000u, 0x0C010000u, 0x0C100000u, 0x0DE00000u
    };
    static NgAsic *a;
    static u8 *ram;
    u8 *card = (u8 *)need(1024u * 512u);
    u32 step, i;
    if (!a) {
        a = (NgAsic *)need(sizeof *a);
        ram = (u8 *)need(0x100000);
    }
    ng_bus_init(&bus);
    ng_bus_map(&bus, "sdram", 0x0A000000u, 0x100000, ram, 1, 1, 1);
    arm_init(&cpu, &bus);
    ng_asic_init(a, &bus, &cpu);
    cpu.cycles = 0;
    ng_asic_reset(a);
    ng_mmc_insert(&a->mmc, card, 1024, cid, 0);
    for (step = 0; fz_n && step < 3000; step++) {
        u32 op = fz8();
        cpu.stop = ARM_STOP_NONE;
        cpu.insn_cycles = 0;
        switch (op & 15u) {
        case 0:
        case 1:
        case 2:
        case 3:
        case 4:
        {
            u32 at = block[fz8() % COUNT(block)] + (fz16() & (op & 16u ? 0xFFFu : 0xFEu));
            u32 v = op & 32u ? fz32() : fz16();
            int size = op & 64u ? 2 : op & 128u ? 4
                                                : 1;
            if (at >= 0x0C120300u && at < 0x0C120600u) {
                v &= 0xFFFFu; /* a DMA count of 2^32 takes its time, no more */
            }
            ng_bus_write(&bus, at & ~(u32)(size - 1), v, size, NULL);
            break;
        }
        case 5:
        {
            u32 at = block[fz8() % COUNT(block)] + (fz16() & 0xFFFu);
            int size = op & 64u ? 2 : 4;
            (void)ng_bus_read(&bus, at & ~(u32)(size - 1), size, NULL);
            break;
        }
        case 6:
            cpu.cycles += fz16();
            break;
        case 7:
        case 8:
        {
            u64 next = ng_asic_next_event(a);
            if (next > cpu.cycles && next < cpu.cycles + 100000000u) {
                cpu.cycles = next;
            }
            break;
        }
        case 9:
        case 10:
            send_dsp(op);
            cpu.cycles += 100;
            break;
        case 11: /* a register of the UEM, over its serial bus */
            ng_bus_write(&bus, 0x0C150420u, op & 16u ? 7 : 15, 2, NULL);
            ng_bus_write(&bus, 0x0C150422u, fz8() & 0x7Fu, 2, NULL);
            ng_bus_write(&bus, 0x0C150426u, fz16(), 2, NULL);
            cpu.cycles += 50000;
            break;
        case 12:
            a->grp_en[fz8() % NG_IRQ_GROUPS] = (u16)fz16();
            break;
        case 13:
            ng_asic_set_keys(a, fz32());
            break;
        case 14:
        {
            u8 p[256], out[NG_GPRS_BLOCK], cs;
            u32 n = fz8();
            for (i = 0; i < n; i++) {
                p[i] = (u8)fz8();
            }
            if (!(op & 16u)) {
                ng_asic_fbus_put(a, p, n);
            } else if (op & 32u) {
                ng_gprs_uplink(&a->cell.gprs, p, n);
            } else {
                ng_gprs_ip_in(&a->cell.gprs, p, n);
                for (i = 0; i < 8; i++) {
                    ng_gprs_downlink(&a->cell.gprs, fz16(), out, &cs);
                }
            }
            break;
        }
        default:
        {
            u8 c;
            u64 at;
            a->sim_on = a->sim_on || (op & 16u);
            while (ng_asic_link_take(a, cpu.cycles, &c, &at)) {
            }
            ng_asic_link_put(a, (u8)fz8());
            break;
        }
        }
        ng_asic_advance(a, cpu.cycles);
    }
    free(card);
}

/* The audio DSP running the bytes as its firmware. */
static void fuzz_dsp(void)
{
    static NgAdsp *d;
    static u8 *flash;
    static const u8 reset[4] = { 0x00, 0x00, 0x10, 0x00 };
    const u32 words = (u32)(fz_n < 0x4000u ? fz_n : 0x4000u) / 2u;
    u8 *at, *card = (u8 *)need(1024u * 512u);
    char err[160], text[64];
    NgMmc mmc;
    int i;
    if (!d) {
        d = (NgAdsp *)need(sizeof *d);
        flash = (u8 *)need(NG_ADSP_FLASH_SIZE);
        memset(flash, 0xFF, NG_ADSP_FLASH_SIZE);
    }
    /* the load table: the reset vector, then the code at word 800h */
    at = flash + NG_ADSP_TABLE;
    memset(at, 0, 20);
    at[3] = 0x80;
    at[7] = 2;
    memcpy(at + 8, reset, sizeof reset);
    at[14] = 0x08;
    at[18] = (u8)(words >> 8);
    at[19] = (u8)words;
    memcpy(at + 20, fz_p, 2u * words);
    memset(at + 20 + 2u * words, 0xFF, 8);
    if (ng_adsp_load(d, flash, NG_ADSP_FLASH_SIZE) && ng_adsp_boot(d, err, (int)sizeof err)) {
        ng_mmc_reset(&mmc);
        ng_mmc_insert(&mmc, card, 1024, cid, 0);
        d->card = &mmc;
        c55x_disasm(&d->cpu, 0x1000, text, (int)sizeof text);
        c55x_disasm(&d->cpu, 0x1002, text, 20);
        for (i = 0; i < 20; i++) {
            C55xStop s = ng_adsp_run(d, 200);
            s16 sound[64];
            u8 c;
            ng_adsp_audio(d, sound, 64);
            while (ng_adsp_link_take(d, &c)) {
            }
            ng_adsp_link_send(d, (u8)i, d->cpu.cycles);
            if (s != C55X_STOP_BUDGET) {
                break;
            }
        }
        d->card = NULL;
    }
    ng_adsp_free(d);
    free(card);
}

/* The audio DSP's peripherals. */
static void fuzz_c5509(void)
{
    static const u16 block[] = { 0x0C00, 0x0C20, 0x0C40, 0x0E00, 0x1000, 0x1C00, 0x2400, 0x2800, 0x2C00, 0x3000,
                                 0x3400, 0x3C00, 0x4000, 0x4800, 0x4C00, 0x5000, 0x5800, 0x6C00, 0x7400 };
    static NgC5509 *p;
    u64 now = 0;
    u32 step;
    char why[160];
    if (!p) {
        p = (NgC5509 *)need(sizeof *p);
    }
    c5509_reset(p);
    for (step = 0; fz_n && step < 2000; step++) {
        u32 op = fz8(), word;
        u16 reg = (u16)(block[fz8() % COUNT(block)] + (op & 16u ? fz8() : fz8() % 32u)), v;
        int port, slot;
        if (op & 1u) {
            c5509_write(p, reg, (u16)fz16(), now, why, (int)sizeof why);
        } else if (op & 2u) {
            c5509_read(p, reg, now, &v, why, (int)sizeof why);
        } else if (op & 4u) {
            c5509_mcbsp_take(p, &port, &word, &slot);
            c5509_mcbsp_receive(p, (int)(op >> 7), now, (u16)fz16());
        } else {
            c5509_mcbsp_frames(p, (int)(op >> 7), 12000000, fz16(), now);
        }
        now += op & 8u ? fz16() : fz8();
        c5509_sync(p, now);
        (void)c5509_take_irqs(p);
    }
}

/* --- the fuzzer's side ---------------------------------------------------- */

static const FuzzTarget target[] = {
    { "fat", fuzz_fat },
    { "zip", fuzz_zip },
    { "firmware", fuzz_firmware },
    { "gdb", fuzz_gdb },
    { "monitor", fuzz_monitor },
    { "modem", fuzz_modem },
    { "net", fuzz_net },
    { "arm", fuzz_arm },
    { "sim", fuzz_sim },
    { "asic", fuzz_asic },
    { "dsp", fuzz_dsp },
    { "c5509", fuzz_c5509 },
};

static void (*chosen)(void);

static void no_log(NgLogLevel level, const char *text)
{
    (void)level;
    (void)text;
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    const char *name = getenv("NGFUZZ");
    u32 i;
    (void)argc;
    (void)argv;
    for (i = 0; i < COUNT(target); i++) {
        if (name && !strcmp(name, target[i].name)) {
            chosen = target[i].run;
        }
    }
    for (i = 0; fuzz_phone[i].name; i++) {
        if (name && !strcmp(name, fuzz_phone[i].name)) {
            chosen = fuzz_phone[i].run;
        }
    }
    if (!chosen) {
        fprintf(stderr, "set NGFUZZ to one of:");
        for (i = 0; i < COUNT(target); i++) {
            fprintf(stderr, " %s", target[i].name);
        }
        for (i = 0; fuzz_phone[i].name; i++) {
            fprintf(stderr, " %s", fuzz_phone[i].name);
        }
        fprintf(stderr, "\n");
        exit(1);
    }
    ng_log_set_sink(no_log);
    ng_log_set_level(NG_LOG_DEBUG); /* what makes the text is tried too */
    return 0;
}

int LLVMFuzzerTestOneInput(const u8 *data, size_t size)
{
    fz_p = data;
    fz_n = size;
    chosen();
    return 0;
}
