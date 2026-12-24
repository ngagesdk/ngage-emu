/* First-run setup and firmware replacement, with an isolated data directory. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static char *test_pref;
static const char *selected_folder;
static int dialogs;

static char *test_pref_path(const char *org, const char *app)
{
    (void)org;
    (void)app;
    return SDL_strdup(test_pref);
}

static bool test_init(SDL_InitFlags flags)
{
    (void)flags;
    return true;
}

static void test_quit(void) {}

static void test_folder_dialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window,
                               const char *location, bool many)
{
    const char *files[2] = { selected_folder, NULL };
    (void)window;
    (void)location;
    (void)many;
    dialogs++;
    callback(userdata, files, -1);
}

static bool test_message_box(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window)
{
    (void)flags;
    (void)title;
    (void)message;
    (void)window;
    return true;
}

#define SDL_MAIN_HANDLED
#define SDL_GetPrefPath          test_pref_path
#define SDL_Init                 test_init
#define SDL_Quit                 test_quit
#define SDL_ShowOpenFolderDialog test_folder_dialog
#define SDL_ShowSimpleMessageBox test_message_box
#define main                     ngage_program_main
int ngage_program_main(int argc, char **argv);
#include "main.c"
#undef main

static int failures;

#define CHECK(name, condition)                   \
    do {                                         \
        if (!(condition)) {                      \
            fprintf(stderr, "FAIL: %s\n", name); \
            failures++;                          \
        }                                        \
    } while (0)

static int exists(const char *path)
{
    SDL_PathInfo pi;
    return SDL_GetPathInfo(path, &pi);
}

int main(void)
{
    static const u8 nested_firmware[] = {
        0xA2, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x01, 0xC3, 0x05, 0x54, 0x45, 0x53,
        0x54, 0x00, 0x25, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x04, 0xFB, 0x4C, 0x4F, 0x41, 0x44, 0x14,
        0x02, 0x00, 0x00, 0x10, 0xEB, 0x00, 0x00, 0x06, 0xFC, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
    };
    char root[1024], pref[1100], input[1100], rom_path[1200], installed_rom[1200];
    char nested[1200], nested_path[1300], flash[1200], changes[1200], adsp[1200], imei[1200], missing[1200];
    char modem[1200], btaddr[1200];
    u8 addr[6], again[6];
    char arg_name[] = "ngage-emu", arg_help[] = "--help", arg_headless[] = "--headless", arg_fresh[] = "--fresh";
    char arg_cycles[] = "--cycles", arg_1[] = "1", arg_writable[] = "--mmc-writable";
    char *no_args[] = { arg_name, NULL };
    char *help[] = { arg_name, arg_help, NULL };
    char *headless[] = { arg_headless, arg_fresh, arg_cycles, arg_1 };
    char *graphical[] = { missing };
    char *writable[] = { arg_headless, arg_writable };
    char *folder[] = { input };
    u8 rom[256] = { 0 }, new_audio[] = { 'n', 'e', 'w' };
    Input audio = { 0 };
    size_t size;
    void *data;

    SDL_snprintf(root, sizeof root, "%sngage-setup-test-%llu", SDL_GetBasePath(),
                 (unsigned long long)SDL_GetPerformanceCounter());
    if (exists(root) || !SDL_CreateDirectory(root)) {
        fprintf(stderr, "cannot create isolated test directory: %s\n", SDL_GetError());
        return 1;
    }
    SDL_snprintf(pref, sizeof pref, "%s/pref/", root);
    SDL_snprintf(input, sizeof input, "%s/input/", root);
    if (!SDL_CreateDirectory(pref) || !SDL_CreateDirectory(input)) {
        fprintf(stderr, "cannot create test folders: %s\n", SDL_GetError());
        return 1;
    }
    test_pref = pref;
    /* No GSM modem: the tests never probe the host's serial ports. */
    SDL_snprintf(modem, sizeof modem, "%sMODEM.txt", pref);
    if (!SDL_SaveFile(modem, "off\n", 4)) {
        fprintf(stderr, "cannot write %s: %s\n", modem, SDL_GetError());
        return 1;
    }
    SDL_snprintf(rom_path, sizeof rom_path, "%sSYM.ROM", input);
    SDL_snprintf(installed_rom, sizeof installed_rom, "%sSYM.ROM", pref);
    SDL_snprintf(flash, sizeof flash, "%sFLASH.BIN", pref);
    SDL_snprintf(changes, sizeof changes, "%sFLASH-CHANGES.BIN", pref);
    SDL_snprintf(adsp, sizeof adsp, "%sADSP.USB", pref);
    SDL_snprintf(imei, sizeof imei, "%sIMEI.txt", pref);
    SDL_snprintf(missing, sizeof missing, "%s/no-card", root);

    CHECK("headless missing firmware fails", cmd_run(4, headless) == 1);
    CHECK("headless does not show a dialog", dialogs == 0);
    CHECK("temporary card cannot be written back", cmd_run(2, writable) == 1);
    CHECK("help succeeds without setup", ngage_program_main(2, help) == 0 && dialogs == 0);
    selected_folder = NULL;
    CHECK("start without arguments asks for firmware", ngage_program_main(1, no_args) == 1);
    CHECK("cancel shows folder dialog", dialogs == 1);
    CHECK("cancel does not install firmware", !has_installed_firmware());
    selected_folder = input;
    CHECK("empty folder fails", cmd_run(1, graphical) == 1);
    CHECK("empty folder was selected", dialogs == 2);
    CHECK("empty folder leaves no firmware", !has_installed_firmware());

    SDL_snprintf(nested, sizeof nested, "%s/subfolder", input);
    SDL_snprintf(nested_path, sizeof nested_path, "%s/other.3c1", nested);
    CHECK("create nested directory", SDL_CreateDirectory(nested));
    CHECK("create unrelated nested firmware", SDL_SaveFile(nested_path, nested_firmware, sizeof nested_firmware));
    ng_wr32le(rom, 0xEA000000u);
    ng_wr32le(rom + 0x8c, NG_ROM_BASE_EKA1);
    ng_wr32le(rom + 0x90, sizeof rom);
    ng_wr32le(rom + 0x94, NG_ROM_BASE_EKA1);
    ng_wr32le(rom + 0xa0, NG_ROM_BASE_EKA1);
    CHECK("create ROM fixture", SDL_SaveFile(rom_path, rom, sizeof rom));
    CHECK("setup proceeds to card validation", cmd_run(1, graphical) == 1);
    CHECK("setup opens folder dialog", dialogs == 3);
    CHECK("selected ROM is installed", exists(installed_rom));
    CHECK("installed firmware does not reopen dialog", cmd_run(1, graphical) == 1 && dialogs == 3);
    CHECK("headless boot uses an empty card", cmd_run(4, headless) == 0 && dialogs == 3);

    CHECK("create old flash", SDL_SaveFile(flash, "old", 3));
    CHECK("create old changes", SDL_SaveFile(changes, "old", 3));
    CHECK("create old audio image", SDL_SaveFile(adsp, "old", 3));
    CHECK("create kept IMEI", SDL_SaveFile(imei, "kept", 4));
    CHECK("replace main firmware", cmd_install(1, folder, 0) == 0);
    CHECK("old flash removed", !exists(flash));
    CHECK("old changes removed", !exists(changes));
    CHECK("old audio image removed", !exists(adsp));
    CHECK("unrelated setting retained", exists(imei));
    data = SDL_LoadFile(installed_rom, &size);
    CHECK("new ROM installed", data && size == sizeof rom && !memcmp(data, rom, sizeof rom));
    SDL_free(data);

    CHECK("create saved changes", SDL_SaveFile(changes, "kept", 4));
    CHECK("create audio image for replacement", SDL_SaveFile(adsp, "old", 3));
    audio.path = "audio fixture";
    audio.data = new_audio;
    audio.size = sizeof new_audio;
    CHECK("replace audio image", install_adsp(&audio) == 0);
    data = SDL_LoadFile(adsp, &size);
    CHECK("new audio image installed", data && size == 3 && !memcmp(data, "new", 3));
    SDL_free(data);
    CHECK("audio replacement retains saved changes", exists(changes));
    CHECK("invalid replacement fails", SDL_SaveFile(rom_path, "bad", 3) && cmd_install(1, folder, 0) == 1);
    data = SDL_LoadFile(installed_rom, &size);
    CHECK("invalid replacement retains installed firmware", data && size == sizeof rom && !memcmp(data, rom, sizeof rom));
    SDL_free(data);
    CHECK("invalid replacement retains saved changes and audio", exists(changes) && exists(adsp));

    /* the Bluetooth address: made once and kept, random only when set */
    SDL_snprintf(btaddr, sizeof btaddr, "%s/%s", pref, BT_ADDR_FILE);
    SDL_RemovePath(btaddr);
    CHECK("a Bluetooth address is made", load_bt_addr(addr) == 0 && exists(btaddr));
    CHECK("it has Murata's vendor part", addr[0] == 0x00 && addr[1] == 0x60 && addr[2] == 0x57);
    CHECK("it is kept", load_bt_addr(again) == 0 && !memcmp(addr, again, 6));
    CHECK("random is set", cmd_btaddr("random") == 0 && load_bt_addr(again) == 1);
    CHECK("random leaves the kept one", !memcmp(addr, again, 6));
    CHECK("no address is refused", cmd_btaddr("12345") == 1 && load_bt_addr(again) == 1);
    CHECK("fixed is set again", cmd_btaddr("fixed") == 0 && load_bt_addr(again) == 0 && !memcmp(addr, again, 6));
    CHECK("an address is set", cmd_btaddr("00:60:57:12:34:56") == 0 && load_bt_addr(again) == 0 && again[5] == 0x56);
    SDL_RemovePath(rom_path);
    SDL_RemovePath(installed_rom);
    SDL_RemovePath(flash);
    SDL_RemovePath(changes);
    SDL_RemovePath(adsp);
    SDL_RemovePath(imei);
    SDL_RemovePath(modem);
    SDL_RemovePath(btaddr);
    SDL_RemovePath(nested_path);
    SDL_RemovePath(nested);
    SDL_RemovePath(input);
    SDL_RemovePath(pref);
    SDL_RemovePath(root);
    return failures ? 1 : 0;
}
