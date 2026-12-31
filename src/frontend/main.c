/* ngage-emu: command-line entry point.
 *
 *   ngage-emu install <files|dir>   install the firmware (MCU file and
 *                                   language pack) or a SYM.ROM dump
 *   ngage-emu firmware [NAME]       list the installed firmwares or select one
 *   ngage-emu info [NAME]           show the selected firmware, or another
 *   ngage-emu run [options] <dir>   boot and run the application in <dir>
 *   ngage-emu keys                  show the keyboard and gamepad layout
 *   ngage-emu imei [IMEI]           show or set the virtual phone's IMEI
 *   ngage-emu cid [CID]             show or set the memory card's CID
 *   ngage-emu modem [auto|off|PORT] find a GSM modem, or set where to look
 *   ngage-emu modem console [PORT]  type AT commands to it
 *   ngage-emu network [on|off]      show or set whether the phone's data
 *                                   connection reaches the host's network
 *   ngage-emu bluetooth [off|WHERE] list Bluetooth controllers, or set which
 *                                   one the phone's Bluetooth uses
 */
#include "btcpu.h"
#include "bthost.h"
#include "card.h"
#include "crash.h"
#include "fbusnet.h"
#include "fwlib.h"
#include "gdbnet.h"
#include "host.h"
#include "input.h"
#include "log.h"
#include "machine.h"
#include "modem.h"
#include "modemnet.h"
#include "monnet.h"
#include "netgw.h"
#include "nokiadat.h"
#include "pad.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A firmware's files are named in fwlib.h. */
/* The phone's own writes to its flash (the C: drive, its settings), kept
 * between runs: "NGFLCHG1", then for every 64 KB block that differs from
 * the installed firmware its offset (32 bit, little-endian) and contents.
 * In NG_FW_CHANGES_FILE. */
#define CHANGES_MAGIC "NGFLCHG1"
#define CHANGES_BLOCK 0x10000u
#define ROM_DUMP_MAX  0x00800000u /* of a SYM.ROM dump: the NEM-4's first chip */
#define IMEI_FILE     "IMEI.txt"
#define CID_FILE      "CID.txt"
/* Where to look for a GSM modem: "auto" (USB serial ports, the default),
 * "off", or a port's name. */
#define MODEM_FILE "MODEM.txt"
/* The host's Bluetooth controller the phone's Bluetooth module passes its
 * HCI packets to (bthost.h): "off" (the module's stand-in, the default),
 * "usb", "usb:VVVV:PPPP", "hciN" or "tcp:HOST:PORT"; or "module", the
 * module's own firmware (btcpu.h), kept in NG_FW_BT_FILE. */
#define BLUETOOTH_FILE "BLUETOOTH.txt"

/* Whether the phone's data connection reaches the host's network (netgw.h):
 * "on" or "off" (the default). */
#define NETWORK_FILE "NETWORK.txt"

/* The Bluetooth module's address, 12 hex digits. */
#define BT_ADDR_FILE "BTADDR.txt"

static void usage(void)
{
    /* In parts: a C99 compiler need not take a string over 4095 bytes. */
    fprintf(stderr,
            "ngage-emu %s - Nokia N-Gage emulator\n\n"
            "usage:\n"
            "  ngage-emu                       install the firmware if there is none yet (a\n"
            "                                  folder dialog opens), then boot with an empty\n"
            "                                  memory card, as \"ngage-emu run\" does\n"
            "  ngage-emu --help                show this text\n"
            "  ngage-emu install [--name NAME] [--replace] <files|dir>\n"
            "                                  install a phone's firmware: the two service\n"
            "                                  files (e.g. nem440.3c1 and nem440.326) and\n"
            "                                  the audio DSP's image (e.g. E403A400H450.USB),\n"
            "                                  or the folder holding them (without arguments, a\n"
            "                                  folder dialog opens). It goes next to those\n"
            "                                  installed and is selected; --replace puts it in\n"
            "                                  the place of the one selected or named instead\n"
            "  ngage-emu firmware              list the installed firmwares\n"
            "  ngage-emu firmware NAME         select the one that runs from now on, by its name\n"
            "                                  or number. Each keeps a C: drive and settings\n"
            "                                  of its own\n"
            "  ngage-emu firmware rename NAME NEW  give it another name\n"
            "  ngage-emu firmware remove NAME [--yes]\n"
            "                                  remove it, with --yes even if it has a saved\n"
            "                                  C: drive, which is then lost\n"
            "  ngage-emu info [NAME]           show the selected firmware, or another one\n"
            "  ngage-emu adsp [--cycles N] [--trace] [--io] [--discover] [--dump W N]\n"
            "                   [--disasm B N] [--send C HEX]...\n"
            "                                  boot the audio DSP on its own and show where it stops\n"
            "  ngage-emu run [options] [card] boot with an optional memory card: a folder,\n"
            "                                  zip file or AaruFormat image (.aaruf); \"run\" may be\n"
            "                                  left out when a file or folder is given first\n"
            "  ngage-emu run --app FILE       use an empty temporary card for the application\n"
            "  ngage-emu keys                  show the keyboard and gamepad layout\n",
            "0.1.0");
    fprintf(stderr,
            "  ngage-emu imei [IMEI]           show or set the virtual phone's IMEI (kept)\n"
            "  ngage-emu cid [CID]             show or set the memory card's CID, 32 hex digits (kept)\n"
            "  ngage-emu modem [auto|off|PORT] look for a GSM modem (SIM800C or another AT modem)\n"
            "                                  and show it; with an argument, set where to look:\n"
            "                                  USB serial ports (auto, the default), nowhere, or\n"
            "                                  one port such as COM5 or /dev/ttyUSB0 (kept)\n"
            "  ngage-emu modem console [PORT]  type AT commands to it and see its answers\n"
            "  ngage-emu bluetooth [off|WHERE] list the host's Bluetooth controllers; with an\n"
            "                                  argument, set which one the phone's Bluetooth\n"
            "                                  uses: off (a stand-in, the default), wsl\n"
            "                                  (Windows, the PC's own, which Windows does\n"
            "                                  without meanwhile; needs WSL 2 and usbipd), usb,\n"
            "                                  usb:VVVV:PPPP (Windows, a controller bound to\n"
            "                                  WinUSB), hciN (Linux, a controller that is down)\n"
            "                                  or tcp:HOST:PORT (H4 packets over TCP) (kept);\n"
            "                                  or module, the Bluetooth module's own firmware\n"
            "                                  (module:MCUFILE takes it from that file)\n"
            "  ngage-emu network [on|off]      show whether the phone's data connection reaches\n"
            "                                  this computer's network and the Internet, or\n"
            "                                  set it (kept; off is the default)\n"
            "  ngage-emu btaddr [ADDR]         show the phone's Bluetooth address (made at the\n"
            "                                  first start and kept), or keep ADDR, 12 hex\n"
            "                                  digits; a host controller keeps its own\n"
            "  ngage-emu btaddr random|fixed   use a new address at each start, or the kept one\n"
            "                                  again (the default)\n"
            "  ngage-emu btfw MCUFILE [--cycles N] [--format] [--io] [--trace]\n"
            "                 [--break ADDR] [--peek ADDR]\n"
            "                                  run the Bluetooth module's firmware (block\n"
            "                                  0x25 of the MCU file) on its own and show\n"
            "                                  where it stops and its register use\n\n");
    fprintf(stderr,
            "run options:\n"
            "  --headless       no window, run as fast as possible\n"
            "  --cycles N       stop after N CPU cycles\n"
            "  --scale N        window scale of the 640x480 frame (default 1)\n"
            "  --fullscreen     start fullscreen (F11 toggles while running)\n"
            "  --lcd-only       show only the phone's screen, no bezel (small displays)\n"
            "  --lcd-fit        like --lcd-only, stretched to fill the display\n"
            "  --app FILE       stage and start an .exe or .app on the emulated card\n"
            "  --recognizer FILE  boot recognizer for --app (or $NGAGESDK/lib/ngagelink/ngagelink.mdl)\n"
            "  --bsi N          the battery's BSI reading, 0-1023, for this run only:\n"
            "                   461 a Nokia battery (default); 5-49 as on a flasher\n"
            "                   box's service jig starts ENOS in local mode, with no\n"
            "                   user interface\n"
            "  --adc CH N       what the phone's analogue input CH, 0-13, reads, 0-1023, for\n"
            "                   this run only: 12 is the battery's voltage, 6 the BSI (see\n"
            "                   docs/HARDWARE.md, UEM ADC channels); may be repeated\n"
            "  --cpu-mhz N      run the main processor at N MHz, 52-312, instead of 104, set\n"
            "                   as Pulse sets it on a phone; see docs/USAGE.md, CPU speed\n"
            "  --battery SPEC   model the battery instead of a fixed voltage, for example\n"
            "                   \"charge 50\" or \"charge 20 load 350 speed 60\";\n"
            "                   \"charger on\" plugs in the phone's charger (see\n"
            "                   docs/USAGE.md, Battery)\n"
            "  --fault SPEC     inject a hardware fault, for example \"cbus uem low\" or\n"
            "                   \"at 8000000000 power cycle\"; may be repeated (see\n"
            "                   docs/USAGE.md, Fault injection). What such a run changes\n"
            "                   in the flash and on the card is not kept\n"
            "  --keep-damage    keep it all the same\n"
            "  --imei IMEI      use this IMEI for this run only (otherwise a GSM modem's,\n"
            "                   if one is found, or the kept one)\n");
    fprintf(stderr,
            "  --modem WHERE    look for a GSM modem auto, off or on one port, for this\n"
            "                   run only (see ngage-emu modem)\n"
            "  --bluetooth WHERE  the host's Bluetooth controller for this run only (see\n"
            "                   ngage-emu bluetooth)\n"
            "  --controller WHERE  a real N-Gage with PhantomOS's app Gamepad sends its keys:\n"
            "                   its Bluetooth address, or auto (Windows) for a paired one\n"
            "  --network on|off  connect the phone to this computer's network, or not, for\n"
            "                   this run only (see ngage-emu network)\n"
            "  --cid CID        use this memory card CID for this run only (otherwise an\n"
            "                   \"(MMC-ID ...)\" in the card's name, or the kept one; an\n"
            "                   ECP-protected game's own card token goes into it)\n"
            "  --mmc-writable   write the phone's changes to the card back to its folder\n"
            "                   when the run ends (default: they are dropped; a zip file\n"
            "                   is never written; an ECP-protected game's card, else\n"
            "                   write-protected, stays writable)\n"
            "  --firmware NAME  run this installed firmware, by its name or number, instead of\n"
            "                   the selected one, for this run only\n"
            "  --linux FILE     start this Linux image (device/phantomos) instead of a firmware; without\n"
            "                   any firmware installed, phantomos.bin next to the program is started\n"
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
            "  --interpreter    run the phone's code with the interpreter instead of\n"
            "                   translating it to machine code (the run is the same, only\n"
            "                   slower; for checking)\n"
            "  --lenient        raise external aborts on unmapped accesses instead of stopping\n"
            "  --adsp-stand-in  let a stand-in answer for the audio DSP instead of its\n"
            "                   installed firmware (no music then)\n"
            "  --adsp-firmware  run the audio DSP's firmware (the default when installed)\n"
            "  --sim-pin PIN    have the made-up SIM card ask for this PIN, 4 to 8 digits; its\n"
            "                   PUK is 12345678 (without this it asks for none)\n"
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
            "  --fbus [PORT]    serve the phone's FBUS service port, the bytes on the line,\n"
            "                   on 127.0.0.1:PORT (default 2346)\n"
            "  --monitor [PORT]  let ngage-emu-gui or a script watch and change the phone's\n"
            "                   memory and sensor readings, on 127.0.0.1:PORT (default 2347)\n"
            "  --profile        when the run ends, report where the time went (host and\n"
            "                   emulated code) and the phone clock, for finding what is\n"
            "                   slow\n");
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
    /* NGAGE_EMU_DATA names another directory, so a test can run on a copy
     * of the installed firmware and flash changes and leave the user's own
     * phone state alone. */
    const char *env = SDL_getenv("NGAGE_EMU_DATA");
    if (env && *env) {
        size_t n = SDL_strlen(env);
        char *p = NULL;
        int slash = env[n - 1] == '/' || env[n - 1] == '\\';
        SDL_asprintf(&p, "%s%s", env, slash ? "" : "/");
        return p;
    }
    char *p = SDL_GetPrefPath("", "ngage-emu");
    if (!p) {
        fprintf(stderr, "cannot determine the data directory: %s\n", SDL_GetError());
    }
    return p;
}

/* The firmware in use: 0 stands for the selected one. A run keeps to one
 * even if another is selected meanwhile, or its flash changes would end up
 * with that. */
static int chosen_firmware;

/* Its number; 0 if none is installed, -1 on an error, which is shown. */
static int firmware_number(void)
{
    char *dir, err[512];
    int number = chosen_firmware;
    if (!number) {
        dir = data_dir();
        number = dir ? ng_fwlib_selected(dir, err, (int)sizeof err) : -1;
        if (dir && number < 0) {
            fprintf(stderr, "%s\n", err);
        }
        SDL_free(dir);
    }
    return number;
}

/* The path of one of its files, NULL on an error. */
static char *firmware_path(const char *file)
{
    int number = firmware_number();
    char *dir = number < 0 ? NULL : data_dir(), *path = NULL;
    if (dir) {
        path = ng_fwlib_path(dir, number, file);
        SDL_free(dir);
    }
    return path;
}

/* Uses the firmware with this name or number; 0 if there is none. */
static int choose_firmware(const char *name)
{
    NgFirmware *list = (NgFirmware *)malloc(NG_FWLIB_MAX * sizeof *list);
    char *dir = data_dir();
    int n = list && dir ? ng_fwlib_list(dir, list, NG_FWLIB_MAX) : -1;
    int number = n > 0 ? ng_fwlib_find(list, n, name) : 0;
    if (n < 0) {
        fprintf(stderr, "cannot read the installed firmwares: %s\n", SDL_GetError());
    } else if (!number) {
        fprintf(stderr, "no firmware named %s is installed: ngage-emu firmware lists them\n", name);
    } else {
        chosen_firmware = number;
    }
    SDL_free(dir);
    free(list);
    return number != 0;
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

/* Writes a file of the data directory next to the old one and then puts it
 * in its place: a full disk or a crash halfway leaves the old one, which for
 * the kept flash changes is all the phone has saved. */
static int save_file(const char *path, const void *data, size_t size)
{
    char *part = NULL;
    int ok;
    if (SDL_asprintf(&part, "%s.new", path) < 0) {
        return 0;
    }
    ok = SDL_SaveFile(part, data, size) && SDL_RenamePath(part, path);
    if (!ok) {
        char why[256];
        SDL_strlcpy(why, SDL_GetError(), sizeof why);
        SDL_RemovePath(part);
        SDL_SetError("%s", why);
    }
    SDL_free(part);
    return ok;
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
    ok = path && line && save_file(path, line, strlen(line));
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
    if (!path || !save_file(path, line, strlen(line))) {
        fprintf(stderr, "cannot write %s: %s\n", path ? path : "(data directory)", SDL_GetError());
        SDL_free(path);
        return 1;
    }
    SDL_free(path);
    printf("IMEI %s\n", imei);
    return 0;
}

/* Where to look for a GSM modem: the kept setting, "auto" if none. */
static void load_modem_setting(char *out, size_t cap)
{
    if (!load_setting(MODEM_FILE, out, cap) || !out[0]) {
        SDL_strlcpy(out, "auto", cap);
    }
}

/* Looks for a GSM modem where told (auto, off or a port). Returns 1 with
 * its identity, port and rate. */
static int find_modem(const char *where, NgModemInfo *info, char *port, int cap, int *baud)
{
    char err[160];
    if (!SDL_strcasecmp(where, "off")) {
        return 0;
    }
    if (!SDL_strcasecmp(where, "auto")) {
        return ng_modem_find(info, port, cap, baud);
    }
    SDL_strlcpy(port, where, (size_t)cap);
    if (!ng_modem_probe(where, info, baud, err, (int)sizeof err)) {
        ng_log(NG_LOG_WARN, "GSM modem: none on %s: %s", where, err);
        return 0;
    }
    return 1;
}

static void describe_modem(const NgModemInfo *info, const char *port, int baud, char *out, size_t cap)
{
    SDL_snprintf(out, cap, "%s%s%s on %s at %d baud%s%s", info->manufacturer, info->manufacturer[0] ? " " : "",
                 info->model[0] ? info->model : "modem", port, baud, info->revision[0] ? ", software " : "",
                 info->revision);
}

static int cmd_modem(const char *value)
{
    NgSerialPort ports[32];
    NgModemInfo info;
    char where[64], port[64], desc[256];
    int n, i, baud;
    if (value) {
        if (!value[0] || strlen(value) >= sizeof where) {
            fprintf(stderr, "ngage-emu modem: give auto, off or a serial port's name\n");
            return 1;
        }
        if (!save_setting(MODEM_FILE, value)) {
            return 1;
        }
    }
    load_modem_setting(where, sizeof where);
    n = ng_serial_list(ports, (int)(sizeof ports / sizeof ports[0]));
    printf("serial ports:%s\n", n ? "" : " none");
    for (i = 0; i < n; i++) {
        printf("  %-14s %s%s", ports[i].name, ports[i].desc[0] ? ports[i].desc : "(no description)",
               ports[i].usb ? "" : ", not USB");
        if (ports[i].vid) {
            printf(", USB %04X:%04X", ports[i].vid, ports[i].pid);
        }
        printf("%s\n", ng_modem_candidate(&ports[i]) ? ", looked at for a modem" : "");
    }
    if (!SDL_strcasecmp(where, "off")) {
        printf("GSM modem: off (the phone uses the kept IMEI)\n");
        return 0;
    }
    printf("looking for a GSM modem %s%s ...\n", SDL_strcasecmp(where, "auto") ? "on " : "",
           SDL_strcasecmp(where, "auto") ? where : "on USB serial ports");
    if (!find_modem(where, &info, port, (int)sizeof port, &baud)) {
        printf("GSM modem: none found (the phone uses the kept IMEI)\n");
        return 1;
    }
    describe_modem(&info, port, baud, desc, sizeof desc);
    printf("GSM modem: %s\nIMEI %s (the phone uses it while the modem is attached)\n", desc, info.imei);
    return 0;
}

/* ---- the modem console ---- */

static void show_at(void *ctx, int sent, const char *line)
{
    (void)ctx;
    printf("%c %s\n", sent ? '>' : '<', line);
    fflush(stdout);
}

/* The lines typed, read on a thread of their own: reading them waits. */
typedef struct Typed
{
    SDL_Mutex *lock;
    char line[16][256];
    int first, n, end;
} Typed;

static int SDLCALL read_typed(void *ctx)
{
    Typed *t = (Typed *)ctx;
    char s[256];
    while (fgets(s, (int)sizeof s, stdin)) {
        int kept = 0;
        s[strcspn(s, "\r\n")] = 0;
        while (!kept) {
            SDL_LockMutex(t->lock);
            if (t->n < 16) {
                SDL_strlcpy(t->line[(t->first + t->n++) % 16], s, sizeof t->line[0]);
                kept = 1;
            }
            SDL_UnlockMutex(t->lock);
            if (!kept) {
                SDL_Delay(20);
            }
        }
    }
    SDL_LockMutex(t->lock);
    t->end = 1;
    SDL_UnlockMutex(t->lock);
    return 0;
}

/* 1 with a line, 0 when there is none yet, -1 at the end. */
static int next_typed(Typed *t, char *out, size_t cap)
{
    int r = 0;
    SDL_LockMutex(t->lock);
    if (t->n) {
        SDL_strlcpy(out, t->line[t->first], cap);
        t->first = (t->first + 1) % 16;
        t->n--;
        r = 1;
    } else if (t->end) {
        r = -1;
    }
    SDL_UnlockMutex(t->lock);
    return r;
}

/* Commands and answers until the input ends; 0 when the link failed. */
static int run_console(const NgAtLink *link, Typed *t)
{
    static NgAtConsole c;
    char s[256];
    int r;
    ng_at_console_init(&c, link);
    for (;;) {
        r = next_typed(t, s, sizeof s);
        if (r < 0) {
            /* what the last command still answers */
            for (r = 0; r < 10; r++) {
                if (!ng_at_console_poll(&c, 100)) {
                    return 0;
                }
            }
            return 1;
        }
        if (r && s[0] == '!') {
            r = ng_at_console_send(&c, s + 1);
        } else if (r && s[0] && !ng_at_harmless(s)) {
            printf("not sent: this may cost money or change the modem or its SIM card. With ! before it, it is sent: !%s\n", s);
            fflush(stdout);
        } else if (r && s[0]) {
            r = ng_at_console_send(&c, s);
        } else {
            r = 1;
        }
        if (!r || !ng_at_console_poll(&c, 50)) {
            return 0;
        }
    }
}

static int cmd_modem_console(const char *where)
{
    static Typed typed; /* the thread may outlive this function */
    NgModemInfo info;
    NgAtLink link;
    NgSerial *s;
    SDL_Thread *thread;
    char kept[64], port[64], desc[256], err[160];
    int baud, ok;
    load_modem_setting(kept, sizeof kept);
    if (!where) {
        where = kept;
    }
    if (!SDL_strcasecmp(where, "off")) {
        fprintf(stderr, "ngage-emu modem: it is off; name the serial port\n");
        return 1;
    }
    if (strlen(where) >= sizeof port) {
        fprintf(stderr, "ngage-emu modem: there is no such serial port\n");
        return 1;
    }
    ng_at_set_trace(show_at, NULL);
    if (!find_modem(where, &info, port, (int)sizeof port, &baud)) {
        printf("GSM modem: none found\n");
        return 1;
    }
    describe_modem(&info, port, baud, desc, sizeof desc);
    s = ng_serial_open(port, baud, err, (int)sizeof err);
    if (!s) {
        fprintf(stderr, "GSM modem: %s: %s\n", port, err);
        return 1;
    }
    printf("GSM modem: %s\nType AT commands; the end of the input ends this\n", desc);
    fflush(stdout);
    link.ctx = s;
    link.write = ng_serial_write;
    link.read = ng_serial_read;
    typed.lock = SDL_CreateMutex();
    thread = typed.lock ? SDL_CreateThread(read_typed, "typed", &typed) : NULL;
    if (!thread) {
        fprintf(stderr, "ngage-emu modem: %s\n", SDL_GetError());
        ng_serial_close(s);
        return 1;
    }
    ok = run_console(&link, &typed);
    ng_serial_close(s);
    if (ok) {
        SDL_WaitThread(thread, NULL);
        return 0;
    }
    printf("GSM modem: the serial port failed\n");
    fflush(stdout);
    fflush(stderr);
    _Exit(1); /* the thread holds stdin, which exit() would wait for */
}

/* Which host Bluetooth controller to use: the kept setting, "off" if none. */
static void load_bluetooth_setting(char *out, size_t cap)
{
    if (!load_setting(BLUETOOTH_FILE, out, cap) || !out[0]) {
        SDL_strlcpy(out, "off", cap);
    }
}

/* "on" or "off" as 1 or 0, -1 for anything else. */
static int on_off(const char *s)
{
    if (!SDL_strcasecmp(s, "on")) {
        return 1;
    }
    return SDL_strcasecmp(s, "off") ? -1 : 0;
}

static int network_setting(void)
{
    char s[16];
    return load_setting(NETWORK_FILE, s, sizeof s) && on_off(s) == 1;
}

static int cmd_network(const char *value)
{
    if (value) {
        if (on_off(value) < 0) {
            fprintf(stderr, "ngage-emu network: give on or off\n");
            return 1;
        }
        if (!save_setting(NETWORK_FILE, on_off(value) ? "on" : "off")) {
            return 1;
        }
    }
    printf("Network: %s\n", network_setting() ? "on (the phone's data connection uses this computer's network)"
                                              : "off (the phone can connect, but reaches nothing)");
    return 0;
}

static int save_installed(const char *file, const void *data, size_t size, char **where);

/* The Bluetooth module's firmware out of the phone's MCU file, or the kept
 * one (file NULL), malloc'd; NULL with err set. */
static u8 *load_bt_firmware(const char *file, u32 *n, char *err, int errlen)
{
    char *kept = file ? NULL : firmware_path(NG_FW_BT_FILE);
    size_t size = 0;
    NgFwInfo info;
    u8 *data = (file || kept) ? (u8 *)SDL_LoadFile(file ? file : kept, &size) : NULL, *fw = NULL;
    SDL_free(kept);
    *n = 0;
    if (!data) {
        if (file) {
            SDL_snprintf(err, (size_t)errlen, "cannot read %s: %s", file, SDL_GetError());
        } else {
            SDL_snprintf(err, (size_t)errlen, "its firmware is not kept yet: give the MCU file once, "
                                              "ngage-emu bluetooth module:<path of nem440.3c1>");
        }
        return NULL;
    }
    if (file && !ng_fw_check(data, size, &info, err, errlen)) {
        SDL_free(data);
        return NULL;
    }
    fw = (u8 *)malloc(NG_BT_FW_MAX);
    if (!fw) {
        SDL_snprintf(err, (size_t)errlen, "out of memory");
    } else if (file) {
        *n = ng_fw_bt_firmware(data, size, fw);
    } else if (size <= NG_BT_FW_MAX) {
        memcpy(fw, data, size);
        *n = (u32)size;
    }
    SDL_free(data);
    if (fw && !*n) {
        SDL_snprintf(err, (size_t)errlen, "no Bluetooth module firmware in %s", file ? file : NG_FW_BT_FILE);
        free(fw);
        fw = NULL;
    }
    return fw;
}

/* 1 when WHERE names the module's own firmware; *file is the MCU file
 * given with it, or NULL. */
static int is_bt_module(const char *where, const char **file)
{
    *file = NULL;
    if (!SDL_strcasecmp(where, "module")) {
        return 1;
    }
    if (!SDL_strncasecmp(where, "module:", 7) && where[7]) {
        *file = where + 7;
        return 1;
    }
    return 0;
}

/* The module's processor with its firmware, or NULL with err set. */
static NgBtCpu *open_bt_module(const char *file, char *err, int errlen)
{
    u32 n;
    u8 *fw = load_bt_firmware(file, &n, err, errlen);
    NgBtCpu *b = fw ? (NgBtCpu *)malloc(sizeof *b) : NULL;
    if (b && !ng_btcpu_init(b, fw, n)) {
        SDL_snprintf(err, (size_t)errlen, "its firmware does not fit the module's flash");
        free(b);
        b = NULL;
    } else if (fw && !b) {
        SDL_snprintf(err, (size_t)errlen, "out of memory");
    }
    free(fw);
    if (b) {
        ng_btcpu_format_eeprom(b);
    }
    return b;
}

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

/* A Bluetooth address: 12 hex digits, with or without : or - between the
 * bytes. */
static int parse_bt_addr(const char *s, u8 addr[6])
{
    int n;
    for (n = 0; n < 6; n++) {
        int hi, lo;
        if (n && (*s == ':' || *s == '-')) {
            s++;
        }
        hi = hex_digit(s[0]);
        lo = hi < 0 ? -1 : hex_digit(s[1]);
        if (lo < 0) {
            return 0;
        }
        addr[n] = (u8)(hi << 4 | lo);
        s += 2;
    }
    return !*s;
}

/* The file holds the kept address, and " random" after it if each start is
 * to have a new one instead. */
#define BT_ADDR_RANDOM " random"

static int save_bt_addr(const u8 a[6], int random)
{
    char text[32];
    SDL_snprintf(text, sizeof text, "%02X%02X%02X%02X%02X%02X%s", a[0], a[1], a[2], a[3], a[4], a[5],
                 random ? BT_ADDR_RANDOM : "");
    return save_setting(BT_ADDR_FILE, text);
}

/* A new address: Murata's vendor part, as the phone's module has, and a
 * random number for the module's own. */
static void random_bt_addr(u8 addr[6])
{
    SDL_Time now = 0;
    Uint64 seed;
    Uint32 r;
    SDL_GetCurrentTime(&now);
    seed = (Uint64)now ^ SDL_GetPerformanceCounter() << 20;
    r = SDL_rand_bits_r(&seed);
    addr[0] = 0x00;
    addr[1] = 0x60;
    addr[2] = 0x57;
    addr[3] = (u8)(r >> 24);
    addr[4] = (u8)(r >> 16);
    addr[5] = (u8)(r >> 8);
}

/* The kept address; the first time, a new one, which is then kept. Returns
 * whether each start is to have a random one instead. */
static int load_bt_addr(u8 addr[6])
{
    char text[32];
    if (load_setting(BT_ADDR_FILE, text, sizeof text) && text[0]) {
        char *mode = strstr(text, BT_ADDR_RANDOM);
        int random = mode && !strcmp(mode, BT_ADDR_RANDOM);
        if (random) {
            *mode = 0;
        }
        if (parse_bt_addr(text, addr)) {
            return random;
        }
        ng_log(NG_LOG_WARN, "%s holds no Bluetooth address; making a new one", BT_ADDR_FILE);
    }
    random_bt_addr(addr);
    save_bt_addr(addr, 0);
    return 0;
}

static int cmd_btaddr(const char *value)
{
    u8 a[6];
    int random = load_bt_addr(a);
    if (value) {
        random = !strcmp(value, "random");
        if (!random && strcmp(value, "fixed") && !parse_bt_addr(value, a)) {
            fprintf(stderr, "%s is not a Bluetooth address: give 12 hex digits, random or fixed\n", value);
            return 1;
        }
        if (!save_bt_addr(a, random)) {
            return 1;
        }
    }
    printf("Bluetooth address %02X:%02X:%02X:%02X:%02X:%02X%s\n", a[0], a[1], a[2], a[3], a[4], a[5],
           random ? " kept, but each start uses a new random one" : "");
    return 0;
}

static int cmd_bluetooth(const char *value)
{
    char where[96], list[1024], name[96], err[256];
    const char *file;
    NgBtCpu *module;
    if (value && is_bt_module(value, &file)) {
        if (file) {
            char *dst = NULL;
            u32 n;
            u8 *fw = load_bt_firmware(file, &n, err, (int)sizeof err);
            int ok = fw && save_installed(NG_FW_BT_FILE, fw, n, &dst);
            if (!fw) {
                fprintf(stderr, "ngage-emu bluetooth: %s\n", err);
            }
            free(fw);
            SDL_free(dst);
            if (!ok) {
                return 1;
            }
        }
        value = "module";
    }
    if (value) {
        if (!value[0] || strlen(value) >= sizeof where) {
            fprintf(stderr, "ngage-emu bluetooth: give off, module, wsl, usb, usb:VVVV:PPPP, hciN or tcp:HOST:PORT\n");
            return 1;
        }
        if (!save_setting(BLUETOOTH_FILE, value)) {
            return 1;
        }
    }
    load_bluetooth_setting(where, sizeof where);
    printf("Bluetooth controllers the phone can use:%s\n%s", ng_bthost_list(list, (int)sizeof list) ? "" : " none",
           list);
    if (ng_bthost_held(list, (int)sizeof list)) {
        printf("In use by Windows, which can lend one to the phone (ngage-emu bluetooth wsl) and has no\n"
               "Bluetooth meanwhile:\n%s",
               list);
    }
    if (!SDL_strcasecmp(where, "off")) {
        printf("Bluetooth: off (the module's stand-in: start-up tests pass, no radio)\n");
        return 0;
    }
    if (is_bt_module(where, &file)) {
        module = open_bt_module(file, err, (int)sizeof err);
        if (!module) {
            printf("Bluetooth: the module's firmware cannot be used: %s (the stand-in is used instead)\n", err);
            return 1;
        }
        free(module);
        printf("Bluetooth: the module's own firmware (no radio)\n");
        return 0;
    }
    if (!ng_bthost_check(where, name, (int)sizeof name, err, (int)sizeof err)) {
        printf("Bluetooth: %s cannot be used: %s (the stand-in is used instead)\n", where, err);
        return 1;
    }
    printf("Bluetooth: %s\n", name);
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
    char *own_path; /* path again when it is to be freed, or NULL */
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
    in[*n].own_path = NULL;
    in[*n].data = (u8 *)SDL_LoadFile(path, &in[*n].size);
    if (!in[*n].data) {
        if (!quiet) {
            fprintf(stderr, "cannot read %s: %s\n", path, SDL_GetError());
        }
        return 0;
    }
    (*n)++;
    return 1;
}

static void free_inputs(Input *in, int n)
{
    while (n--) {
        SDL_free(in[n].data);
        SDL_free(in[n].own_path);
    }
}

/* Is any firmware installed, even a damaged one? -1 on error. */
static int has_installed_firmware(void)
{
    char *dir = data_dir();
    int first = dir ? ng_fwlib_next(dir, 1) : -1;
    if (dir && first < 0) {
        fprintf(stderr, "cannot read data directory %s: %s\n", dir, SDL_GetError());
    }
    SDL_free(dir);
    return first < 0 ? -1 : first > 0;
}

/* Removes one of the firmware's files, if it is there. */
static int remove_installed(const char *file)
{
    char *dir = data_dir(), err[512];
    int number = firmware_number(), ok = 0;
    if (dir && number >= 0) {
        ok = ng_fwlib_remove_file(dir, number, file, err, (int)sizeof err);
        if (!ok) {
            fprintf(stderr, "%s\n", err);
        }
    }
    SDL_free(dir);
    return ok;
}

static int save_installed(const char *file, const void *data, size_t size, char **where)
{
    char *path = firmware_path(file);
    if (!path || !save_file(path, data, size)) {
        fprintf(stderr, "cannot write %s: %s\n", path ? path : "(data directory)", SDL_GetError());
        SDL_free(path);
        return 0;
    }
    *where = path;
    return 1;
}

/* How to install. */
typedef struct Install
{
    const char *name; /* for the new one, or of the one to replace; or NULL */
    int replace;      /* the one selected or named, instead of adding one */
    int require_main; /* the audio DSP's image alone will not do */
} Install;

/* The number of an installed firmware that is the same as this one, 0 for
 * none. With a name, only the one of that name will do: the same firmware
 * may be there twice, as two phones. */
static int same_firmware(const char *dir, const NgFirmware *list, int n, const char *file, const void *data, size_t size,
                         const char *name)
{
    int i, same = 0;
    for (i = 0; i < n && !same; i++) {
        char *path;
        void *there;
        size_t have = 0;
        if (list[i].from_rom != !strcmp(file, NG_FW_ROM_FILE) || (name && ng_fwlib_find(list, n, name) != list[i].number)) {
            continue;
        }
        path = ng_fwlib_path(dir, list[i].number, file);
        there = path ? SDL_LoadFile(path, &have) : NULL;
        same = there && have == size && !memcmp(there, data, size) ? list[i].number : 0;
        SDL_free(there);
        SDL_free(path);
    }
    return same;
}

/* Writes a firmware to its folder. What another one left there goes first,
 * but only once the new one is on the disk. */
static int write_firmware(const char *file, const void *data, size_t size, int replacing)
{
    char *path = firmware_path(file), *part = NULL;
    int ok = 0;
    if (path && SDL_asprintf(&part, "%s.new", path) >= 0) {
        ok = SDL_SaveFile(part, data, size);
        if (!ok) {
            fprintf(stderr, "cannot write %s: %s\n", part, SDL_GetError());
        }
        ok = ok && remove_installed(NG_FW_CHANGES_FILE) && remove_installed(NG_FW_BT_FILE) &&
             (!replacing || remove_installed(NG_FW_ADSP_FILE)) &&
             remove_installed(strcmp(file, NG_FW_ROM_FILE) ? NG_FW_ROM_FILE : NG_FW_FLASH_FILE);
        if (ok && !SDL_RenamePath(part, path)) {
            fprintf(stderr, "cannot write %s: %s\n", path, SDL_GetError());
            ok = 0;
        }
        if (!ok) {
            SDL_RemovePath(part);
        }
    }
    SDL_free(part);
    SDL_free(path);
    return ok;
}

/* Installs a checked firmware as file, next to the others or in the place of
 * one, and selects it; it is then the one in use. *known is set when it was
 * there already: it keeps its saved state. */
static int place_firmware(const char *file, const void *data, size_t size, const Install *how, int *known)
{
    NgFirmware *list = (NgFirmware *)malloc(NG_FWLIB_MAX * sizeof *list);
    char *dir = data_dir(), *folder = NULL, err[512] = "";
    int n = list && dir ? ng_fwlib_list(dir, list, NG_FWLIB_MAX) : -1, named = 0, number = 0, ok = 0;
    *known = 0;
    if (n < 0) {
        SDL_snprintf(err, sizeof err, "cannot read data directory %s: %s", dir ? dir : "", SDL_GetError());
        goto done;
    }
    if (how->name) {
        named = ng_fwlib_find(list, n, how->name);
    }
    if (how->replace) {
        number = how->name ? named : firmware_number();
        if (number < 0) {
            goto done;
        }
        if (how->name && !named) {
            SDL_snprintf(err, sizeof err, "no firmware named %s is installed", how->name);
            goto done;
        }
    } else {
        number = same_firmware(dir, list, n, file, data, size, how->name);
        if (number) {
            *known = 1;
            chosen_firmware = number;
            ok = ng_fwlib_select(dir, number, err, (int)sizeof err);
            goto done;
        }
        if (named) {
            SDL_snprintf(err, sizeof err, "there is another firmware named %s: give a new name, or --replace to replace it",
                         how->name);
            goto done;
        }
    }
    if (number) {
        fprintf(stderr, "warning: replacing installed firmware removes the old firmware, "
                        "saved C: drive and phone settings, and audio DSP image\n");
        fflush(stderr);
        chosen_firmware = number;
        ok = write_firmware(file, data, size, 1);
    } else {
        number = ng_fwlib_free(dir);
        if (number <= 0) {
            SDL_snprintf(err, sizeof err, number ? "cannot read data directory %s: %s" : "%s has no room for another firmware%s",
                         dir, number ? SDL_GetError() : "");
            goto done;
        }
        /* A bad name is refused before anything is written. */
        if (how->name && !ng_fwlib_check_name(how->name, err, (int)sizeof err)) {
            goto done;
        }
        chosen_firmware = number;
        folder = ng_fwlib_path(dir, number, "");
        if (!folder || !SDL_CreateDirectory(folder)) {
            SDL_snprintf(err, sizeof err, "cannot make %s: %s", folder ? folder : "a folder", SDL_GetError());
            goto done;
        }
        ok = write_firmware(file, data, size, 0);
    }
    /* One that was replaced under its own name keeps that. */
    ok = ok && (how->name ? named || ng_fwlib_rename(dir, number, how->name, err, (int)sizeof err) : ng_fwlib_auto_name(dir, number, err, (int)sizeof err)) &&
         ng_fwlib_select(dir, number, err, (int)sizeof err);
done:
    if (err[0]) {
        fprintf(stderr, "%s\n", err);
    }
    SDL_free(folder);
    SDL_free(dir);
    free(list);
    return ok;
}

/* Says what the firmware in use is, and that it runs from now on. */
static void show_selected(const char *how)
{
    char *dir = data_dir(), text[160];
    NgFirmware f;
    if (dir && ng_fwlib_read(dir, chosen_firmware, &f)) {
        ng_fwlib_describe(&f, text, (int)sizeof text);
        printf("%s %s: %s\n", how, f.name, text);
    }
    SDL_free(dir);
}

static int install_sym_rom(Input *in, const Install *how)
{
    char err[160], *dst;
    NgRomInfo ri;
    int known;
    if (!ng_rom_parse(in->data, in->size, &ri, err, sizeof err)) {
        fprintf(stderr, "%s is neither a Nokia firmware file nor a system ROM: %s\n", in->path, err);
        return 1;
    }
    if (!place_firmware(NG_FW_ROM_FILE, in->data, in->size, how, &known)) {
        return 1;
    }
    if (known) {
        return 0;
    }
    dst = firmware_path(NG_FW_ROM_FILE);
    printf("installed %s\n  -> %s\n", in->path, dst ? dst : "");
    printf("  a SYM.ROM dump fills only the first flash chip; install the firmware\n"
           "  files instead for a complete phone\n");
    print_info(&ri);
    SDL_free(dst);
    return 0;
}

/* Keeps the audio DSP's flash image. */
static int install_adsp(const Input *in)
{
    char *dir = data_dir(), *dst;
    NgFirmware f;
    size_t size = 0;
    void *old;
    if (dir && ng_fwlib_read(dir, firmware_number(), &f) && !f.model->has_adsp) {
        fprintf(stderr, "%s: the %s has no audio DSP\n", f.name, f.model->name);
        SDL_free(dir);
        return 1;
    }
    SDL_free(dir);
    dst = firmware_path(NG_FW_ADSP_FILE);
    old = dst ? SDL_LoadFile(dst, &size) : NULL;
    if (old && (size != in->size || memcmp(old, in->data, size))) {
        fprintf(stderr, "warning: replacing the installed audio DSP image\n");
        fflush(stderr);
    }
    SDL_free(old);
    SDL_free(dst);
    if (!save_installed(NG_FW_ADSP_FILE, in->data, in->size, &dst)) {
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
    char *path = firmware_path(NG_FW_ADSP_FILE);
    SDL_PathInfo pi;
    if (path && !SDL_GetPathInfo(path, &pi)) {
        printf("no audio DSP image installed: install the data package's .USB file too\n"
               "  (for V4.03: E403A400H450.USB); the phone still runs without it for now\n");
    }
    SDL_free(path);
}

static int install_firmware(Input *in, int n, const Install *how)
{
    char err[160], *dst;
    int i, mcu = -1, packs = 0, known, ok;
    u8 *image;
    const NgModel *hw = NULL;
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
        fprintf(stderr, "the MCU file is missing (for V4.03: nem440.3c1, for the QD's V4.60: RH2946.0C1)\n");
        return 1;
    }
    for (i = 0; i < n; i++) {
        if (!in[i].fw.hw) {
            continue;
        }
        if (hw && in[i].fw.hw != hw) {
            fprintf(stderr, "%s is for the %s (%s), but the files before it are for the %s (%s)\n", in[i].path,
                    in[i].fw.hw->name, in[i].fw.hw->type, hw->name, hw->type);
            return 1;
        }
        hw = in[i].fw.hw;
    }
    if (!hw) {
        fprintf(stderr, "%s does not show which N-Gage it is for\n", in[mcu].path);
        return 1;
    }
    if (!packs) {
        fprintf(stderr, "the language pack is missing (for V4.03: nem440.326, for the QD's V4.60: RH2946.0S5); "
                        "the phone needs both\n");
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
    ng_fw_apply(in[mcu].data, in[mcu].size, hw, image);
    for (i = 0; i < n; i++) {
        if (i != mcu) {
            ng_fw_apply(in[i].data, in[i].size, hw, image);
        }
    }
    if (ng_fw_decode(image, err, (int)sizeof err) < 0) {
        fprintf(stderr, "%s\n", err);
        free(image);
        return 1;
    }
    if (!ng_rom_parse_header(image, NG_FLASH_IMAGE_SIZE, &ri, err, sizeof err)) {
        fprintf(stderr, "these files do not make an N-Gage system ROM: %s\n", err);
        free(image);
        return 1;
    }
    ok = place_firmware(NG_FW_FLASH_FILE, image, NG_FLASH_IMAGE_SIZE, how, &known);
    free(image);
    if (!ok) {
        return 1;
    }
    /* The Bluetooth module's firmware, for "ngage-emu bluetooth module". */
    {
        u8 *bt = (u8 *)malloc(NG_BT_FW_MAX);
        u32 size = bt ? ng_fw_bt_firmware(in[mcu].data, in[mcu].size, bt) : 0;
        char *bt_dst = NULL;
        ok = size ? save_installed(NG_FW_BT_FILE, bt, size, &bt_dst) : remove_installed(NG_FW_BT_FILE);
        free(bt);
        SDL_free(bt_dst);
        if (!ok) {
            return 1;
        }
    }
    if (known) {
        return 0;
    }
    dst = firmware_path(NG_FW_FLASH_FILE);
    for (i = 0; i < n; i++) {
        printf("%s %s (%s, %lu blocks)\n", i == mcu ? "MCU file     " : "language pack",
               in[i].path, in[i].fw.name, (unsigned long)in[i].fw.blocks);
    }
    printf("installed the flash of the %s (%s), %d chips\n  -> %s\n", hw->name, hw->type, hw->chips, dst ? dst : "");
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

static int install_files(int argc, char **argv, const Install *how, int *adsp_only)
{
    Input in[MAX_INPUTS], adsp, rom;
    char err[160], **names = NULL;
    int i, k, n = 0, code = 1, fw = 0, have_adsp = 0, have_rom = 0;
    SDL_PathInfo pi;
    NgRomInfo ri;

    memset(&adsp, 0, sizeof adsp);
    memset(&rom, 0, sizeof rom);
    if (argc == 1 && SDL_GetPathInfo(argv[0], &pi) && pi.type == SDL_PATHTYPE_DIRECTORY) {
        /* A folder: take the firmware files and the audio DSP image in it. */
        int count = 0;
        names = SDL_GlobDirectory(argv[0], "*", 0, &count);
        if (!names) {
            fprintf(stderr, "cannot read firmware folder %s: %s\n", argv[0], SDL_GetError());
            goto done;
        }
        for (i = 0; i < count; i++) {
            char *path = NULL;
            const char *ext = SDL_strrchr(names[i], '.');
            /* The service software's files for erasing the settings, next to
             * a QD's firmware: such as erase_pmm_plain_amd.fia. */
            if (ext && !SDL_strcasecmp(ext, ".fia")) {
                continue;
            }
            SDL_asprintf(&path, "%s/%s", argv[0], names[i]);
            if (!path || !SDL_GetPathInfo(path, &pi) || pi.type != SDL_PATHTYPE_FILE ||
                pi.size < 9 || !add_input(in, &n, path, 1)) {
                SDL_free(path);
                continue;
            }
            in[n - 1].own_path = path;
            if (!have_adsp && is_adsp(&in[n - 1])) {
                adsp = in[--n];
                have_adsp = 1;
                continue;
            }
            if (!have_rom && !SDL_strcasecmp(names[i], NG_FW_ROM_FILE) &&
                ng_rom_parse(in[n - 1].data, in[n - 1].size, &ri, err, sizeof err)) {
                rom = in[--n];
                have_rom = 1;
                continue;
            }
            if (in[n - 1].data[0] != 0xA2 ||
                !ng_fw_check(in[n - 1].data, in[n - 1].size, &in[n - 1].fw, err, (int)sizeof err)) {
                n--;
                SDL_free(in[n].data);
                SDL_free(path);
                continue;
            }
            /* Which of several belong together, only the user knows. */
            for (k = 0; k < n - 1 && in[k].fw.has_loader != in[n - 1].fw.has_loader; k++) {
            }
            if (k < n - 1) {
                fprintf(stderr, "%s holds more than one %s, such as %s and %s: give the files to install by name\n", argv[0],
                        in[k].fw.has_loader ? "MCU file" : "language pack", in[k].path, in[n - 1].path);
                goto done;
            }
        }
        if (!n && have_rom) {
            code = install_sym_rom(&rom, how);
            if (!code && have_adsp) {
                code = install_adsp(&adsp);
            }
            goto done;
        }
        if (!n && (!have_adsp || how->require_main)) {
            fprintf(stderr, "%s holds no main firmware files\n", argv[0]);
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
            code = install_sym_rom(&in[0], how);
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
    /* The audio DSP's image alone leaves the installed firmware as it is,
     * and the one that is selected. */
    if (!n && how->name && !choose_firmware(how->name)) {
        goto done;
    }
    *adsp_only = !n;
    code = n ? install_firmware(in, n, how) : 0;
    if (!code) {
        const NgModel *hw = n ? in[0].fw.hw : NULL;
        if (have_adsp && hw && !hw->has_adsp) {
            printf("%s is left out: the %s has no audio DSP\n", adsp.path, hw->name);
        } else if (have_adsp) {
            code = install_adsp(&adsp);
        } else if (!hw || hw->has_adsp) {
            note_missing_adsp();
        }
    }
done:
    SDL_free(names);
    free_inputs(in, n);
    free_inputs(&adsp, 1);
    free_inputs(&rom, 1);
    return code;
}

static int cmd_install(int argc, char **argv, const Install *how)
{
    int adsp_only = 0, code = install_files(argc, argv, how, &adsp_only);
    /* The front-end knows by this last line that it went well. */
    if (!code && adsp_only) {
        if (!chosen_firmware) {
            chosen_firmware = firmware_number();
        }
        if (chosen_firmware > 0) {
            show_selected("installed for");
        } else {
            printf("installed for the first firmware, which is still to come\n");
        }
    } else if (!code) {
        show_selected("selected");
    }
    fflush(stdout);
    chosen_firmware = 0;
    return code;
}

typedef struct FirmwareDialog
{
    SDL_AtomicInt done;
    char *folder;
    char error[256];
} FirmwareDialog;

static void SDLCALL firmware_folder_selected(void *userdata, const char *const *files, int filter)
{
    FirmwareDialog *dialog = (FirmwareDialog *)userdata;
    (void)filter;
    if (!files) {
        const char *error = SDL_GetError();
        SDL_strlcpy(dialog->error, *error ? error : "the folder dialog failed", sizeof dialog->error);
    } else if (files[0]) {
        dialog->folder = SDL_strdup(files[0]);
        if (!dialog->folder) {
            SDL_strlcpy(dialog->error, "out of memory", sizeof dialog->error);
        }
    }
    SDL_SetAtomicInt(&dialog->done, 1);
}

/* The first firmware from a folder next to the program, named as the service
 * software names its folders: NEM-4, or RH-29 when there is none or nothing
 * in it. 1 when installed, 0 when there is no such folder, -1 on error: then
 * the other model is not taken in its place. */
static int install_from_program_folder(const Install *how)
{
    static const char *const folders[] = { "NEM-4", "RH-29" };
    const char *base = SDL_GetBasePath();
    size_t i;
    for (i = 0; base && i < SDL_arraysize(folders); i++) {
        char *path = NULL, **names;
        int count = 0, code;
        SDL_PathInfo pi;
        SDL_asprintf(&path, "%s%s", base, folders[i]);
        if (!path) {
            return -1;
        }
        if (!SDL_GetPathInfo(path, &pi) || pi.type != SDL_PATHTYPE_DIRECTORY) {
            SDL_free(path);
            continue;
        }
        names = SDL_GlobDirectory(path, "*", 0, &count);
        SDL_free(names);
        if (names && !count) {
            SDL_free(path);
            continue;
        }
        printf("no firmware installed: taking the one in %s\n", path);
        fflush(stdout);
        code = cmd_install(1, &path, how);
        SDL_free(path);
        return code ? -1 : 1;
    }
    return 0;
}

static int prompt_for_firmware(const Install *given)
{
    Install how = *given;
    FirmwareDialog dialog = { 0 };
    int code;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "cannot open firmware folder dialog: %s\n", SDL_GetError());
        return 1;
    }
    SDL_ShowOpenFolderDialog(firmware_folder_selected, &dialog, NULL, NULL, false);
    while (!SDL_GetAtomicInt(&dialog.done)) {
        SDL_PumpEvents();
        SDL_Delay(20);
    }
    if (!dialog.folder) {
        if (dialog.error[0]) {
            fprintf(stderr, "cannot select firmware folder: %s\n", dialog.error);
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Firmware setup", dialog.error, NULL);
        } else {
            fprintf(stderr, "firmware selection cancelled\n");
        }
        SDL_Quit();
        return 1;
    }
    how.require_main = 1;
    code = cmd_install(1, &dialog.folder, &how);
    SDL_free(dialog.folder);
    if (code) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Firmware setup",
                                 "Firmware installation failed. Check the console for details.", NULL);
    }
    SDL_Quit();
    return code;
}

/* The installed audio DSP image into the machine; 0 when there is none
 * (the phone runs without it for now) or it is damaged. */
static int load_installed_adsp(NgMachine *m)
{
    char *path = firmware_path(NG_FW_ADSP_FILE), err[160];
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
    char *path = firmware_path(NG_FW_FLASH_FILE);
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
    path = firmware_path(NG_FW_ROM_FILE);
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
        memcpy(image, data, size < ROM_DUMP_MAX ? size : ROM_DUMP_MAX);
        *from_rom = 1;
    }
    SDL_free(data);
    return image;
}

/* Boots the audio DSP alone and runs it until it meets something not
 * modelled (or for --cycles N), then shows where it is. */
/* Runs the Bluetooth module's firmware on its own and shows where it
 * stops and which registers it used. */
/* Runs the module until the phone's status shows one of `bits`, for at
 * most a second of module time. Returns the status, 0 on time-out. */
static u16 btfw_wait(NgBtCpu *b, u16 bits)
{
    int n;
    for (n = 0; n < 1000; n++) {
        if (b->ph_status & bits) {
            return b->ph_status;
        }
        ArmStop st = ng_btcpu_run(b, NG_BTCPU_HZ / 1000u);
        if (st != ARM_STOP_NONE && st != ARM_STOP_BUDGET) {
            break;
        }
    }
    return (u16)(b->ph_status & bits);
}

/* Sends one HCI command to the module as btldd.ldd does (wake, header,
 * data, header) and prints what comes back. */
static void btfw_command(NgBtCpu *b, const u8 *cmd, unsigned n)
{
    u8 msg[300];
    unsigned len = n + 2, i;
    u16 ok;
    msg[0] = 1;
    msg[1] = 0;
    memcpy(msg + 2, cmd, n);
    if (len & 1u) {
        msg[len] = 0;
    }
    ng_btcpu_link_write(b, 10, 0x8000u);
    ok = btfw_wait(b, 0x40);
    printf("wake: %s, header %04X\n", ok ? "granted" : "no answer", ng_btcpu_link_read(b, 8));
    ng_btcpu_link_write(b, 8, (u16)(0x8000u | len));
    ok = btfw_wait(b, 0x40);
    printf("send %u: %s, header %04X\n", len, ok ? "answered" : "no answer", ng_btcpu_link_read(b, 8));
    for (i = 0; i < len; i += 2) {
        ng_btcpu_link_write(b, 0, (u16)(msg[i] << 8 | msg[i + 1]));
    }
    ng_btcpu_link_write(b, 8, (u16)(0xC000u | len));
    ok = btfw_wait(b, 0x40);
    printf("sent: %s, header %04X\n", ok ? "answered" : "no answer", ng_btcpu_link_read(b, 8));
    /* everything it says, until it is quiet for a second */
    for (ok = 0; btfw_wait(b, 0x10); ok = 1) {
        u16 m = ng_btcpu_link_read(b, 1);
        printf("message %u:", m);
        for (i = 0; i < m; i += 2) {
            u16 w = ng_btcpu_link_read(b, 0);
            printf(" %02X %02X", w >> 8, w & 0xFF);
        }
        printf("\n");
    }
    if (!ok) {
        printf("no message (status %04X)\n", b->ph_status);
    }
}

static int cmd_btfw(int argc, char **argv)
{
    NgBtCpu *b;
    NgFwInfo info;
    const char *file = NULL;
    u64 cycles = 13000000ull;
    int i, trace = 0, io_log = 0, nbreak = 0, format = 0, npeek = 0, ncmd = 0;
    const char *cmds[8];
    u32 peeks[8];
    u32 breaks[8];
    size_t size = 0;
    u8 *data, *fw;
    u32 n;
    char err[200];
    ArmStop stop;
    for (i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--trace")) {
            trace = 1;
        } else if (!strcmp(argv[i], "--io")) {
            io_log = 1;
        } else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) {
            cycles = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--peek") && i + 1 < argc && npeek < 8) {
            peeks[npeek++] = (u32)strtoul(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--hci") && i + 1 < argc && ncmd < 8) {
            cmds[ncmd++] = argv[++i];
        } else if (!strcmp(argv[i], "--format")) {
            format = 1;
        } else if (!strcmp(argv[i], "--break") && i + 1 < argc && nbreak < 8) {
            breaks[nbreak++] = (u32)strtoul(argv[++i], NULL, 0);
        } else if (!file && argv[i][0] != '-') {
            file = argv[i];
        } else {
            usage();
            return 1;
        }
    }
    if (!file) {
        fprintf(stderr, "ngage-emu btfw: give the phone's MCU file (such as nem440.3c1)\n");
        return 1;
    }
    data = (u8 *)SDL_LoadFile(file, &size);
    if (!data || !ng_fw_check(data, size, &info, err, (int)sizeof err)) {
        fprintf(stderr, "%s: %s\n", file, data ? err : SDL_GetError());
        SDL_free(data);
        return 1;
    }
    fw = (u8 *)malloc(NG_BT_FW_MAX);
    b = (NgBtCpu *)malloc(sizeof *b);
    n = fw ? ng_fw_bt_firmware(data, size, fw) : 0;
    SDL_free(data);
    if (!n || !b || !ng_btcpu_init(b, fw, n)) {
        fprintf(stderr, "%s: no Bluetooth module firmware in it\n", file);
        free(fw);
        free(b);
        return 1;
    }
    free(fw);
    printf("Bluetooth module firmware: %u bytes\n", (unsigned)n);
    b->log_io = io_log;
    b->cpu.trace = trace;
    b->cpu.trace_from = ncmd ? cycles : 0; /* the commands, not the start */
    if (trace) {
        ng_log_set_level(NG_LOG_TRACE);
    }
    if (format) {
        ng_btcpu_format_eeprom(b);
    }
    for (i = 0; i < nbreak; i++) {
        arm_bp_add(&b->cpu, breaks[i]);
    }
    stop = ng_btcpu_run(b, cycles);
    if (b->ph_status & 0x80u) {
        printf("reset done, reason %X\n", ng_btcpu_link_read(b, 9));
    }
    for (i = 0; i < ncmd; i++) {
        u8 cmd[256];
        unsigned k = 0;
        const char *p = cmds[i];
        while (p[0] && p[1] && k < sizeof cmd) {
            char hex[3];
            hex[0] = p[0];
            hex[1] = p[1];
            hex[2] = 0;
            cmd[k++] = (u8)strtoul(hex, NULL, 16);
            p += 2;
        }
        printf("command %s\n", cmds[i]);
        btfw_command(b, cmd, k);
    }
    printf("stopped (%d) after %llu cycles at pc %08X\n", (int)stop, (unsigned long long)b->cpu.cycles, b->cpu.pc);
    arm_dump(&b->cpu);
    for (i = 0; i < npeek; i++) {
        printf("%08X:", peeks[i]);
        for (n = 0; n < 8; n++) {
            u32 w = 0;
            arm_peek(&b->cpu, peeks[i] + 4 * n, 4, &w);
            printf(" %08X", w);
        }
        printf("\n");
    }
    printf("stack:");
    for (n = 0; n < 16; n++) {
        u32 w = 0;
        arm_peek(&b->cpu, b->cpu.r[13] + 4 * n, 4, &w);
        printf(" %08X", w);
    }
    printf("\n");
    for (n = 0; n < NG_BTCPU_IO_SIZE / 2; n++) {
        if (b->io_reads[n] || b->io_writes[n]) {
            printf("  %05X  %8u reads %8u writes  last %04X\n", (unsigned)(NG_BTCPU_IO_BASE + 2 * n),
                   (unsigned)b->io_reads[n], (unsigned)b->io_writes[n], b->io[n]);
        }
    }
    free(b);
    return 0;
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
            c55x_settle(c); /* c is looked at directly here */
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
    const NgModel *hw;
    char err[160], *path;
    NgRomInfo ri;
    if (!image) {
        return 1;
    }
    if (!ng_rom_parse_header(image, NG_FLASH_IMAGE_SIZE, &ri, err, sizeof err)) {
        fprintf(stderr, "the installed firmware is damaged: %s\n", err);
        SDL_free(image);
        return 1;
    }
    if (!chosen_firmware) {
        chosen_firmware = firmware_number();
    }
    show_selected("firmware");
    path = firmware_path(from_rom ? NG_FW_ROM_FILE : NG_FW_FLASH_FILE);
    printf("%s %s\n", from_rom ? "system ROM dump (first flash chip only)" : "firmware", path);
    print_info(&ri);
    hw = ng_model_of_image(image);
    SDL_free(path);
    SDL_free(image);
    if (!hw->has_adsp) {
        printf("audio DSP: the %s has none\n", hw->name);
        return 0;
    }
    path = firmware_path(NG_FW_ADSP_FILE);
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

/* Lists the installed firmwares, the selected one marked. */
static int list_firmwares(void)
{
    NgFirmware *list = (NgFirmware *)malloc(NG_FWLIB_MAX * sizeof *list);
    char *dir = data_dir(), text[160], err[512];
    int n = list && dir ? ng_fwlib_list(dir, list, NG_FWLIB_MAX) : -1, i, selected;
    if (n < 0) {
        fprintf(stderr, "cannot read the installed firmwares: %s\n", SDL_GetError());
    } else if (!n) {
        printf("no firmware installed. Run: ngage-emu install <folder with nem440.3c1 and nem440.326>\n");
    } else {
        selected = ng_fwlib_selected(dir, err, (int)sizeof err);
        for (i = 0; i < n; i++) {
            ng_fwlib_describe(&list[i], text, (int)sizeof text);
            printf("%c %2d  %s: %s\n", list[i].number == selected ? '*' : ' ', list[i].number, list[i].name, text);
        }
        if (selected < 0) {
            fprintf(stderr, "%s\n", err);
        } else {
            printf("* runs; ngage-emu firmware NAME selects another\n");
        }
    }
    SDL_free(dir);
    free(list);
    return n < 0;
}

/* "firmware [NAME]", "firmware rename NAME NEW", "firmware remove NAME [--yes]" */
static int cmd_firmware(int argc, char **argv)
{
    char *dir, err[512] = "";
    NgFirmware f;
    const int renaming = argc == 3 && !strcmp(argv[0], "rename");
    const int removing = (argc == 2 || (argc == 3 && !strcmp(argv[2], "--yes"))) && !strcmp(argv[0], "remove");
    int ok = 0;
    if (!argc) {
        return list_firmwares();
    }
    if (argc != 1 && !renaming && !removing) {
        usage();
        return 1;
    }
    if (!choose_firmware(argv[argc == 1 ? 0 : 1])) {
        return 1;
    }
    dir = data_dir();
    if (dir && ng_fwlib_read(dir, chosen_firmware, &f)) {
        if (renaming) {
            ok = ng_fwlib_rename(dir, chosen_firmware, argv[2], err, (int)sizeof err);
        } else if (!removing) {
            ok = ng_fwlib_select(dir, chosen_firmware, err, (int)sizeof err);
        } else if (f.has_changes && argc == 2) {
            SDL_snprintf(err, sizeof err, "%s has a saved C: drive and phone settings, which would be lost: "
                                          "add --yes to remove it all the same",
                         f.name);
        } else {
            ok = ng_fwlib_remove(dir, chosen_firmware, err, (int)sizeof err);
        }
    }
    SDL_free(dir);
    if (!ok) {
        fprintf(stderr, "%s\n", err[0] ? err : "cannot read the firmware");
    } else if (removing) {
        printf("removed %s\n", f.name);
        chosen_firmware = 0;
        return list_firmwares();
    } else {
        show_selected(renaming ? "renamed to" : "selected");
    }
    chosen_firmware = 0;
    return !ok;
}

/* Puts the kept flash changes (NG_FW_CHANGES_FILE) into image. */
static void load_flash_changes(u8 *image)
{
    char *path = firmware_path(NG_FW_CHANGES_FILE);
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
 * firmware in NG_FW_CHANGES_FILE. */
static void save_changes(NgMachine *m, const u8 *installed)
{
    char *path = firmware_path(NG_FW_CHANGES_FILE);
    const size_t rec = 4 + CHANGES_BLOCK, head = sizeof CHANGES_MAGIC - 1;
    u8 *out = (u8 *)malloc(head + rec * (NG_FLASH_IMAGE_SIZE / CHANGES_BLOCK));
    size_t n = head;
    u32 off;
    if (!path || !out) {
        SDL_free(path);
        free(out);
        return;
    }
    memcpy(out, CHANGES_MAGIC, head);
    for (off = 0; off < NG_FLASH_IMAGE_SIZE; off += CHANGES_BLOCK) {
        const NgFlash *f;
        const u8 *now;
        u32 at;
        f = &m->flash[ng_model_chip(m->model, off, &at)];
        now = f->ram ? f->ram + at : m->rom + off;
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
    } else if (!save_file(path, out, n)) {
        fprintf(stderr, "cannot write %s: %s\n", path, SDL_GetError());
    } else {
        ng_log(NG_LOG_INFO, "flash changes kept in %s: %lu blocks", path,
               (unsigned long)((n - head) / rec));
    }
    free(out);
    SDL_free(path);
}

static void save_flash_changes(NgMachine *m, const u8 *installed)
{
    /* The firmware may have been replaced or removed while the phone ran;
     * the changes would make a mixture of another one. */
    int from_rom;
    u8 *there = load_installed_flash(&from_rom);
    const int same = there && !memcmp(there, installed, NG_FLASH_IMAGE_SIZE);
    SDL_free(there);
    if (!same) {
        ng_log(NG_LOG_WARN, "the firmware was replaced or removed while the phone ran: what the phone saved is not kept");
        return;
    }
    save_changes(m, installed);
}

/* Writes the LCD picture to a BMP file. */
static void save_screenshot(NgMachine *m, const char *path)
{
    SDL_Surface *s = SDL_CreateSurfaceFrom(NG_LCD_W, NG_LCD_H,
                                           m->model->lcd_bits == 16 ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_XRGB4444,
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

/* What the gateway has for the phone. */
static int net_to_phone(void *ctx, const u8 *pkt, u32 n)
{
    return ng_gprs_ip_in((NgGprs *)ctx, pkt, n);
}

/* Linux for the phone (device/phantomos), next to the program. NULL if it is not there. */
static char *program_linux(void)
{
    const char *base = SDL_GetBasePath();
    char *path = NULL;
    SDL_PathInfo pi;
    if (base && SDL_asprintf(&path, "%sphantomos.bin", base) >= 0 && SDL_GetPathInfo(path, &pi) && pi.type == SDL_PATHTYPE_FILE) {
        return path;
    }
    SDL_free(path);
    return NULL;
}

static int run_phone(int argc, char **argv)
{
    NgHostOptions opt;
    const char *app_dir = NULL, *imei_arg = NULL, *cid_arg = NULL, *shot = NULL, *modem_arg = NULL, *sim_pin = NULL;
    char modem_port[64] = "";
    NgModemInfo modem;
    int modem_baud = 0;
    const char *bt_arg = NULL, *pad_arg = NULL, *firmware = NULL, *linux_arg = NULL;
    u8 *linux_image = NULL; /* it runs instead of a firmware */
    size_t linux_size = 0;
    NgBtHostLink *bt_link = NULL;
    int net_on = -1; /* -1: as kept */
    const char *battery = NULL;
    u32 cpu_dpll = 0, cpu_hz = 0;
    char battery_err[128];
    int adc[NG_ADC_CHANNELS]; /* -1: as a phone on its battery */
    const char *fault[NG_FAULT_MAX];
    int faults = 0, keep_damage = 0;
    NgBtCpu *bt_module = NULL;
    const char *app = NULL, *recognizer = NULL;
    char *default_recognizer = NULL;
    char imei[NG_IMEI_DIGITS + 1], err[256], cid_hex[2 * NG_CID_BYTES + 1], cid_desc[160];
    u8 cid[NG_CID_BYTES];
    int i, trace = 0, lenient = 0, verbose = 0, code, from_rom, fresh = 0, adsp_stand_in = 0, writable = 0, ecp,
           from_name = 0, idle_skip = 1, interpreter = 0, trace_mmcif = 0;
    u8 token[NG_ECP_TOKEN];
    NgCard card;
    const NgCardFile *nokia_dat;
    u64 trace_from = 0;
    u8 *flash, *image;
    NgMachine *m;

    memset(&opt, 0, sizeof opt);
    for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
        adc[i] = -1;
    }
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
        } else if (!strcmp(argv[i], "--interpreter")) {
            interpreter = 1;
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
        } else if (!strcmp(argv[i], "--fbus")) {
            opt.fbus_port = NG_FBUS_DEFAULT_PORT;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                opt.fbus_port = atoi(argv[++i]);
                if (opt.fbus_port < 1 || opt.fbus_port > 65535) {
                    fprintf(stderr, "--fbus: the port must be 1 to 65535\n");
                    return 1;
                }
            }
        } else if (!strcmp(argv[i], "--monitor")) {
            opt.mon_port = NG_MON_DEFAULT_PORT;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                opt.mon_port = atoi(argv[++i]);
                if (opt.mon_port < 1 || opt.mon_port > 65535) {
                    fprintf(stderr, "--monitor: the port must be 1 to 65535\n");
                    return 1;
                }
            }
        } else if (!strcmp(argv[i], "--verbose")) {
            verbose = 1;
        } else if (!strcmp(argv[i], "--adsp-firmware")) {
            adsp_stand_in = 0;
        } else if (!strcmp(argv[i], "--adsp-stand-in")) {
            adsp_stand_in = 1;
        } else if (!strcmp(argv[i], "--cdsp-firmware")) {
            /* It always does since 2026-12-28; still accepted. */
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
        } else if (!strcmp(argv[i], "--firmware") && i + 1 < argc) {
            firmware = argv[++i];
        } else if (!strcmp(argv[i], "--linux") && i + 1 < argc) {
            linux_arg = argv[++i];
        } else if (!strcmp(argv[i], "--fresh")) {
            fresh = 1;
        } else if (!strcmp(argv[i], "--fullscreen")) {
            opt.fullscreen = 1;
        } else if (!strcmp(argv[i], "--lcd-only")) {
            opt.lcd_only = 1;
        } else if (!strcmp(argv[i], "--lcd-fit")) {
            opt.lcd_fit = 1;
        } else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) {
            opt.max_cycles = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
            opt.scale = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--app") && i + 1 < argc) {
            app = argv[++i];
        } else if (!strcmp(argv[i], "--recognizer") && i + 1 < argc) {
            recognizer = argv[++i];
        } else if (!strcmp(argv[i], "--sim-pin") && i + 1 < argc) {
            sim_pin = argv[++i];
        } else if (!strcmp(argv[i], "--imei") && i + 1 < argc) {
            imei_arg = argv[++i];
        } else if (!strcmp(argv[i], "--bsi") && i + 1 < argc) {
            char *end;
            long v = strtol(argv[++i], &end, 0);
            if (*end || v < 0 || v > 1023) {
                fprintf(stderr, "--bsi takes a 10-bit reading, 0-1023\n");
                return 1;
            }
            adc[NG_ADC_BSI] = (int)v;
        } else if (!strcmp(argv[i], "--adc") && i + 2 < argc) {
            char *end, *end2;
            long ch = strtol(argv[++i], &end, 0), v = strtol(argv[++i], &end2, 0);
            if (*end || *end2 || ch < 0 || ch >= (long)NG_ADC_CHANNELS || v < 0 || v > (long)NG_ADC_MAX) {
                fprintf(stderr, "--adc takes a channel, 0-13, and a 10-bit reading, 0-1023\n");
                return 1;
            }
            adc[ch] = (int)v;
        } else if (!strcmp(argv[i], "--cpu-mhz") && i + 1 < argc) {
            char *end;
            double mhz = strtod(argv[++i], &end);
            cpu_dpll = end != argv[i] && !*end ? ng_cpu_dpll(mhz, &cpu_hz) : 0;
            if (!cpu_dpll) {
                fprintf(stderr, "--cpu-mhz takes a clock in MHz, %d-%d\n", NG_CPU_MHZ_MIN, NG_CPU_MHZ_MAX);
                return 1;
            }
        } else if (!strcmp(argv[i], "--battery") && i + 1 < argc) {
            battery = argv[++i];
        } else if (!strcmp(argv[i], "--fault") && i + 1 < argc) {
            if (faults == NG_FAULT_MAX) {
                fprintf(stderr, "--fault: at most %d of them\n", NG_FAULT_MAX);
                return 1;
            }
            fault[faults++] = argv[++i];
        } else if (!strcmp(argv[i], "--keep-damage")) {
            keep_damage = 1;
        } else if (!strcmp(argv[i], "--modem") && i + 1 < argc) {
            modem_arg = argv[++i];
        } else if (!strcmp(argv[i], "--bluetooth") && i + 1 < argc) {
            bt_arg = argv[++i];
        } else if (!strcmp(argv[i], "--controller") && i + 1 < argc) {
            pad_arg = argv[++i];
        } else if (!strcmp(argv[i], "--network") && i + 1 < argc && on_off(argv[i + 1]) >= 0) {
            net_on = on_off(argv[++i]);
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
    if (app && writable) {
        fprintf(stderr, "--app cannot be combined with --mmc-writable\n");
        return 1;
    }
    if (linux_arg && (app || firmware)) {
        fprintf(stderr, "--linux cannot be combined with --app or --firmware\n");
        return 1;
    }
    if (!app_dir && writable) {
        fprintf(stderr, "--mmc-writable requires a card folder\n");
        return 1;
    }
    if (battery) {
        if (!ng_battery_check(battery, battery_err, (int)sizeof battery_err)) {
            fprintf(stderr, "--battery %s: %s\n", battery, battery_err);
            return 1;
        }
        if (adc[NG_ADC_VBAT] >= 0 || adc[NG_ADC_VCHAR] >= 0 || adc[NG_ADC_ICHAR] >= 0) {
            fprintf(stderr, "--battery sets the voltages of battery and charger and the charging current:\n"
                            "it cannot be combined with --adc 12, 9 or 10\n");
            return 1;
        }
    }
    if (opt.gdb_wait == 2) {
        static const u8 marker[] = { 0x08, 0x80, 0xA0, 0xE1, 0x09, 0x90, 0xA0, 0xE1,
                                     0x0A, 0xA0, 0xA0, 0xE1, 0x0B, 0xB0, 0xA0, 0xE1,
                                     0x1E, 0xFF, 0x2F, 0xE1 };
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
    {
        int installed = linux_arg ? 1 : has_installed_firmware();
        const Install add = { NULL, 0, 1 };
        char *path = NULL;
        if (!installed && install_from_program_folder(&add) > 0) {
            installed = 1;
        }
        if (!installed && !app && !firmware && (path = program_linux()) != NULL) {
            printf("no firmware installed: starting Linux. To add one, run: ngage-emu install\n");
            linux_arg = path;
        } else if (installed < 0 || (!installed && !opt.headless && prompt_for_firmware(&add))) {
            return 1;
        }
        if (linux_arg) {
            linux_image = (u8 *)SDL_LoadFile(linux_arg, &linux_size);
            if (!linux_image || !linux_size || linux_size > NG_BOOT_MAX) {
                fprintf(stderr, "cannot start %s: %s\n", linux_arg, linux_image ? "it is empty or too large" : SDL_GetError());
                SDL_free(linux_image);
                SDL_free(path);
                return 1;
            }
            ng_log(NG_LOG_INFO, "starting %s; the phone's flash is empty", linux_arg);
            fresh = 1; /* there is no firmware that what is written there could belong to */
        }
        SDL_free(path);
    }
    if (firmware && !choose_firmware(firmware)) {
        return 1;
    }
    /* From here on it is this one, whatever is selected meanwhile. */
    chosen_firmware = linux_image ? 0 : firmware_number();
    if (chosen_firmware < 0) {
        return 1;
    }
    if (sim_pin && (strspn(sim_pin, "0123456789") != strlen(sim_pin) || strlen(sim_pin) < 4 || strlen(sim_pin) > 8)) {
        fprintf(stderr, "--sim-pin: a PIN has 4 to 8 digits\n");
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
    {
        /* A GSM modem's IMEI, when one is attached, before the kept one. */
        char where[64], desc[256];
        if (modem_arg) {
            SDL_strlcpy(where, modem_arg, sizeof where);
        } else {
            load_modem_setting(where, sizeof where);
        }
        if (find_modem(where, &modem, modem_port, (int)sizeof modem_port, &modem_baud)) {
            describe_modem(&modem, modem_port, modem_baud, desc, sizeof desc);
            ng_log(NG_LOG_INFO, "GSM modem: %s%s", desc, imei_arg ? "" : "; the phone takes its IMEI");
            if (!imei_arg) {
                memcpy(imei, modem.imei, sizeof imei);
            }
        } else {
            modem.network[0] = 0;
            modem_port[0] = 0;
        }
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
    from_rom = 0;
    flash = linux_image ? NULL : load_installed_flash(&from_rom);
    if (!flash && !linux_image) {
        ng_card_free(&card);
        return 1;
    }
    /* The phone's own check of a game card (nokiadat.h): nokia.dat ties
     * the card to its CID's manufacturer and product name. A CID made up
     * here or taken from the card's name takes the manufacturer that fits:
     * names often have a wrong one (06 for 16, 05 for 15), which their CRC
     * shows, and some games came on cards of two manufacturers. A CID given
     * or a real card's is left as it is. */
    nokia_dat = card.is_image || linux_image ? NULL : ng_card_file(&card, "nokia.dat");
    if (nokia_dat && nokia_dat->size == NG_NOKIADAT_SIZE) {
        u8 mid;
        int r = ng_nokiadat_mid(flash, NG_FLASH_IMAGE_SIZE, nokia_dat->data, cid, &mid);
        if (r < 0) {
            ng_log(NG_LOG_WARN, "nokia.dat: the firmware's card keys were not found, so it is not checked");
        } else if (!r) {
            ng_log(NG_LOG_WARN, "nokia.dat does not fit the CID's product name for any manufacturer: the phone "
                                "shuts down soon after a program on the card starts");
        } else if (mid == cid[0]) {
            ng_log(NG_LOG_INFO, "nokia.dat fits the CID");
        } else if (cid_arg) {
            ng_log(NG_LOG_WARN, "nokia.dat needs manufacturer %02X, the CID has %02X: the phone shuts down soon after a "
                                "program on the card starts",
                   (unsigned)mid, (unsigned)cid[0]);
        } else {
            if (from_name > 0) {
                ng_log(NG_LOG_WARN, "nokia.dat needs manufacturer %02X, the MMC-ID in the card's name has %02X: %02X is used",
                       (unsigned)mid, (unsigned)cid[0], (unsigned)mid);
            } else {
                ng_log(NG_LOG_INFO, "nokia.dat: the card's manufacturer is %02X", (unsigned)mid);
            }
            cid[0] = mid;
            cid[15] = ng_crc7_byte(cid, 15);
        }
    }

    image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    m = (NgMachine *)malloc(sizeof *m);
    if (image && flash) {
        memcpy(image, flash, NG_FLASH_IMAGE_SIZE);
        if (!fresh) {
            load_flash_changes(image);
        }
    }
    if (!image || !m || !(linux_image ? ng_machine_init_empty(m, ng_model_of_linux(linux_image, linux_size)) : ng_machine_init(m, flash ? image : NULL)) ||
        (linux_image && !ng_machine_boot(m, linux_image, (u32)linux_size))) {
        SDL_free(linux_image);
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
    if (flash) {
        NgFwVersion v;
        ng_fw_version(flash, NG_FLASH_IMAGE_SIZE, &v);
        ng_log(NG_LOG_INFO, "firmware %d: %s %s", chosen_firmware, v.model[0] ? v.model : "no version text", v.version);
    }
    if (linux_image) {
        ng_log(NG_LOG_INFO, "no program for the audio DSP: a stand-in answers");
    } else if (m->model->has_adsp) {
        m->adsp_real = load_installed_adsp(m) && !adsp_stand_in;
        ng_log(NG_LOG_INFO, m->adsp_real ? "the audio DSP runs its firmware" : "a stand-in answers for the audio DSP");
    } else {
        ng_log(NG_LOG_INFO, "the %s has no audio DSP", m->model->name);
    }
    memcpy(m->imei, imei, sizeof m->imei);
    if (modem.network[0]) {
        ng_cell_set_name(&m->asic.cell, modem.network);
        if (modem.code[0]) {
            ng_cell_set_network(&m->asic.cell, modem.code);
        }
        ng_simcard_set_provider(&m->asic.sim, modem.provider[0] ? modem.provider : modem.network);
        ng_log(NG_LOG_INFO, "GSM modem: the phone's network has the name of the modem's, %s", modem.network);
    }
    if (sim_pin) {
        ng_simcard_set_pin(&m->asic.sim, sim_pin); /* it was checked above */
    }
    memcpy(m->mmc_cid, cid, sizeof m->mmc_cid);
    if (cpu_dpll) {
        ng_asic_set_cpu_clock(&m->asic, cpu_dpll);
        ng_log(NG_LOG_INFO, "the main processor runs at %.2f MHz", cpu_hz / 1e6);
    }
    for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
        if (adc[i] >= 0) {
            m->asic.sense.adc[i] = (u16)adc[i];
            if (i == (int)NG_ADC_BSI) {
                ng_log(NG_LOG_INFO, "BSI reads %d%s", adc[i], adc[i] >= 5 && adc[i] <= 49 ? ": local mode, no user interface" : "");
            } else {
                ng_log(NG_LOG_INFO, "UEM ADC channel %d reads %d", i, adc[i]);
            }
        }
    }
    if (battery) {
        ng_battery_set(&m->battery, &m->asic.sense, battery, battery_err, (int)sizeof battery_err);
        ng_log(NG_LOG_INFO, "battery: %s: %.1f %% of %.0f mAh, %.0f mV", battery, m->battery.charge * 100.0,
               m->battery.capacity_mah, m->battery.mv);
    }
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
    if (!interpreter && !arm_set_engine(&m->cpu, ARM_ENGINE_JIT)) {
        ng_log(NG_LOG_INFO, "no machine code on this computer: the interpreter runs the phone's code");
    }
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
    {
        char where[1024];
        const char *file;
        u8 addr[6];
        if (load_bt_addr(addr)) {
            random_bt_addr(addr);
        }
        memcpy(m->asic.bt.addr, addr, sizeof addr);
        if (bt_arg) {
            SDL_strlcpy(where, bt_arg, sizeof where);
        } else {
            load_bluetooth_setting(where, sizeof where);
        }
        err[0] = 0;
        if (is_bt_module(where, &file)) {
            bt_module = open_bt_module(file, err, (int)sizeof err);
        } else {
            bt_link = ng_bthost_open(where, err, (int)sizeof err);
        }
        if (bt_module) {
            ng_btcpu_set_address(bt_module, addr);
            ng_bt_attach_firmware(&m->asic.bt, bt_module);
        } else if (bt_link) {
            ng_bt_attach(&m->asic.bt, ng_bthost(bt_link));
        } else if (err[0]) {
            ng_log(NG_LOG_WARN, "Bluetooth: %s cannot be used: %s; the module's stand-in answers", where, err);
        }
    }
    if (net_on < 0 ? network_setting() : net_on) {
        opt.net = ng_netgw_open(net_to_phone, &m->asic.cell.gprs, err, (int)sizeof err);
        if (opt.net) {
            m->asic.cell.gprs.ip_ctx = opt.net;
            m->asic.cell.gprs.ip = ng_netgw_packet;
            ng_log(NG_LOG_INFO, "network: the phone's data connection uses this computer's");
        } else {
            ng_log(NG_LOG_WARN, "network: cannot be used: %s", err);
        }
    }
    if (modem_port[0]) {
        opt.modem = ng_modemnet_open(modem_port, modem_baud, err, (int)sizeof err);
        if (opt.modem) {
            ng_log(NG_LOG_INFO, "GSM modem: the phone's calls and text messages go through it, and may cost money");
        } else {
            ng_log(NG_LOG_WARN, "GSM modem: the phone's calls do not go through it: %s", err);
        }
    }
    if (pad_arg) {
        opt.pad = ng_pad_open(pad_arg, err, (int)sizeof err);
        if (!opt.pad) {
            ng_log(NG_LOG_WARN, "--controller: %s", err);
        }
    }
    for (i = 0; i < faults && ng_fault_add(m, fault[i], err, (int)sizeof err); i++) {
    }
    if (i < faults) {
        fprintf(stderr, "--fault \"%s\": %s\n", fault[i], err);
        code = 1;
        fresh = 1; /* nothing has run: nothing to keep */
        writable = 0;
    } else {
        ng_crash_watch(m);
        code = ng_host_run(m, &opt);
        ng_crash_watch(NULL);
    }
    if (m->faults.used && !keep_damage && (!fresh || writable)) {
        ng_log(NG_LOG_INFO, "a fault was injected: this run's changes are not kept (--keep-damage keeps them)");
        fresh = 1;
        writable = 0;
    }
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
    SDL_free(linux_image);
    m->asic.cell.gprs.ip = NULL;
    ng_netgw_close(opt.net);
    ng_modemnet_close(opt.modem);
    ng_pad_close(opt.pad);
    ng_bt_attach(&m->asic.bt, NULL);
    ng_bt_attach_firmware(&m->asic.bt, NULL);
    ng_bthost_close(bt_link);
    free(bt_module);
    ng_machine_free(m);
    free(m);
    ng_card_free(&card);
    return code;
}

static int cmd_run(int argc, char **argv)
{
    int code = run_phone(argc, argv);
    chosen_firmware = 0;
    return code;
}

int main(int argc, char **argv)
{
    ng_log_set_sink(log_sink);
    if (argc < 2) {
        /* No arguments: a run, which asks for the firmware first when none
         * is installed. */
        return cmd_run(0, NULL);
    }
    if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
        usage();
        return 0;
    }
    if (!strcmp(argv[1], "install")) {
        Install how = { NULL, 0, 0 };
        int i = 2;
        for (; i < argc && !strncmp(argv[i], "--", 2); i++) {
            if (!strcmp(argv[i], "--replace")) {
                how.replace = 1;
            } else if (!strcmp(argv[i], "--name") && i + 1 < argc) {
                how.name = argv[++i];
            } else {
                usage();
                return 1;
            }
        }
        return i == argc ? prompt_for_firmware(&how) : cmd_install(argc - i, argv + i, &how);
    }
    if (!strcmp(argv[1], "firmware")) {
        return cmd_firmware(argc - 2, argv + 2);
    }
    if (!strcmp(argv[1], "info") && argc <= 3) {
        int code = argc == 3 && !choose_firmware(argv[2]) ? 1 : cmd_info();
        chosen_firmware = 0;
        return code;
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
    if (!strcmp(argv[1], "modem") && argc >= 3 && argc <= 4 && !strcmp(argv[2], "console")) {
        return cmd_modem_console(argc == 4 ? argv[3] : NULL);
    }
    if (!strcmp(argv[1], "modem") && argc <= 3) {
        return cmd_modem(argc == 3 ? argv[2] : NULL);
    }
    if (!strcmp(argv[1], "btfw")) {
        return cmd_btfw(argc - 2, argv + 2);
    }
    if (!strcmp(argv[1], "btaddr") && argc <= 3) {
        return cmd_btaddr(argc == 3 ? argv[2] : NULL);
    }
    if (!strcmp(argv[1], "network") && argc <= 3) {
        return cmd_network(argc == 3 ? argv[2] : NULL);
    }
    if (!strcmp(argv[1], "bluetooth") && argc <= 3) {
        return cmd_bluetooth(argc == 3 ? argv[2] : NULL);
    }
    {
        SDL_PathInfo pi;
        if (SDL_GetPathInfo(argv[1], &pi) && (pi.type == SDL_PATHTYPE_FILE || pi.type == SDL_PATHTYPE_DIRECTORY)) {
            return cmd_run(argc - 1, argv + 1);
        }
    }
    usage();
    return 1;
}
