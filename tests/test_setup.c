/* First-run setup and firmware replacement, with an isolated data directory. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static char *test_pref;
static const char *test_base; /* the program's folder; NULL: not known */
static const char *selected_folder;
static int dialogs;

static char *test_pref_path(const char *org, const char *app)
{
    (void)org;
    (void)app;
    return SDL_strdup(test_pref);
}

static const char *test_base_path(void)
{
    return test_base;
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
#define SDL_GetBasePath          test_base_path
#define SDL_Init                 test_init
#define SDL_Quit                 test_quit
#define SDL_ShowOpenFolderDialog test_folder_dialog
#define SDL_ShowSimpleMessageBox test_message_box
#define main                     ngage_program_main
int ngage_program_main(int argc, char **argv);
#include "main.c"
#undef main
#undef SDL_GetBasePath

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

static int file_is(const char *path, const void *data, size_t size)
{
    size_t have = 0;
    void *there = SDL_LoadFile(path, &have);
    int same = there && have == size && !memcmp(there, data, size);
    SDL_free(there);
    return same;
}

/* A system ROM that says it is version `version` of a NEM-4. */
static void make_rom(u8 rom[256], const char *version)
{
    memset(rom, 0, 256);
    ng_wr32le(rom, 0xEA000000u);
    ng_wr32le(rom + 0x8c, NG_ROM_BASE_EKA1);
    ng_wr32le(rom + 0x90, 256);
    ng_wr32le(rom + 0x94, NG_ROM_BASE_EKA1);
    ng_wr32le(rom + 0xa0, NG_ROM_BASE_EKA1);
    SDL_snprintf((char *)rom + 0xb0, 64, "V %s\n01-02-2003\nNEM-4\n(c) NMP", version);
}

/* Several firmwares next to each other. pref is empty but for the settings,
 * input holds only SYM.ROM's folder. */
static void test_several(const char *pref, char *input, const char *rom_path)
{
    char err[512], first_changes[1200], second[1200], second_rom[1300], second_changes[1300], second_adsp[1300], first_rom[1200];
    char keep[1300], selected[1200], third[1200];
    char name_a[] = "NEM-4 V4.03", name_b[] = "nem-4 v3.30", two[] = "2", digits[] = "12", rename_word[] = "rename",
         remove_word[] = "remove", yes[] = "--yes", my[] = "My phone", nobody[] = "nobody", arg_fw[] = "--firmware",
         arg_headless[] = "--headless", arg_cycles[] = "--cycles", arg_1[] = "1", extra[] = "Twin";
    char *folder[] = { input }, *by_name[] = { name_b }, *by_number[] = { two }, *bad[] = { nobody };
    char *rename_it[] = { rename_word, two, my }, *rename_taken[] = { rename_word, two, name_a };
    char *rename_digits[] = { rename_word, two, digits }, *remove_2[] = { remove_word, two }, *remove_yes[] = { remove_word, two, yes };
    char *run_a[] = { arg_fw, name_a, arg_headless, arg_cycles, arg_1 }, *run_bad[] = { arg_fw, nobody, arg_headless, arg_cycles, arg_1 };
    const Install add = { NULL, 0, 0 }, twin = { extra, 0, 0 }, taken = { name_a, 0, 0 }, over = { name_a, 1, 0 }, over_nobody = { nobody, 1, 0 };
    NgFirmware list[4];
    Input audio = { 0 };
    u8 rom_a[256], rom_b[256], sound[] = { 'd', 's', 'p' };

    SDL_snprintf(first_rom, sizeof first_rom, "%sSYM.ROM", pref);
    SDL_snprintf(first_changes, sizeof first_changes, "%sFLASH-CHANGES.BIN", pref);
    SDL_snprintf(selected, sizeof selected, "%sSELECTED.txt", pref);
    SDL_snprintf(second, sizeof second, "%sfirmware/2", pref);
    SDL_snprintf(third, sizeof third, "%sfirmware/3", pref);
    SDL_snprintf(second_rom, sizeof second_rom, "%s/SYM.ROM", second);
    SDL_snprintf(second_changes, sizeof second_changes, "%s/FLASH-CHANGES.BIN", second);
    SDL_snprintf(second_adsp, sizeof second_adsp, "%s/ADSP.USB", second);
    SDL_snprintf(keep, sizeof keep, "%s/mine.txt", second);
    make_rom(rom_a, "4.03");
    make_rom(rom_b, "3.30");

    /* an installation from before: no SELECTED.txt, and saved changes */
    CHECK("old installation", SDL_SaveFile(first_rom, rom_a, sizeof rom_a) && SDL_SaveFile(first_changes, "kept", 4));
    CHECK("it is found", ng_fwlib_list(pref, list, 4) == 1 && list[0].number == 1 && list[0].has_changes);
    CHECK("it is named by its model and version", !strcmp(list[0].name, name_a));
    CHECK("its model", !strcmp(list[0].version.model, "NEM-4"));
    CHECK("it is the one selected", ng_fwlib_selected(pref, err, (int)sizeof err) == 1);

    /* another one goes next to it */
    CHECK("second firmware", SDL_SaveFile(rom_path, rom_b, sizeof rom_b) && cmd_install(1, folder, &add) == 0);
    CHECK("it has a folder of its own", file_is(second_rom, rom_b, sizeof rom_b));
    CHECK("the first is as it was", file_is(first_rom, rom_a, sizeof rom_a) && file_is(first_changes, "kept", 4));
    CHECK("the new one is selected", ng_fwlib_selected(pref, err, (int)sizeof err) == 2);
    CHECK("both are listed", ng_fwlib_list(pref, list, 4) == 2 && !strcmp(list[1].name, "NEM-4 V3.30") && !list[1].has_changes);
    audio.path = "audio fixture";
    audio.data = sound;
    audio.size = sizeof sound;
    CHECK("an audio image goes to the selected one", install_adsp(&audio) == 0 && file_is(second_adsp, sound, sizeof sound));

    /* installing the same again keeps what its phone has saved */
    CHECK("second has saved changes", SDL_SaveFile(second_changes, "two", 3));
    CHECK("select by number", cmd_firmware(1, by_number) == 0);
    CHECK("the first, installed again", SDL_SaveFile(rom_path, rom_a, sizeof rom_a) && cmd_install(1, folder, &add) == 0);
    CHECK("is there once", ng_fwlib_list(pref, list, 4) == 2 && ng_fwlib_selected(pref, err, (int)sizeof err) == 1);
    CHECK("with its changes", file_is(first_changes, "kept", 4));
    CHECK("a name that is taken", SDL_SaveFile(rom_path, rom_b, sizeof rom_b) && cmd_install(1, folder, &taken) == 1);
    CHECK("changed nothing", file_is(first_rom, rom_a, sizeof rom_a) && ng_fwlib_list(pref, list, 4) == 2);
    CHECK("the same under another name", cmd_install(1, folder, &twin) == 0 && ng_fwlib_list(pref, list, 4) == 3 && !strcmp(list[2].name, extra));

    /* selecting */
    CHECK("select by name, in any case", cmd_firmware(1, by_name) == 0 && ng_fwlib_selected(pref, err, (int)sizeof err) == 2);
    CHECK("no such name", cmd_firmware(1, bad) == 1 && ng_fwlib_selected(pref, err, (int)sizeof err) == 2);
    CHECK("one run with another", cmd_run(5, run_a) == 0 && ng_fwlib_selected(pref, err, (int)sizeof err) == 2);
    CHECK("the run leaves the selected one alone", file_is(second_changes, "two", 3));
    CHECK("one run with none", cmd_run(5, run_bad) == 1);

    /* names */
    CHECK("rename", cmd_firmware(3, rename_it) == 0 && ng_fwlib_list(pref, list, 4) == 3 && !strcmp(list[1].name, my));
    CHECK("a name another one has", cmd_firmware(3, rename_taken) == 1);
    CHECK("a number is no name", cmd_firmware(3, rename_digits) == 1);
    CHECK("no empty name", !ng_fwlib_check_name("", err, (int)sizeof err));
    CHECK("no line end in a name", !ng_fwlib_check_name("a\nb", err, (int)sizeof err));

    /* what the phone saved does not go to another firmware */
    {
        NgMachine *m = (NgMachine *)calloc(1, sizeof *m);
        u8 *image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
        CHECK("memory", m && image);
        if (m && image) {
            memset(image, 0xFF, NG_FLASH_IMAGE_SIZE);
            memcpy(image, rom_a, sizeof rom_a);
            chosen_firmware = 2; /* holds rom_b */
            save_flash_changes(m, image);
            chosen_firmware = 0;
            CHECK("a replaced firmware keeps its own changes", file_is(second_changes, "two", 3));
        }
        free(image);
        free(m);
    }

    /* a QD has no audio DSP */
    {
        static const char text[] = "V SLSW_4_60\n18-10-2005\nRH-29\n(c) NMP";
        char qd_flash[1300], qd_adsp[1300];
        u8 *image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
        SDL_snprintf(qd_flash, sizeof qd_flash, "%s/FLASH.BIN", third);
        SDL_snprintf(qd_adsp, sizeof qd_adsp, "%s/ADSP.USB", third);
        if (image) {
            memset(image, 0xFF, NG_FLASH_IMAGE_SIZE);
            memcpy(image + 0x1000, text, sizeof text);
            CHECK("a QD's flash", SDL_SaveFile(qd_flash, image, NG_FLASH_IMAGE_SIZE));
            CHECK("its model", ng_fwlib_list(pref, list, 4) == 3 && list[2].model->id == NG_MODEL_RH29);
            chosen_firmware = 3;
            CHECK("takes no audio image", install_adsp(&audio) == 1 && !exists(qd_adsp));
            chosen_firmware = 0;
            SDL_RemovePath(qd_flash);
        }
        free(image);
    }

    /* replacing */
    CHECK("replace one that is not there", cmd_install(1, folder, &over_nobody) == 1);
    CHECK("replace by name", cmd_install(1, folder, &over) == 0 && file_is(first_rom, rom_b, sizeof rom_b) && !exists(first_changes));
    CHECK("the others stay", ng_fwlib_list(pref, list, 4) == 3 && file_is(second_changes, "two", 3));

    /* removing */
    CHECK("select the second", cmd_firmware(1, by_number) == 0);
    CHECK("a file of the user's", SDL_SaveFile(keep, "mine", 4));
    CHECK("saved changes are not removed without a yes", cmd_firmware(2, remove_2) == 1 && file_is(second_changes, "two", 3));
    CHECK("remove", cmd_firmware(3, remove_yes) == 0 && !exists(second_rom) && !exists(second_changes) && !exists(second_adsp));
    CHECK("but not what is not the emulator's", file_is(keep, "mine", 4));
    CHECK("the first is selected then", ng_fwlib_selected(pref, err, (int)sizeof err) == 1);
    CHECK("one gone without a word", SDL_SaveFile(selected, "9\n", 2) && ng_fwlib_selected(pref, err, (int)sizeof err) == -1);
    CHECK("is not replaced by another", cmd_run(3, run_a + 2) == 1);
    CHECK("remove the last ones", ng_fwlib_remove(pref, 3, err, (int)sizeof err) && ng_fwlib_remove(pref, 1, err, (int)sizeof err));
    CHECK("none is left", !has_installed_firmware() && !exists(third));
    SDL_RemovePath(keep);
    SDL_RemovePath(second);
    SDL_snprintf(second, sizeof second, "%sfirmware", pref);
    SDL_RemovePath(second);
    SDL_RemovePath(selected);
}

/* With nothing installed, the folders next to the program come first. */
static void test_program_folder(const char *root, const char *pref)
{
    static const char *const names[] = { "NEM-4", "RH-29" };
    static const char *const versions[] = { "4.03", "4.60" };
    char base[1100], dirs[2][1200], files[2][1300], installed[1200], changes[1200];
    char headless[] = "--headless", fresh[] = "--fresh", cycles[] = "--cycles", one[] = "1", no_card[1200];
    char *run[] = { headless, fresh, cycles, one }, *graphical[] = { no_card };
    int i, before = dialogs;
    u8 roms[2][256];
    SDL_snprintf(base, sizeof base, "%s/program/", root);
    SDL_snprintf(no_card, sizeof no_card, "%s/no-card", root);
    SDL_snprintf(installed, sizeof installed, "%sSYM.ROM", pref);
    SDL_snprintf(changes, sizeof changes, "%sFLASH-CHANGES.BIN", pref);
    CHECK("create program folder", SDL_CreateDirectory(base));
    for (i = 0; i < 2; i++) {
        SDL_snprintf(dirs[i], sizeof dirs[i], "%s%s", base, names[i]);
        SDL_snprintf(files[i], sizeof files[i], "%s/SYM.ROM", dirs[i]);
        make_rom(roms[i], versions[i]);
    }
    test_base = base;
    selected_folder = NULL;
    CHECK("no folders: headless fails", cmd_run(4, run) == 1 && dialogs == before);
    CHECK("create RH-29", SDL_CreateDirectory(dirs[1]) && SDL_SaveFile(files[1], roms[1], 256));
    CHECK("RH-29 alone is taken", cmd_run(4, run) == 0 && file_is(installed, roms[1], 256));
    SDL_RemovePath(installed);
    SDL_RemovePath(changes);
    CHECK("an empty NEM-4", SDL_CreateDirectory(dirs[0]));
    CHECK("is passed over", cmd_run(1, graphical) == 1 && file_is(installed, roms[1], 256) && dialogs == before);
    SDL_RemovePath(installed);
    CHECK("a bad NEM-4", SDL_SaveFile(files[0], "bad", 3));
    CHECK("does not give the other model", cmd_run(4, run) == 1 && !exists(installed) && dialogs == before);
    CHECK("and asks when it can", cmd_run(1, graphical) == 1 && !exists(installed) && dialogs == before + 1);
    CHECK("create NEM-4", SDL_SaveFile(files[0], roms[0], 256));
    CHECK("NEM-4 comes first", cmd_run(4, run) == 0 && file_is(installed, roms[0], 256));
    SDL_RemovePath(files[0]);
    CHECK("what is installed is kept", cmd_run(4, run) == 0 && exists(installed) && !file_is(installed, roms[1], 256));
    test_base = NULL;
    SDL_RemovePath(installed);
    SDL_RemovePath(changes);
    SDL_RemovePath(files[1]);
    SDL_RemovePath(dirs[0]);
    SDL_RemovePath(dirs[1]);
    SDL_RemovePath(base);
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
    char modem[1200], btaddr[1200], installed_name[1200], selected[1200];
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
    const Install replace = { NULL, 1, 0 };
    size_t size;
    void *data;

    /* Else the tests would work on the data this names, not on their own. */
    SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), "NGAGE_EMU_DATA");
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
    SDL_snprintf(installed_name, sizeof installed_name, "%sNAME.txt", pref);
    SDL_snprintf(selected, sizeof selected, "%sSELECTED.txt", pref);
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
    CHECK("replace main firmware", cmd_install(1, folder, &replace) == 0);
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
    CHECK("invalid replacement fails", SDL_SaveFile(rom_path, "bad", 3) && cmd_install(1, folder, &replace) == 1);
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
    SDL_RemovePath(installed_name);
    SDL_RemovePath(selected);
    SDL_RemovePath(imei);
    test_several(pref, input, rom_path);
    test_program_folder(root, pref);
    SDL_RemovePath(rom_path);
    SDL_RemovePath(modem);
    SDL_RemovePath(btaddr);
    SDL_RemovePath(nested_path);
    SDL_RemovePath(nested);
    SDL_RemovePath(input);
    SDL_RemovePath(pref);
    SDL_RemovePath(root);
    return failures ? 1 : 0;
}
