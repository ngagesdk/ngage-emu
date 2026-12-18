/* ngage-emu: command-line entry point.
 *
 *   ngage-emu install <files|dir>   install the firmware (MCU file and
 *                                   language pack) or a SYM.ROM dump
 *   ngage-emu info                  show the installed firmware
 *   ngage-emu run [options] <dir>   boot and run the application in <dir>
 *   ngage-emu keys                  show the keyboard and gamepad layout
 *   ngage-emu imei [IMEI]           show or set the virtual phone's IMEI
 *   ngage-emu cid [CID]             show or set the memory card's CID
 */
#include "card.h"
#include "crash.h"
#include "gdbnet.h"
#include "host.h"
#include "input.h"
#include "log.h"
#include "machine.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROM_FILE   "SYM.ROM"
#define FLASH_FILE "FLASH.BIN"
/* The phone's own writes to its flash (the C: drive, its settings), kept
 * between runs: "NGFLCHG1", then for every 64 KB block that differs from
 * the installed firmware its offset (32 bit, little-endian) and contents. */
#define CHANGES_FILE  "FLASH-CHANGES.BIN"
#define CHANGES_MAGIC "NGFLCHG1"
#define CHANGES_BLOCK 0x10000u
/* The audio DSP's flash image, as installed (adsp.h). */
#define ADSP_FILE "ADSP.USB"
#define IMEI_FILE "IMEI.txt"
#define CID_FILE  "CID.txt"

static void usage(void)
{
    fprintf(stderr,
            "ngage-emu %s - Nokia N-Gage emulator\n\n"
            "usage:\n"
            "  ngage-emu install <files|dir>   install the phone's firmware (once): the two\n"
            "                                  service files (e.g. nem440.3c1 and nem440.326)\n"
            "                                  and the audio DSP's image (e.g. E403A400H450.USB),\n"
            "                                  or the folder holding them\n"
            "  ngage-emu info                  show the installed firmware\n"
            "  ngage-emu adsp [--cycles N] [--trace] [--io] [--discover] [--dump W N]\n"
            "                   [--disasm B N] [--send C HEX]...\n"
            "                                  boot the audio DSP on its own and show where it stops\n"
            "  ngage-emu run [options] <card>  boot with a memory card made from <card>, a folder\n"
            "                                  or a zip file (its root is the card's root, E:),\n"
            "                                  or an AaruFormat image of a real card (.aaruf)\n"
            "  ngage-emu run --app FILE       use an empty temporary card for the application\n"
            "  ngage-emu keys                  show the keyboard and gamepad layout\n"
            "  ngage-emu imei [IMEI]           show or set the virtual phone's IMEI (kept)\n"
            "  ngage-emu cid [CID]             show or set the memory card's CID, 32 hex digits (kept)\n\n"
            "run options:\n"
            "  --headless       no window, run as fast as possible\n"
            "  --cycles N       stop after N CPU cycles\n"
            "  --scale N        window scale of the 640x480 frame (default 1)\n"
            "  --fullscreen     start fullscreen (F11 toggles while running)\n"
            "  --app FILE       stage and start an .exe or .app on the emulated card\n"
            "  --recognizer FILE  boot recognizer for --app (or $NGAGESDK/lib/ngagelink/ngagelink.mdl)\n"
            "  --imei IMEI      use this IMEI for this run only\n"
            "  --cid CID        use this memory card CID for this run only (otherwise an\n"
            "                   \"(MMC-ID ...)\" in the card's name, or the kept one; an\n"
            "                   ECP-protected game's own card token goes into it)\n"
            "  --mmc-writable   write the phone's changes to the card back to its folder\n"
            "                   when the run ends (default: they are dropped; a zip file\n"
            "                   is never written; an ECP-protected game's card, else\n"
            "                   write-protected, stays writable)\n"
            "  --fresh          start from the installed firmware: ignore the kept\n"
            "                   C: drive and settings, and keep nothing from this run\n"
            "  --screenshot F   save the screen to the BMP file F when the run ends\n"
            "  --verbose        also log each message and setting between the chips\n"
            "  --trace          log every instruction (and what --verbose logs)\n"
            "  --trace-from N   log every instruction from CPU cycle N on\n"
            "  --trace-mmcif    log what games ask the memory card driver (an ECP\n"
            "                   game's check) and its answers\n"
            "  --no-idle-skip   run every pass of the phone's idle loop (the run is the\n"
            "                   same, only slower; for checking)\n"
            "  --lenient        raise external aborts on unmapped accesses instead of stopping\n"
            "  --adsp-firmware  run the audio DSP's firmware instead of its stand-in\n"
            "  --press C KEY    with --headless: hold KEY (as \"ngage-emu keys\" names it)\n"
            "                   for 100 ms from CPU cycle C\n"
            "  --wav F          also write the phone's sound to the WAV file F\n"
            "  --gdb [PORT]     serve the GDB remote protocol on 127.0.0.1:PORT (default 2345):\n"
            "                   gdb, VS Code or Visual Studio attach with \"target remote :PORT\".\n"
            "                   The phone stops when a debugger connects and runs on when it\n"
            "                   leaves. Addresses are virtual ones as the phone's MMU maps them\n"
            "  --gdb-wait [PORT]  like --gdb, and the phone waits for the debugger's first\n"
            "                   continue before it starts\n"
            "  --gdb-app [PORT]  wait for a debug-built --app and relocate its symbols\n"
            "  --profile        when the run ends, report where the time went (host and\n"
            "                   emulated code) and the phone clock, for finding what is\n"
            "                   slow\n",
            "0.1.0");
}

static void log_sink(NgLogLevel level, const char *msg)
{
    static const char *tag[] = { "error", "warn", "info", "debug", "trace" };
    FILE *f = level <= NG_LOG_WARN ? stderr : stdout;
    fprintf(f, "[%s] %s\n", tag[level], msg);
    /* At once: stdout is buffered when it is not a terminal (and on
     * Windows), and a crash would lose the last lines. */
    fflush(f);
}

/* Directory the installed ROM lives in, with a trailing separator. */
static char *data_dir(void)
{
    char *p = SDL_GetPrefPath("", "ngage-emu");
    if (!p) {
        fprintf(stderr, "cannot determine the data directory: %s\n", SDL_GetError());
    }
    return p;
}

static char *data_path(const char *file)
{
    char *dir = data_dir(), *path = NULL;
    if (dir) {
        SDL_asprintf(&path, "%s%s", dir, file);
        SDL_free(dir);
    }
    return path;
}

static char *setting_path(const char *file)
{
    char *dir = data_dir(), *path = NULL;
    if (dir) {
        SDL_asprintf(&path, "%s%s", dir, file);
        SDL_free(dir);
    }
    return path;
}

/* Reads a kept setting's first line into text; 0 if there is none. */
static int load_setting(const char *file, char *text, size_t cap)
{
    char *path = setting_path(file);
    size_t size = 0;
    char *data = path ? (char *)SDL_LoadFile(path, &size) : NULL;
    SDL_free(path);
    if (!data) {
        return 0;
    }
    SDL_strlcpy(text, data, size + 1 < cap ? size + 1 : cap);
    SDL_free(data);
    text[strcspn(text, "\r\n")] = 0;
    return 1;
}

static int save_setting(const char *file, const char *value)
{
    char *path = setting_path(file), *line = NULL;
    int ok;
    SDL_asprintf(&line, "%s\n", value);
    ok = path && line && SDL_SaveFile(path, line, strlen(line));
    if (!ok) {
        fprintf(stderr, "cannot write %s: %s\n", path ? path : "(data directory)", SDL_GetError());
    }
    SDL_free(path);
    SDL_free(line);
    return ok;
}

static char *imei_path(void)
{
    return setting_path(IMEI_FILE);
}

/* The kept CID, or the default when none was set. Returns 0 if damaged. */
static int load_cid(u8 out[NG_CID_BYTES])
{
    char text[128], err[96];
    if (!load_setting(CID_FILE, text, sizeof text)) {
        memcpy(out, ng_cid_default, NG_CID_BYTES);
        return 1;
    }
    if (!ng_cid_parse(text, out, err, (int)sizeof err)) {
        fprintf(stderr, "the kept CID is damaged (%s): set it again with ngage-emu cid <CID>\n", err);
        return 0;
    }
    return 1;
}

static int cmd_cid(const char *value)
{
    u8 cid[NG_CID_BYTES];
    char hex[2 * NG_CID_BYTES + 1], desc[160], err[96];
    if (!value) {
        if (!load_cid(cid)) {
            return 1;
        }
    } else {
        if (!ng_cid_parse(value, cid, err, (int)sizeof err)) {
            fprintf(stderr, "%s is not a CID: %s\n", value, err);
            return 1;
        }
    }
    ng_cid_format(cid, hex, desc, (int)sizeof desc);
    if (value && !save_setting(CID_FILE, hex)) {
        return 1;
    }
    printf("CID %s\n    %s\n", hex, desc);
    return 0;
}

/* The kept IMEI, or the default when none was set. Returns 0 if the kept
 * file is damaged. */
static int load_imei(char out[NG_IMEI_DIGITS + 1])
{
    char *path = imei_path(), err[96], text[64];
    size_t size = 0;
    char *data = path ? (char *)SDL_LoadFile(path, &size) : NULL;
    SDL_free(path);
    if (!data) {
        memcpy(out, NG_IMEI_DEFAULT, NG_IMEI_DIGITS + 1);
        return 1;
    }
    SDL_strlcpy(text, data, size + 1 < sizeof text ? size + 1 : sizeof text);
    SDL_free(data);
    text[strcspn(text, "\r\n")] = 0;
    if (!ng_imei_parse(text, out, err, (int)sizeof err)) {
        fprintf(stderr, "the kept IMEI is damaged (%s): set it again with ngage-emu imei <IMEI>\n", err);
        return 0;
    }
    return 1;
}

static int cmd_imei(const char *value)
{
    char imei[NG_IMEI_DIGITS + 1], err[96], *path, line[NG_IMEI_DIGITS + 2];
    if (!value) {
        if (!load_imei(imei)) {
            return 1;
        }
        printf("%s\n", imei);
        return 0;
    }
    if (!ng_imei_parse(value, imei, err, (int)sizeof err)) {
        fprintf(stderr, "%s is not an IMEI: %s\n", value, err);
        return 1;
    }
    path = imei_path();
    SDL_snprintf(line, sizeof line, "%s\n", imei);
    if (!path || !SDL_SaveFile(path, line, strlen(line))) {
        fprintf(stderr, "cannot write %s: %s\n", path ? path : "(data directory)", SDL_GetError());
        SDL_free(path);
        return 1;
    }
    SDL_free(path);
    printf("IMEI %s\n", imei);
    return 0;
}

static void print_info(const NgRomInfo *ri)
{
    char when[32];
    ng_rom_time_string(ri->time, when, sizeof when);
    printf("  built          %s\n", when);
    printf("  size           %lu bytes\n", (unsigned long)ri->rom_size);
    printf("  linked at      %08X\n", ri->rom_base);
    printf("  reset entry    %08X\n", ri->reset_target);
    printf("  kernel data    %08X - %08X\n", ri->kern_data, ri->kern_limit);
    printf("  root directory %08X\n", ri->root_dir);
    printf("  primary file   %08X\n", ri->primary);
    printf("  checksum       %08X\n", ri->checksum);
}

/* A loaded input file. */
typedef struct
{
    const char *path;
    u8 *data;
    size_t size;
    NgFwInfo fw;
    NgAdspInfo adsp; /* for the audio DSP's image */
} Input;

#define MAX_INPUTS 8

static int add_input(Input *in, int *n, const char *path, int quiet)
{
    if (*n == MAX_INPUTS) {
        fprintf(stderr, "too many files: give the MCU file and the language pack\n");
        return 0;
    }
    in[*n].path = path;
    in[*n].data = (u8 *)SDL_LoadFile(path, &in[*n].size);
    if (!in[*n].data) {
        if (!quiet) {
            fprintf(stderr, "cannot read %s: %s\n", path, SDL_GetError());
        }
        return quiet;
    }
    (*n)++;
    return 1;
}

static void free_inputs(Input *in, int n)
{
    while (n--) {
        SDL_free(in[n].data);
    }
}

/* Removes an installed file the emulator made itself, if there is one. */
static void remove_installed(const char *file)
{
    char *path = data_path(file);
    if (path) {
        SDL_RemovePath(path);
    }
    SDL_free(path);
}

static int save_installed(const char *file, const void *data, size_t size, char **where)
{
    char *path = data_path(file);
    if (!path || !SDL_SaveFile(path, data, size)) {
        fprintf(stderr, "cannot write %s: %s\n", path ? path : "(data directory)", SDL_GetError());
        SDL_free(path);
        return 0;
    }
    *where = path;
    return 1;
}

static int install_sym_rom(Input *in)
{
    char err[160], *dst;
    NgRomInfo ri;
    if (!ng_rom_parse(in->data, in->size, &ri, err, sizeof err)) {
        fprintf(stderr, "%s is neither a Nokia firmware file nor a system ROM: %s\n", in->path, err);
        return 1;
    }
    if (!save_installed(ROM_FILE, in->data, in->size, &dst)) {
        return 1;
    }
    remove_installed(FLASH_FILE);
    remove_installed(CHANGES_FILE);
    printf("installed %s\n  -> %s\n", in->path, dst);
    printf("  a SYM.ROM dump fills only the first flash chip; install the firmware\n"
           "  files instead for a complete phone\n");
    print_info(&ri);
    SDL_free(dst);
    return 0;
}

/* Keeps the audio DSP's flash image. */
static int install_adsp(const Input *in)
{
    char *dst;
    if (!save_installed(ADSP_FILE, in->data, in->size, &dst)) {
        return 1;
    }
    printf("audio DSP     %s (%s)\n  -> %s\n", in->path, in->adsp.version, dst);
    SDL_free(dst);
    return 0;
}

/* After installing the phone's firmware: say so when the audio DSP has no
 * image yet. */
static void note_missing_adsp(void)
{
    char *path = data_path(ADSP_FILE);
    SDL_PathInfo pi;
    if (path && !SDL_GetPathInfo(path, &pi)) {
        printf("no audio DSP image installed: install the data package's .USB file too\n"
               "  (for V4.03: E403A400H450.USB); the phone still runs without it for now\n");
    }
    SDL_free(path);
}

static int install_firmware(Input *in, int n)
{
    char err[160], *dst;
    int i, mcu = -1, packs = 0;
    u8 *image;
    NgRomInfo ri;
    for (i = 0; i < n; i++) {
        if (!in[i].fw.has_loader) {
            packs++;
            continue;
        }
        if (mcu >= 0) {
            fprintf(stderr, "%s and %s are both MCU files: give one, with its language pack\n",
                    in[mcu].path, in[i].path);
            return 1;
        }
        mcu = i;
    }
    if (mcu < 0) {
        fprintf(stderr, "the MCU file is missing (for V4.03: nem440.3c1)\n");
        return 1;
    }
    if (!packs) {
        fprintf(stderr, "the language pack is missing (for V4.03: nem440.326); the phone needs both\n");
        return 1;
    }
    image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    if (!image) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    memset(image, 0xFF, NG_FLASH_IMAGE_SIZE);
    /* The phone is flashed with the MCU file first; the language pack
     * then replaces some of its blocks. */
    ng_fw_apply(in[mcu].data, in[mcu].size, image);
    for (i = 0; i < n; i++) {
        if (i != mcu) {
            ng_fw_apply(in[i].data, in[i].size, image);
        }
    }
    if (ng_fw_decode(image, err, (int)sizeof err) < 0) {
        fprintf(stderr, "%s\n", err);
        free(image);
        return 1;
    }
    if (!ng_rom_parse_header(image, NG_FLASH_CHIP_SIZE, &ri, err, sizeof err)) {
        fprintf(stderr, "these files do not make an N-Gage system ROM: %s\n", err);
        free(image);
        return 1;
    }
    if (!save_installed(FLASH_FILE, image, NG_FLASH_IMAGE_SIZE, &dst)) {
        free(image);
        return 1;
    }
    free(image);
    remove_installed(ROM_FILE);
    remove_installed(CHANGES_FILE);
    for (i = 0; i < n; i++) {
        printf("%s %s (%s, %lu blocks)\n", i == mcu ? "MCU file     " : "language pack",
               in[i].path, in[i].fw.name, (unsigned long)in[i].fw.blocks);
    }
    printf("installed the flash of all three chips\n  -> %s\n", dst);
    print_info(&ri);
    SDL_free(dst);
    return 0;
}

/* 1 if the loaded input is the audio DSP's image (not a Nokia firmware
 * file, which starts with 0xA2). */
static int is_adsp(Input *in)
{
    char err[160];
    return in->size && in->data[0] != 0xA2 &&
           ng_adsp_check(in->data, in->size, &in->adsp, err, (int)sizeof err);
}

static int cmd_install(int argc, char **argv)
{
    Input in[MAX_INPUTS], adsp;
    char err[160], **names = NULL;
    int i, n = 0, code = 1, fw = 0, have_adsp = 0;
    SDL_PathInfo pi;

    memset(&adsp, 0, sizeof adsp);
    if (argc == 1 && SDL_GetPathInfo(argv[0], &pi) && pi.type == SDL_PATHTYPE_DIRECTORY) {
        /* A folder: take the firmware files and the audio DSP image in it. */
        int count = 0;
        names = SDL_GlobDirectory(argv[0], NULL, 0, &count);
        for (i = 0; names && i < count; i++) {
            char *path = NULL;
            SDL_asprintf(&path, "%s/%s", argv[0], names[i]);
            if (!path || !SDL_GetPathInfo(path, &pi) || pi.type != SDL_PATHTYPE_FILE ||
                pi.size < 9 || !add_input(in, &n, path, 1)) {
                SDL_free(path);
                continue;
            }
            if (!have_adsp && is_adsp(&in[n - 1])) {
                adsp = in[--n];
                have_adsp = 1;
                continue;
            }
            if (in[n - 1].data[0] != 0xA2 ||
                !ng_fw_check(in[n - 1].data, in[n - 1].size, &in[n - 1].fw, err, (int)sizeof err)) {
                n--;
                SDL_free(in[n].data);
                SDL_free(path);
            }
        }
        if (!n && !have_adsp) {
            fprintf(stderr, "%s holds no Nokia firmware files\n", argv[0]);
            goto done;
        }
        fw = 1;
    } else {
        for (i = 0; i < argc; i++) {
            if (!add_input(in, &n, argv[i], 0)) {
                goto done;
            }
            if (is_adsp(&in[n - 1])) {
                if (have_adsp) {
                    fprintf(stderr, "%s and %s are both audio DSP images: give one\n", adsp.path,
                            in[n - 1].path);
                    goto done;
                }
                adsp = in[--n];
                have_adsp = 1;
            }
        }
        for (i = 0; i < n; i++) {
            if (in[i].size && in[i].data[0] == 0xA2) {
                fw++;
            }
        }
        if (n == 1 && !fw) {
            code = install_sym_rom(&in[0]);
            if (!code && have_adsp) {
                code = install_adsp(&adsp);
            }
            goto done;
        }
        for (i = 0; i < n; i++) {
            if (!ng_fw_check(in[i].data, in[i].size, &in[i].fw, err, (int)sizeof err)) {
                fprintf(stderr, "%s: %s\n", in[i].path, err);
                goto done;
            }
        }
    }
    /* The audio DSP's image alone leaves the installed firmware as it is. */
    code = n ? install_firmware(in, n) : 0;
    if (!code) {
        if (have_adsp) {
            code = install_adsp(&adsp);
        } else {
            note_missing_adsp();
        }
    }
done:
    if (names) {
        for (i = 0; i < n; i++) {
            SDL_free((void *)in[i].path);
        }
        if (have_adsp) {
            SDL_free((void *)adsp.path);
        }
        SDL_free(names);
    }
    free_inputs(in, n);
    SDL_free(adsp.data);
    return code;
}

/* The installed audio DSP image into the machine; 0 when there is none
 * (the phone runs without it for now) or it is damaged. */
static int load_installed_adsp(NgMachine *m)
{
    char *path = data_path(ADSP_FILE), err[160];
    size_t size = 0;
    u8 *data = path ? (u8 *)SDL_LoadFile(path, &size) : NULL;
    NgAdspInfo info;
    int ok = 0;
    if (!data) {
        ng_log(NG_LOG_INFO, "no audio DSP image installed");
    } else if (!ng_adsp_check(data, size, &info, err, (int)sizeof err)) {
        ng_log(NG_LOG_WARN, "the installed audio DSP image %s is damaged (%s): install it again",
               path, err);
    } else if (!ng_adsp_load(&m->adsp, data, size)) {
        ng_log(NG_LOG_WARN, "out of memory for the audio DSP's flash");
    } else {
        ng_log(NG_LOG_INFO, "audio DSP image %s (%s)", path, info.version);
        ok = 1;
    }
    SDL_free(data);
    SDL_free(path);
    return ok;
}

/* The installed flash contents, NG_FLASH_IMAGE_SIZE bytes; *from_rom is
 * set when it was made from a SYM.ROM dump. NULL if nothing is installed. */
static u8 *load_installed_flash(int *from_rom)
{
    char *path = data_path(FLASH_FILE);
    size_t size = 0;
    u8 *data = path ? (u8 *)SDL_LoadFile(path, &size) : NULL, *image;
    SDL_free(path);
    *from_rom = 0;
    if (data) {
        if (size == NG_FLASH_IMAGE_SIZE) {
            return data;
        }
        fprintf(stderr, "the installed firmware is damaged: install it again\n");
        SDL_free(data);
        return NULL;
    }
    path = data_path(ROM_FILE);
    data = path ? (u8 *)SDL_LoadFile(path, &size) : NULL;
    SDL_free(path);
    if (!data) {
        fprintf(stderr, "no firmware installed. Run: ngage-emu install <folder with nem440.3c1 and nem440.326>\n");
        return NULL;
    }
    /* A SYM.ROM dump: its first 8 MB go into the first chip. */
    image = (u8 *)SDL_malloc(NG_FLASH_IMAGE_SIZE);
    if (image) {
        memset(image, 0xFF, NG_FLASH_IMAGE_SIZE);
        memcpy(image, data, size < NG_FLASH_CHIP_SIZE ? size : NG_FLASH_CHIP_SIZE);
        *from_rom = 1;
    }
    SDL_free(data);
    return image;
}

/* Boots the audio DSP alone and runs it until it meets something not
 * modelled (or for --cycles N), then shows where it is. */
/* The value of hex digit ch, or -1. */
static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

static int cmd_adsp(int argc, char **argv)
{
    NgMachine *m;
    u64 cycles = 100000000ull;
    int i, trace = 0, code = 1, discover = 0, io_log = 0;
    u32 dump_at = 0, dump_len = 0, dis_at = 0, dis_len = 0;
    char err[200], line[240];
    u64 send_at[8];
    const char *send_hex[8];
    int sends = 0, sent = 0;
    for (i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--trace")) {
            trace = 1;
        } else if (!strcmp(argv[i], "--discover")) {
            discover = 1;
        } else if (!strcmp(argv[i], "--io")) {
            io_log = 1;
        } else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) {
            cycles = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--disasm") && i + 2 < argc) {
            dis_at = (u32)strtoul(argv[++i], NULL, 0);
            dis_len = (u32)strtoul(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--send") && i + 2 < argc && sends < 8) {
            send_at[sends] = strtoull(argv[++i], NULL, 0);
            send_hex[sends++] = argv[++i];
        } else if (!strcmp(argv[i], "--dump") && i + 2 < argc) {
            dump_at = (u32)strtoul(argv[++i], NULL, 0);
            dump_len = (u32)strtoul(argv[++i], NULL, 0);
        } else {
            usage();
            return 1;
        }
    }
    m = (NgMachine *)calloc(1, sizeof *m);
    if (!m) {
        return 1;
    }
    if (discover) {
        m->adsp.discover = (NgAdspDiscovery *)calloc(1, sizeof *m->adsp.discover);
    }
    if (discover && !m->adsp.discover) {
        fprintf(stderr, "out of memory\n");
    } else if (!load_installed_adsp(m)) {
        fprintf(stderr, "no audio DSP image installed. Run: ngage-emu install <E403A400H450.USB>\n");
    } else if (!ng_adsp_boot(&m->adsp, err, (int)sizeof err)) {
        fprintf(stderr, "the audio DSP does not boot: %s\n", err);
    } else {
        C55x *c = &m->adsp.cpu;
        C55xStop s = C55X_STOP_BUDGET;
        m->adsp.io_log = io_log;
        ng_adsp_link_clock(&m->adsp, NG_ADSP_LINK_CLKX_HZ); /* the phone's side clocks the link */
        if (io_log && !ng_log_enabled(NG_LOG_INFO)) {
            ng_log_set_level(NG_LOG_INFO);
        }
        printf("audio DSP: reset vector -> %06X\n", (unsigned)c->pc);
        while (dis_len--) { /* list code after the boot, then run as asked */
            int n = c55x_disasm(c, dis_at, line, (int)sizeof line);
            printf("%s\n", line);
            dis_at += n ? (u32)n : 1u;
        }
        while (c->cycles < cycles) {
            u64 budget = cycles - c->cycles;
            u8 b;
            int k;
            if (trace) {
                c55x_disasm(c, c->pc, line, (int)sizeof line);
                printf("%s\n", line);
            }
            for (k = sent; k < sends; k++) { /* bytes for the link that are due */
                if (send_at[k] <= c->cycles) {
                    const char *h = send_hex[k];
                    int hi, lo;
                    printf("audio DSP: link sends at cycle %llu: %s\n",
                           (unsigned long long)c->cycles, h);
                    while ((hi = hex_digit(h[0])) >= 0 && (lo = hex_digit(h[1])) >= 0) {
                        ng_adsp_link_send(&m->adsp, (u8)(hi * 16 + lo), c->cycles);
                        h += 2;
                    }
                    sent = k + 1;
                } else if (send_at[k] - c->cycles < budget) {
                    budget = send_at[k] - c->cycles;
                }
            }
            if (budget > 1000000u) {
                budget = 1000000u; /* to show what the DSP sends as it goes */
            }
            s = ng_adsp_run(&m->adsp, trace ? 1 : budget);
            if (ng_adsp_link_take(&m->adsp, &b)) {
                printf("audio DSP: sent by cycle %llu: %02X", (unsigned long long)c->cycles,
                       (unsigned)b);
                while (ng_adsp_link_take(&m->adsp, &b)) {
                    printf(" %02X", (unsigned)b);
                }
                printf("\n");
            }
            if (s != C55X_STOP_BUDGET) {
                break;
            }
        }
        if (s == C55X_STOP_BUDGET) {
            printf("audio DSP: still running at %06X after %llu cycles\n", (unsigned)c->pc,
                   (unsigned long long)c->cycles);
        } else {
            c55x_disasm(c, c->pc, line, (int)sizeof line);
            printf("audio DSP: stopped after %llu cycles: %s\n  %s\n",
                   (unsigned long long)c->cycles, c->why, line);
            c55x_log_jumps(c);
        }
        if (dump_len) {
            u32 w;
            printf("data words from %06X:", (unsigned)dump_at);
            for (w = 0; w < dump_len; w++) {
                u16 v = 0;
                if (w % 8 == 0) {
                    printf("\n  %06X:", (unsigned)(dump_at + w));
                }
                if (c55x_read(c, dump_at + w, &v)) {
                    printf(" %04X", (unsigned)v);
                } else {
                    printf(" ----");
                }
            }
            printf("\n");
        }
        if (m->adsp.discover) {
            const NgAdspDiscovery *x = m->adsp.discover;
            u32 p;
            printf("I/O ports used (port: first cycle, reads, writes, last value):\n");
            for (p = 0; p < 0x10000; p++) {
                if (x->first[p]) {
                    printf("  %04X: %10llu %8u %8u  %04X\n", (unsigned)p,
                           (unsigned long long)(x->first[p] - 1), (unsigned)x->reads[p],
                           (unsigned)x->writes[p], (unsigned)x->value[p]);
                }
            }
        }
        code = 0;
    }
    free(m->adsp.discover);
    ng_machine_free(m);
    free(m);
    return code;
}

static int cmd_info(void)
{
    int from_rom;
    u8 *image = load_installed_flash(&from_rom);
    char err[160], *path;
    NgRomInfo ri;
    if (!image) {
        return 1;
    }
    if (!ng_rom_parse_header(image, NG_FLASH_CHIP_SIZE, &ri, err, sizeof err)) {
        fprintf(stderr, "the installed firmware is damaged: %s\n", err);
        SDL_free(image);
        return 1;
    }
    path = data_path(from_rom ? ROM_FILE : FLASH_FILE);
    printf("%s %s\n", from_rom ? "system ROM dump (first flash chip only)" : "firmware", path);
    print_info(&ri);
    SDL_free(path);
    SDL_free(image);
    path = data_path(ADSP_FILE);
    {
        size_t size = 0;
        u8 *data = path ? (u8 *)SDL_LoadFile(path, &size) : NULL;
        NgAdspInfo ai;
        if (!data) {
            printf("audio DSP: no image installed\n");
        } else if (!ng_adsp_check(data, size, &ai, err, (int)sizeof err)) {
            printf("audio DSP %s: damaged (%s)\n", path, err);
        } else {
            printf("audio DSP %s\n  version        %s\n  size           %lu bytes\n", path,
                   ai.version, (unsigned long)size);
        }
        SDL_free(data);
    }
    SDL_free(path);
    return 0;
}

/* Puts the kept flash changes (CHANGES_FILE) into image. */
static void load_flash_changes(u8 *image)
{
    char *path = data_path(CHANGES_FILE);
    size_t size = 0, pos;
    const size_t rec = 4 + CHANGES_BLOCK, head = sizeof CHANGES_MAGIC - 1;
    u8 *data = path ? (u8 *)SDL_LoadFile(path, &size) : NULL;
    if (!data) {
        SDL_free(path);
        return;
    }
    if (size < head || memcmp(data, CHANGES_MAGIC, head) || (size - head) % rec) {
        fprintf(stderr, "%s is damaged: starting from the installed firmware\n", path);
    } else {
        for (pos = head; pos < size; pos += rec) {
            u32 off = (u32)data[pos] | (u32)data[pos + 1] << 8 | (u32)data[pos + 2] << 16 |
                      (u32)data[pos + 3] << 24;
            if (off % CHANGES_BLOCK || off >= NG_FLASH_IMAGE_SIZE) {
                continue;
            }
            memcpy(image + off, data + pos + 4, CHANGES_BLOCK);
        }
        ng_log(NG_LOG_INFO, "flash changes from %s: %lu blocks", path,
               (unsigned long)((size - head) / rec));
    }
    SDL_free(data);
    SDL_free(path);
}

/* Keeps the blocks of the machine's flash that differ from the installed
 * firmware in CHANGES_FILE. */
static void save_flash_changes(NgMachine *m, const u8 *installed)
{
    char *path = data_path(CHANGES_FILE);
    const size_t rec = 4 + CHANGES_BLOCK, head = sizeof CHANGES_MAGIC - 1;
    u8 *out = (u8 *)malloc(head + rec * (NG_FLASH_IMAGE_SIZE / CHANGES_BLOCK));
    size_t n = head;
    u32 off;
    int i;
    if (!path || !out) {
        SDL_free(path);
        free(out);
        return;
    }
    memcpy(out, CHANGES_MAGIC, head);
    for (off = 0; off < NG_FLASH_IMAGE_SIZE; off += CHANGES_BLOCK) {
        const NgFlash *f;
        const u8 *now;
        i = (int)(off / NG_FLASH_CHIP_SIZE);
        f = &m->flash[i];
        now = f->ram ? f->ram + (off % NG_FLASH_CHIP_SIZE) : m->rom + off;
        if (!memcmp(now, installed + off, CHANGES_BLOCK)) {
            continue;
        }
        out[n] = (u8)off;
        out[n + 1] = (u8)(off >> 8);
        out[n + 2] = (u8)(off >> 16);
        out[n + 3] = (u8)(off >> 24);
        memcpy(out + n + 4, now, CHANGES_BLOCK);
        n += rec;
    }
    if (n == head) {
        SDL_RemovePath(path);
    } else if (!SDL_SaveFile(path, out, n)) {
        fprintf(stderr, "cannot write %s: %s\n", path, SDL_GetError());
    } else {
        ng_log(NG_LOG_INFO, "flash changes kept in %s: %lu blocks", path,
               (unsigned long)((n - head) / rec));
    }
    free(out);
    SDL_free(path);
}

/* Writes the LCD picture to a BMP file. */
static void save_screenshot(NgMachine *m, const char *path)
{
    SDL_Surface *s = SDL_CreateSurfaceFrom(NG_LCD_W, NG_LCD_H, SDL_PIXELFORMAT_XRGB4444,
                                           m->framebuffer, NG_LCD_W * 2);
    if (!s || !SDL_SaveBMP(s, path)) {
        fprintf(stderr, "cannot save %s: %s\n", path, SDL_GetError());
    } else {
        printf("screen saved to %s\n", path);
    }
    SDL_DestroySurface(s);
}

/* The host's local time in seconds since 1970, for the phone's clock. */
static unsigned long long host_local_seconds(void)
{
    SDL_Time now;
    SDL_DateTime dt;
    if (!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &dt, true)) {
        return 0;
    }
    return (unsigned long long)(SDL_NS_TO_SECONDS(now) + dt.utc_offset);
}

static int cmd_run(int argc, char **argv)
{
    NgHostOptions opt;
    const char *app_dir = NULL, *imei_arg = NULL, *cid_arg = NULL, *shot = NULL;
    const char *app = NULL, *recognizer = NULL;
    char *default_recognizer = NULL;
    char imei[NG_IMEI_DIGITS + 1], err[256], cid_hex[2 * NG_CID_BYTES + 1], cid_desc[160];
    u8 cid[NG_CID_BYTES];
    int i, trace = 0, lenient = 0, verbose = 0, code, from_rom, fresh = 0, adsp_firmware = 0, writable = 0, ecp,
           from_name = 0, idle_skip = 1, trace_mmcif = 0;
    u8 token[NG_ECP_TOKEN];
    NgCard card;
    u64 trace_from = 0;
    u8 *flash, *image;
    NgMachine *m;

    memset(&opt, 0, sizeof opt);
    for (i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) {
            opt.headless = 1;
        } else if (!strcmp(argv[i], "--trace")) {
            trace = 1;
        } else if (!strcmp(argv[i], "--trace-from") && i + 1 < argc) {
            trace = 1;
            trace_from = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--trace-mmcif")) {
            trace_mmcif = 1;
        } else if (!strcmp(argv[i], "--lenient")) {
            lenient = 1;
        } else if (!strcmp(argv[i], "--no-idle-skip")) {
            idle_skip = 0;
        } else if (!strcmp(argv[i], "--profile")) {
            opt.profile = 1;
        } else if (!strcmp(argv[i], "--gdb") || !strcmp(argv[i], "--gdb-wait") ||
                   !strcmp(argv[i], "--gdb-app")) {
            opt.gdb_wait = !strcmp(argv[i], "--gdb-app") ? 2 : !strcmp(argv[i], "--gdb-wait");
            opt.gdb_port = NG_GDB_DEFAULT_PORT;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                opt.gdb_port = atoi(argv[++i]);
                if (opt.gdb_port < 1 || opt.gdb_port > 65535) {
                    fprintf(stderr, "--gdb: the port must be 1 to 65535\n");
                    return 1;
                }
            }
        } else if (!strcmp(argv[i], "--verbose")) {
            verbose = 1;
        } else if (!strcmp(argv[i], "--adsp-firmware")) {
            adsp_firmware = 1;
        } else if (!strcmp(argv[i], "--press") && i + 2 < argc && opt.presses < NG_HOST_PRESSES) {
            int k;
            opt.press_at[opt.presses] = strtoull(argv[++i], NULL, 0);
            for (k = 0; k < NG_KEY_COUNT && strcmp(ng_key_name((NgKey)k), argv[i + 1]); k++) {
            }
            if (k == NG_KEY_COUNT) {
                fprintf(stderr, "unknown key \"%s\"\n", argv[i + 1]);
                return 1;
            }
            opt.press_key[opt.presses++] = k;
            i++;
        } else if (!strcmp(argv[i], "--mmc-writable")) {
            writable = 1;
        } else if (!strcmp(argv[i], "--fresh")) {
            fresh = 1;
        } else if (!strcmp(argv[i], "--fullscreen")) {
            opt.fullscreen = 1;
        } else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) {
            opt.max_cycles = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
            opt.scale = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--app") && i + 1 < argc) {
            app = argv[++i];
        } else if (!strcmp(argv[i], "--recognizer") && i + 1 < argc) {
            recognizer = argv[++i];
        } else if (!strcmp(argv[i], "--imei") && i + 1 < argc) {
            imei_arg = argv[++i];
        } else if (!strcmp(argv[i], "--cid") && i + 1 < argc) {
            cid_arg = argv[++i];
        } else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
            opt.wav = argv[++i];
        } else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) {
            shot = argv[++i];
        } else if (argv[i][0] == '-' && argv[i][1] == '-') {
            usage();
            return 1;
        } else {
            app_dir = argv[i];
        }
    }
    if (!app_dir && !app) {
        usage();
        return 1;
    }
    if (app && writable) {
        fprintf(stderr, "--app cannot be combined with --mmc-writable\n");
        return 1;
    }
    if (opt.gdb_wait == 2) {
        static const u8 marker[] = {0x08, 0x80, 0xA0, 0xE1, 0x09, 0x90, 0xA0, 0xE1,
                                    0x0A, 0xA0, 0xA0, 0xE1, 0x0B, 0xB0, 0xA0, 0xE1,
                                    0x1E, 0xFF, 0x2F, 0xE1};
        const char *ext = app ? strrchr(app, '.') : NULL;
        size_t size = 0, pos;
        u8 *bytes = app ? (u8 *)SDL_LoadFile(app, &size) : NULL;
        int found = 0;
        if (ext && SDL_strcasecmp(ext, ".exe") == 0 && bytes) {
            for (pos = 0; pos + sizeof marker <= size; pos++) {
                if (!memcmp(bytes + pos, marker, sizeof marker)) {
                    found = 1;
                    break;
                }
            }
        }
        SDL_free(bytes);
        if (!found) {
            fprintf(stderr, "--gdb-app requires a debug-built --app .exe with the current SDK debug stub\n");
            return 1;
        }
    }
    if (recognizer && !app) {
        fprintf(stderr, "--recognizer requires --app\n");
        return 1;
    }
    if (imei_arg) {
        if (!ng_imei_parse(imei_arg, imei, err, (int)sizeof err)) {
            fprintf(stderr, "%s is not an IMEI: %s\n", imei_arg, err);
            return 1;
        }
    } else if (!load_imei(imei)) {
        return 1;
    }
    if (!ng_card_load(&card, app_dir, err, (int)sizeof err)) {
        fprintf(stderr, "%s\n", err);
        ng_card_free(&card);
        return 1;
    }
    if (app && !recognizer) {
        const char *sdk = SDL_getenv("NGAGESDK");
        if (sdk && *sdk && SDL_asprintf(&default_recognizer, "%s/lib/ngagelink/ngagelink.mdl", sdk) >= 0) {
            recognizer = default_recognizer;
        } else {
            fprintf(stderr, "--app needs --recognizer FILE or NGAGESDK set to the toolchain directory\n");
            ng_card_free(&card);
            return 1;
        }
    }
    if ((app && !ng_card_stage_app(&card, app, recognizer, err, (int)sizeof err)) ||
        !ng_card_build(&card, err, (int)sizeof err)) {
        fprintf(stderr, "%s\n", err);
        SDL_free(default_recognizer);
        ng_card_free(&card);
        return 1;
    }
    SDL_free(default_recognizer);
    if (writable && (card.is_zip || card.is_image)) {
        ng_log(NG_LOG_WARN, "--mmc-writable: %s is a %s, which is never written", app_dir,
               card.is_zip ? "zip file" : "card image");
        writable = 0;
    }
    if (cid_arg) {
        if (!ng_cid_parse(cid_arg, cid, err, (int)sizeof err)) {
            fprintf(stderr, "%s is not a CID: %s\n", cid_arg, err);
            ng_card_free(&card);
            return 1;
        }
    } else if (card.is_image && card.real.has_cid) {
        /* a real card's: counts as named */
        memcpy(cid, card.real.cid, sizeof cid);
        from_name = 1;
        ng_log(card.real.fixed_cid ? NG_LOG_WARN : NG_LOG_INFO,
               card.real.fixed_cid ? "memory card CID from the image, whose last byte (the CRC) was not set: set"
                                   : "memory card CID from the image");
    } else if ((from_name = ng_cid_from_name(app_dir ? app_dir : "", cid)) > 0) {
        ng_log(from_name == 1 ? NG_LOG_INFO : NG_LOG_WARN,
               from_name == 1 ? "memory card CID from the card's name"
                              : "memory card CID from the card's name, whose last byte (the CRC) is wrong: corrected");
    } else if (from_name < 0) {
        ng_log(NG_LOG_WARN, "the card's name has an MMC-ID that cannot be read, so it is not used");
        if (!load_cid(cid)) {
            ng_card_free(&card);
            return 1;
        }
    } else if (!load_cid(cid)) {
        ng_card_free(&card);
        return 1;
    }
    /* An ECP-protected game: its card token, from the game's own files,
     * belongs in CID bytes 1-8; a CID given or named keeps its other
     * fields, the physical card's own. Its card is write-protected, as a
     * retail game card is: the game checks. --mmc-writable comes first: it
     * leaves the card writable. An image of a real card is that card as
     * it is: nothing of this applies to it. */
    ecp = card.is_image ? 0 : ng_card_ecp(&card, token, err, (int)sizeof err);
    if (ecp) {
        if (writable) {
            ng_log(NG_LOG_WARN, "ECP-protected game: --mmc-writable keeps its card writable; the game checks "
                                "for a write-protected card and may refuse it");
        } else {
            ng_log(NG_LOG_INFO, "ECP-protected game: the card is write-protected");
        }
    }
    if (ecp < 0) {
        ng_log(NG_LOG_WARN, "ECP-protected game, but its card token cannot be found: %s", err);
    } else if (ecp) {
        ng_log(NG_LOG_INFO, "ECP-protected game: card token %02X%02X%02X%02X%02X%02X%02X%02X from nc.dat", token[0],
               token[1], token[2], token[3], token[4], token[5], token[6], token[7]);
        if (ng_ecp_matches(cid, token)) {
            ng_log(NG_LOG_INFO, "ECP-protected game: the CID carries its card token");
        } else if (cid_arg) {
            ng_log(NG_LOG_WARN, "ECP-protected game: --cid does not carry its card token (CID bytes 1-8)");
        } else {
            if (from_name > 0) {
                ng_log(NG_LOG_WARN, "ECP-protected game: the MMC-ID in the card's name does not carry its "
                                    "card token (a card of another build?): the token goes into CID bytes 1-8");
            } else {
                ng_log(NG_LOG_INFO, "ECP-protected game: its card token goes into CID bytes 1-8, revision 0.1");
            }
            ng_ecp_apply(cid, token, from_name > 0);
        }
    }
    flash = load_installed_flash(&from_rom);
    if (!flash) {
        return 1;
    }

    image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    m = (NgMachine *)malloc(sizeof *m);
    if (image) {
        memcpy(image, flash, NG_FLASH_IMAGE_SIZE);
        if (!fresh) {
            load_flash_changes(image);
        }
    }
    if (!image || !m || !ng_machine_init(m, image)) {
        SDL_free(flash);
        free(image);
        free(m);
        ng_card_free(&card);
        return 1;
    }
    free(image);
    if (from_rom) {
        ng_log(NG_LOG_WARN, "running a SYM.ROM dump: only the first flash chip is filled; "
                            "install the firmware files for a complete phone");
    }
    if (load_installed_adsp(m) && adsp_firmware) {
        m->adsp_real = 1;
        ng_log(NG_LOG_INFO, "the audio DSP runs its firmware");
    } else if (adsp_firmware) {
        ng_log(NG_LOG_WARN, "--adsp-firmware needs the audio DSP image: the stand-in plays it");
    }
    memcpy(m->imei, imei, sizeof m->imei);
    memcpy(m->mmc_cid, cid, sizeof m->mmc_cid);
    m->card = card.image;
    m->card_blocks = card.blocks;
    m->card_read_only = ecp != 0 && !writable;
    if (card.is_image && card.real.has_csd) {
        u32 n = ng_mmc_csd_blocks(card.real.csd);
        memcpy(m->card_csd, card.real.csd, sizeof m->card_csd);
        m->card_has_csd = 1;
        u32 ccc = ng_mmc_csd_ccc(card.real.csd);
        char csd_hex[33];
        int k;
        for (k = 0; k < 16; k++) {
            snprintf(csd_hex + 2 * k, 3, "%02X", card.real.csd[k]);
        }
        ng_log(NG_LOG_INFO, "memory card CSD from the image: %s, %u MB, classes %03X (%s)%s%s", csd_hex,
               (unsigned)(n / 2048u), (unsigned)ccc,
               (ccc & 0x214u) == 0x014u   ? "read/write card"
               : (ccc & 0x214u) == 0x004u ? "ROM card"
                                          : "other",
               ng_mmc_csd_protected(card.real.csd) ? ", write-protected" : "",
               card.real.fixed_csd ? " (its CRC byte was not set: set)" : "");
        if (n != card.blocks) {
            ng_log(NG_LOG_WARN, "memory card: its CSD gives %u blocks, the image holds %u: the card has %u", (unsigned)n,
                   (unsigned)card.blocks, (unsigned)(n < card.blocks ? n : card.blocks));
        }
    } else if (card.is_image) {
        ng_log(NG_LOG_WARN, "memory card: the image has no CSD, one is made from its size");
    }
    if (card.is_image && card.real.has_ocr) {
        m->card_ocr = card.real.ocr;
    }
    ng_mmc_insert(&m->asic.mmc, m->card, m->card_blocks, m->mmc_cid, m->card_read_only);
    ng_mmc_card_registers(&m->asic.mmc, m->card_has_csd ? m->card_csd : NULL, m->card_ocr, m->card_read_only);
    m->asic.rtc_start = host_local_seconds();
    m->cpu.trace = trace;
    m->cpu.trace_from = trace_from;
    if (!idle_skip) {
        m->cpu.idle_pc = 0;
    }
    m->cpu.strict = !lenient;
    if (trace) {
        ng_log_set_level(NG_LOG_TRACE);
    } else if (verbose) {
        ng_log_set_level(NG_LOG_DEBUG);
    }
    ng_log(NG_LOG_INFO, "IMEI %s", m->imei);
    ng_cid_format(m->mmc_cid, cid_hex, cid_desc, (int)sizeof cid_desc);
    ng_log(NG_LOG_INFO, "memory card CID %s (%s)", cid_hex, cid_desc);

    if (trace_mmcif && !ng_machine_trace_mmcif(m, err, (int)sizeof err)) {
        ng_log(NG_LOG_WARN, "--trace-mmcif: %s", err);
    }
    ng_crash_watch(m);
    code = ng_host_run(m, &opt);
    ng_crash_watch(NULL);
    if (shot) {
        save_screenshot(m, shot);
    }
    if (!fresh) {
        save_flash_changes(m, flash);
    }
    if (writable && !ng_card_save(&card, err, (int)sizeof err)) {
        ng_log(NG_LOG_WARN, "memory card not written back: %s", err);
    }
    SDL_free(flash);
    ng_machine_free(m);
    free(m);
    ng_card_free(&card);
    return code;
}

int main(int argc, char **argv)
{
    ng_log_set_sink(log_sink);
    if (argc < 2) {
        usage();
        return 1;
    }
    if (!strcmp(argv[1], "install") && argc >= 3) {
        return cmd_install(argc - 2, argv + 2);
    }
    if (!strcmp(argv[1], "info") && argc == 2) {
        return cmd_info();
    }
    if (!strcmp(argv[1], "adsp")) {
        return cmd_adsp(argc - 2, argv + 2);
    }
    if (!strcmp(argv[1], "run")) {
        return cmd_run(argc - 2, argv + 2);
    }
    if (!strcmp(argv[1], "keys") && argc == 2) {
        ng_input_print_layout();
        return 0;
    }
    if (!strcmp(argv[1], "imei") && argc <= 3) {
        return cmd_imei(argc == 3 ? argv[2] : NULL);
    }
    if (!strcmp(argv[1], "cid") && argc <= 3) {
        return cmd_cid(argc == 3 ? argv[2] : NULL);
    }
    usage();
    return 1;
}
