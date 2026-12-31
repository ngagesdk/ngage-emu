/* ngage-emu-gui: what the phone runs, a panel of the launch tab: Linux, or
 * one of the installed firmwares. Those are looked up and selected in the
 * data directory itself (fwlib.h); ngage-emu installs a new one, which it
 * alone knows how to. */
#include "app.h"

char *gui_data_dir(const GuiApp *a)
{
    const char *env = SDL_getenv("NGAGE_EMU_DATA"), *dir = a->opt.data_dir[0] ? a->opt.data_dir : env;
    char *out = NULL;
    size_t n;
    if (!dir || !*dir) {
        return SDL_GetPrefPath("", "ngage-emu");
    }
    n = SDL_strlen(dir);
    SDL_asprintf(&out, "%s%s", dir, dir[n - 1] == '/' || dir[n - 1] == '\\' ? "" : "/");
    return out;
}

/* ---- what is installed ---- */

static void load(GuiApp *a)
{
    GuiFirmware *f = &a->fw;
    char *dir = gui_data_dir(a);
    int i;
    f->error[0] = 0;
    f->n = dir ? ng_fwlib_list(dir, f->list, (int)SDL_arraysize(f->list)) : -1;
    f->selected = f->n > 0 ? ng_fwlib_selected(dir, f->error, (int)sizeof f->error) : 0;
    if (f->n < 0) {
        SDL_snprintf(f->error, sizeof f->error, "Cannot read the data folder: %s", SDL_GetError());
        f->n = 0;
    }
    f->at = -1;
    for (i = 0; i < f->n; i++) {
        if (f->list[i].number == f->selected) {
            f->at = i;
        }
    }
    if (f->at >= 0) {
        SDL_strlcpy(f->name, f->list[f->at].name, sizeof f->name);
    } else {
        f->name[0] = 0;
    }
    SDL_strlcpy(f->loaded_dir, a->opt.data_dir, sizeof f->loaded_dir);
    f->loaded = 1;
    SDL_free(dir);
}

void gui_firmware_changed(GuiApp *a) { a->fw.loaded = 0; }

/* ---- installing ---- */

/* A Linux image needs no installing: it is chosen where it is. */
static void choose_linux(GuiApp *a, const char *path)
{
    a->opt.run_linux = 1;
    SDL_strlcpy(a->opt.linux_image, path, sizeof a->opt.linux_image);
    gui_say(a, 0, "Linux is chosen: %s", path);
}

/* Is it one, by its name? In a folder: is one there? */
static int find_linux(const char *path, char *out, size_t cap, int *folder)
{
    static const char name[] = "phantomos.bin";
    const size_t len = SDL_strlen(path), n = sizeof name - 1;
    SDL_PathInfo info;
    *folder = SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY;
    if (*folder) {
        SDL_snprintf(out, cap, "%s%s%s", path, len && (path[len - 1] == '/' || path[len - 1] == '\\') ? "" : "/", name);
    } else if (len > n && (path[len - n - 1] == '/' || path[len - n - 1] == '\\') && !SDL_strcasecmp(path + len - n, name)) {
        SDL_strlcpy(out, path, cap);
    } else {
        out[0] = 0;
    }
    if (out[0] && SDL_GetPathInfo(out, &info) && info.type == SDL_PATHTYPE_FILE) {
        return 1;
    }
    out[0] = 0;
    return 0;
}

/* The paths chosen, one a line, as the arguments of ngage-emu install. */
static void install(GuiApp *a)
{
    GuiFirmware *f = &a->fw;
    char *args[GUI_FW_FILES + 3], verb[] = "install", *s = f->paths;
    int n = 0, folder = 0;
    f->linux_image[0] = 0;
    if (!SDL_strchr(f->paths, '\n') && find_linux(f->paths, f->linux_image, sizeof f->linux_image, &folder) && !folder) {
        choose_linux(a, f->linux_image);
        f->paths[0] = 0;
        return;
    }
    if (!a->opt.emulator[0] || !SDL_GetPathInfo(a->opt.emulator, NULL)) {
        gui_say(a, 1, "Choose the ngage-emu program under Files");
        f->paths[0] = 0;
        return;
    }
    args[n++] = a->opt.emulator;
    args[n++] = verb;
    while (s && *s && n < (int)SDL_arraysize(args) - 1) {
        char *end = SDL_strchr(s, '\n');
        args[n++] = s;
        if (end) {
            *end++ = 0;
        }
        s = end;
    }
    args[n] = NULL;
    f->line[0] = f->why[0] = 0;
    f->tool = gui_spawn(a, args, 0);
    if (f->tool) {
        gui_say(a, 0, "Installing the firmware");
    } else {
        gui_say(a, 1, "Cannot start ngage-emu: %s", SDL_GetError());
    }
    f->paths[0] = 0;
}

/* What the installation says goes to the log; its last line is kept. */
static void take_output(GuiApp *a)
{
    GuiFirmware *f = &a->fw;
    SDL_IOStream *out = SDL_GetProcessOutput(f->tool);
    char buf[1024];
    size_t n, i, len = SDL_strlen(f->line);
    while (out && (n = SDL_ReadIO(out, buf, sizeof buf)) > 0) {
        gui_log_add(&a->log, buf, n);
        for (i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                if (len) {
                    SDL_strlcpy(f->why, f->line, sizeof f->why);
                }
                len = 0;
            } else if (buf[i] != '\r' && len + 1 < sizeof f->line) {
                f->line[len++] = buf[i];
            }
            f->line[len] = 0;
        }
    }
}

void gui_firmware_poll(GuiApp *a)
{
    GuiFirmware *f = &a->fw;
    const char *last;
    int code = 0;
    if (!f->tool) {
        if (f->paths[0]) {
            install(a);
        }
        return;
    }
    take_output(a);
    if (!SDL_WaitProcess(f->tool, false, &code)) {
        return;
    }
    take_output(a);
    SDL_DestroyProcess(f->tool);
    f->tool = NULL;
    last = f->line[0] ? f->line : f->why;
    load(a);
    /* On Windows SDL has no exit code of a process without a console: the
     * last line says it (main.c, cmd_install). */
    if (code || (SDL_strncmp(last, "selected ", 9) != 0 && SDL_strncmp(last, "installed for ", 14) != 0)) {
        if (f->linux_image[0]) {
            choose_linux(a, f->linux_image);
            return;
        }
        gui_say(a, 1, "Not installed: %s", last);
    } else {
        a->opt.run_linux = 0; /* the new one is selected */
        gui_say(a, 0, "Done: %s", last);
    }
}

void gui_firmware_close(GuiApp *a)
{
    if (a->fw.tool) {
        /* Not killed: it ends within seconds, and half a firmware is none. */
        SDL_WaitProcess(a->fw.tool, true, NULL);
        SDL_DestroyProcess(a->fw.tool);
        a->fw.tool = NULL;
    }
}

/* ---- the panel ---- */

static int sure_to_remove(GuiApp *a, const NgFirmware *it)
{
    const SDL_MessageBoxButtonData buttons[] = {
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel" },
        { 0, 1, "Remove it" },
    };
    SDL_MessageBoxData box = { SDL_MESSAGEBOX_WARNING, NULL, "Remove this firmware?", NULL, (int)SDL_arraysize(buttons), buttons, NULL };
    char text[256];
    int pressed = 0;
    SDL_snprintf(text, sizeof text, "%s is removed%s. This cannot be undone.", it->name,
                 it->has_changes ? " with what its phone has saved: the C: drive with contacts, messages and settings" : "");
    box.window = a->window;
    box.message = text;
    return SDL_ShowMessageBox(&box, &pressed) && pressed == 1;
}

/* Selects, renames or removes; says what came of it. */
static void change(GuiApp *a, int number, const char *name, int remove)
{
    char *dir = gui_data_dir(a), err[512] = "Out of memory";
    int ok = 0;
    if (dir) {
        ok = remove ? ng_fwlib_remove(dir, number, err, (int)sizeof err)
             : name ? ng_fwlib_rename(dir, number, name, err, (int)sizeof err)
                    : ng_fwlib_select(dir, number, err, (int)sizeof err);
    }
    SDL_free(dir);
    load(a);
    if (!ok) {
        gui_say(a, 1, "%s", err);
    } else if (remove) {
        gui_say(a, 0, "Removed");
    } else if (name) {
        gui_say(a, 0, "Renamed");
    } else {
        gui_say(a, 0, a->process ? "Selected for the next start; the phone that runs goes on with its own" : "Selected");
    }
}

void gui_firmware_card(GuiApp *a, int arg)
{
    static const GuiCell field[] = { { 170, GUI_GROW }, { 70, 0 } };
    struct nk_context *ctx = a->ctx;
    GuiFirmware *f = &a->fw;
    GuiOptions *o = &a->opt;
    GuiCell cells[3];
    struct nk_rect where;
    const NgFirmware *it;
    const int off = !a->process && a->client.state == GUI_CLIENT_OFF;
    char text[200];
    int at;
    (void)arg;
    if (!f->tool && (!f->loaded || SDL_strcmp(f->loaded_dir, a->opt.data_dir) != 0)) {
        load(a);
    }
    it = f->at >= 0 && !o->run_linux ? &f->list[f->at] : NULL;
    gui_row(ctx, "Runs", "What starts from now on: an installed firmware, each with a C: drive and phone settings of its own, or Linux.");
    at = -1;
    if (nk_combo_begin_label(ctx, o->run_linux || !f->n ? "Linux" : it ? it->name
                                                                       : "Choose one",
                             nk_vec2(nk_widget_width(ctx), 240))) {
        int i;
        nk_layout_row_dynamic(ctx, 24, 1);
        for (i = 0; i < f->n; i++) {
            if (nk_combo_item_label(ctx, f->list[i].name, NK_TEXT_LEFT)) {
                at = i;
            }
        }
        if (nk_combo_item_label(ctx, "Linux", NK_TEXT_LEFT)) {
            o->run_linux = 1;
            it = NULL;
        }
        nk_combo_end(ctx);
    }
    if (at >= 0 && !f->tool) {
        o->run_linux = 0;
        if (at != f->at) {
            change(a, f->list[at].number, NULL, 0);
        }
        it = f->at >= 0 ? &f->list[f->at] : NULL;
    }
    if (o->run_linux) {
        gui_note(ctx, "Linux in the place of Symbian, with a menu of its own. It has no telephone this way, and what happens in the phone's flash is not kept. "
                      "Contacts are kept on a memory card folder that changes are written back to.",
                 gui_color(GUI_MUTED));
        gui_fields(ctx, "Image", "Another Linux image. Empty: phantomos.bin next to the emulator.", field, 2);
        gui_cell(ctx);
        nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, o->linux_image, (int)sizeof o->linux_image, nk_filter_default);
        gui_cell(ctx);
        if (gui_button(ctx, "Browse", 1)) {
            gui_browse(a, o->linux_image, GUI_BROWSE_OPEN);
        }
    } else if (f->error[0]) {
        gui_note(ctx, f->error, gui_color(GUI_BAD));
    } else if (!f->n) {
        gui_note(ctx, "No firmware is installed yet, so Linux starts. To install one, choose the folder with "
                      "the phone's two firmware files and the audio DSP's image, or the files.",
                 gui_color(GUI_TEXT));
    }
    if (it) {
        ng_fwlib_describe(it, text, (int)sizeof text);
        gui_note(ctx, text, gui_color(GUI_MUTED));
        gui_fields(ctx, "Name", "To tell the installed ones apart.", field, 2);
        gui_cell(ctx);
        nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, f->name, (int)sizeof f->name, nk_filter_ascii);
        gui_cell(ctx);
        if (gui_button(ctx, "Rename", !f->tool && SDL_strcmp(f->name, it->name) != 0)) {
            change(a, it->number, f->name, 0);
            it = f->at >= 0 ? &f->list[f->at] : NULL;
        }
    }
    cells[0] = gui_fit(ctx, "Install from a folder");
    cells[1] = gui_fit(ctx, "Install files");
    cells[2] = gui_fit(ctx, "Remove");
    gui_flow(ctx, GUI_ROW_H, cells, 3);
    where = gui_cell(ctx);
    if (gui_button(ctx, "Install from a folder", !f->tool)) {
        gui_browse(a, f->paths, GUI_BROWSE_FOLDER);
    }
    gui_hint(ctx, where, "A folder with one firmware: the MCU file, a language pack and the audio DSP's image. It goes next to those installed. Or one with Linux: phantomos.bin.");
    where = gui_cell(ctx);
    if (gui_button(ctx, "Install files", !f->tool)) {
        gui_browse(a, f->paths, GUI_BROWSE_FILES);
    }
    gui_hint(ctx, where, "The files themselves, such as nem440.3c1, nem440.326 and E403A400H450.USB: choose all of them at once. Or Linux: phantomos.bin.");
    where = gui_cell(ctx);
    if (gui_button(ctx, "Remove", it && off && !f->tool) && sure_to_remove(a, it)) {
        change(a, it->number, NULL, 1);
    }
    gui_hint(ctx, where, "Removes the firmware chosen above and what its phone has saved. Not while a phone runs.");
}
