/* ngage-emu-gui: starts ngage-emu with the options chosen in its window,
 * and shows and changes the running phone's memory and voltages over the
 * emulator's monitor (monitor.h). A program of its own: the emulator runs
 * as fast with it as without. */
#include "app.h"

#include <SDL3/SDL_main.h>

#include <stdarg.h>

#define OPTIONS_FILE "GUI.txt"
#define WINDOW_W     1000
#define WINDOW_H     740

static Uint32 path_event; /* data1: the path, data2: the field for it */

void gui_say(GuiApp *a, int bad, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(a->message, sizeof a->message, fmt, ap);
    va_end(ap);
    a->message_bad = bad;
}

/* ---- file dialogs ---- */

/* May run on another thread: the path goes through the event queue. */
static void SDLCALL path_chosen(void *field, const char *const *files, int filter)
{
    SDL_Event e;
    (void)filter;
    if (!files || !files[0]) {
        return;
    }
    SDL_zero(e);
    e.type = path_event;
    e.user.data1 = SDL_strdup(files[0]);
    e.user.data2 = field;
    if (!SDL_PushEvent(&e)) {
        SDL_free(e.user.data1);
    }
}

void gui_browse(GuiApp *a, char *field, int kind)
{
    const char *from = field[0] ? field : NULL;
    if (kind == GUI_BROWSE_FOLDER) {
        SDL_ShowOpenFolderDialog(path_chosen, field, a->window, from, false);
    } else if (kind == GUI_BROWSE_SAVE) {
        SDL_ShowSaveFileDialog(path_chosen, field, a->window, NULL, 0, from);
    } else {
        SDL_ShowOpenFileDialog(path_chosen, field, a->window, NULL, 0, from, false);
    }
}

/* ---- the kept options ---- */

/* Next to the emulator's own settings. */
static char *options_path(void)
{
    const char *env = SDL_getenv("NGAGE_EMU_DATA");
    char *dir = env && *env ? SDL_strdup(env) : SDL_GetPrefPath("", "ngage-emu"), *path = NULL;
    if (dir) {
        SDL_asprintf(&path, "%s/%s", dir, OPTIONS_FILE);
        SDL_free(dir);
    }
    return path;
}

/* The emulator next to this program. */
static void find_emulator(GuiOptions *o)
{
    static const char *const names[] = {
#ifdef SDL_PLATFORM_WINDOWS
        "ngage-emu.exe",
#else
        "ngage-emu",
        "ngage-emu.app/Contents/MacOS/ngage-emu",
        "../../../ngage-emu.app/Contents/MacOS/ngage-emu", /* this one in a bundle too */
#endif
    };
    const char *base = SDL_GetBasePath();
    size_t i;
    if (o->emulator[0] && SDL_GetPathInfo(o->emulator, NULL)) {
        return;
    }
    for (i = 0; base && i < SDL_arraysize(names); i++) {
        char path[GUI_PATH];
        SDL_PathInfo info;
        SDL_snprintf(path, sizeof path, "%s%s", base, names[i]);
        if (SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE) {
            SDL_strlcpy(o->emulator, path, sizeof o->emulator);
            return;
        }
    }
}

static void load_options(GuiOptions *o)
{
    char *path = options_path(), *text = path ? (char *)SDL_LoadFile(path, NULL) : NULL;
    gui_options_default(o);
    if (text) {
        gui_options_parse(o, text);
    }
    SDL_free(text);
    SDL_free(path);
    find_emulator(o);
}

static void save_options(GuiApp *a)
{
    char *path = options_path(), *text = gui_options_text(&a->opt);
    if (path && text && !SDL_SaveFile(path, text, SDL_strlen(text))) {
        gui_say(a, 1, "Cannot keep the options: %s", SDL_GetError());
    }
    SDL_free(text);
    SDL_free(path);
}

/* ---- the window ---- */

/* The system's own fonts, or Nuklear's built-in one, which is small and
 * has only ASCII. */
static struct nk_font *add_font(struct nk_font_atlas *atlas, const char *const *paths, size_t n, float size, float scale)
{
    struct nk_font_config cfg = nk_font_config(size * scale);
    struct nk_font *font = NULL;
    size_t i, len;
    for (i = 0; i < n && !font; i++) {
        void *data = SDL_LoadFile(paths[i], &len);
        if (data) {
            font = nk_font_atlas_add_from_memory(atlas, data, len, size * scale, &cfg); /* copies it */
            SDL_free(data);
        }
    }
    return font ? font : nk_font_atlas_add_default(atlas, 13.0f * scale, &cfg);
}

static void set_style(struct nk_context *ctx)
{
    struct nk_color t[NK_COLOR_COUNT];
    const struct nk_color accent = nk_rgb(60, 125, 200), bright = nk_rgb(85, 150, 225);
    t[NK_COLOR_TEXT] = nk_rgb(215, 218, 222);
    t[NK_COLOR_WINDOW] = nk_rgb(36, 39, 44);
    t[NK_COLOR_HEADER] = nk_rgb(44, 48, 54);
    t[NK_COLOR_BORDER] = nk_rgb(62, 67, 75);
    t[NK_COLOR_BUTTON] = nk_rgb(56, 61, 69);
    t[NK_COLOR_BUTTON_HOVER] = nk_rgb(70, 76, 86);
    t[NK_COLOR_BUTTON_ACTIVE] = nk_rgb(48, 52, 59);
    t[NK_COLOR_TOGGLE] = nk_rgb(24, 26, 30);
    t[NK_COLOR_TOGGLE_HOVER] = nk_rgb(56, 61, 69);
    t[NK_COLOR_TOGGLE_CURSOR] = accent;
    t[NK_COLOR_SELECT] = nk_rgb(36, 39, 44);
    t[NK_COLOR_SELECT_ACTIVE] = nk_rgb(40, 90, 150);
    t[NK_COLOR_SLIDER] = nk_rgb(24, 26, 30);
    t[NK_COLOR_SLIDER_CURSOR] = accent;
    t[NK_COLOR_SLIDER_CURSOR_HOVER] = bright;
    t[NK_COLOR_SLIDER_CURSOR_ACTIVE] = bright;
    t[NK_COLOR_PROPERTY] = nk_rgb(24, 26, 30);
    t[NK_COLOR_EDIT] = nk_rgb(24, 26, 30);
    t[NK_COLOR_EDIT_CURSOR] = nk_rgb(215, 218, 222);
    t[NK_COLOR_COMBO] = nk_rgb(24, 26, 30);
    t[NK_COLOR_CHART] = nk_rgb(24, 26, 30);
    t[NK_COLOR_CHART_COLOR] = accent;
    t[NK_COLOR_CHART_COLOR_HIGHLIGHT] = nk_rgb(255, 170, 60);
    t[NK_COLOR_SCROLLBAR] = nk_rgb(30, 33, 37);
    t[NK_COLOR_SCROLLBAR_CURSOR] = nk_rgb(70, 76, 86);
    t[NK_COLOR_SCROLLBAR_CURSOR_HOVER] = nk_rgb(85, 92, 104);
    t[NK_COLOR_SCROLLBAR_CURSOR_ACTIVE] = nk_rgb(85, 92, 104);
    t[NK_COLOR_TAB_HEADER] = nk_rgb(44, 48, 54);
    t[NK_COLOR_KNOB] = nk_rgb(24, 26, 30);
    t[NK_COLOR_KNOB_CURSOR] = accent;
    t[NK_COLOR_KNOB_CURSOR_HOVER] = bright;
    t[NK_COLOR_KNOB_CURSOR_ACTIVE] = bright;
    nk_style_from_table(ctx, t);
    ctx->style.chart.show_markers = false;
}

/* Makes the user interface for the display's scale, again when it changes. */
static void make_ui(GuiApp *a)
{
    static const char *const text_fonts[] = {
        "C:/Windows/Fonts/segoeui.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
    };
    static const char *const mono_fonts[] = {
        "C:/Windows/Fonts/consola.ttf",
        "/System/Library/Fonts/Supplemental/Andale Mono.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
    };
    struct nk_font_atlas *atlas;
    float scale = SDL_GetWindowDisplayScale(a->window);
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    if (a->ctx) {
        nk_sdl_shutdown(a->ctx);
    }
    SDL_SetRenderScale(a->renderer, scale, scale);
    a->ctx = nk_sdl_init(a->window, a->renderer, nk_sdl_allocator());
    atlas = nk_sdl_font_stash_begin(a->ctx);
    a->text_font = add_font(atlas, text_fonts, SDL_arraysize(text_fonts), 17.0f, scale);
    a->mono_font = add_font(atlas, mono_fonts, SDL_arraysize(mono_fonts), 15.0f, scale);
    nk_sdl_font_stash_end(a->ctx);
    a->text_font->handle.height /= scale;
    a->mono_font->handle.height /= scale;
    set_style(a->ctx);
    nk_style_set_font(a->ctx, &a->text_font->handle);
}

static int open_window(GuiApp *a)
{
    float size;
    if (!SDL_CreateWindowAndRenderer("ngage-emu", WINDOW_W, WINDOW_H,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN,
                                     &a->window, &a->renderer)) {
        return 0;
    }
    /* Windows and Linux count a window's size in pixels, macOS in points. */
    size = SDL_GetWindowDisplayScale(a->window) / SDL_GetWindowPixelDensity(a->window);
    if (size > 0.0f) {
        SDL_SetWindowSize(a->window, (int)(WINDOW_W * size), (int)(WINDOW_H * size));
        SDL_SetWindowMinimumSize(a->window, (int)(820 * size), (int)(520 * size));
        SDL_SetWindowPosition(a->window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
    SDL_SetRenderVSync(a->renderer, 1);
    make_ui(a);
    SDL_ShowWindow(a->window);
    return 1;
}

/* Asks what becomes of a phone that still runs; is it all right to leave? */
static int may_leave(GuiApp *a)
{
    const SDL_MessageBoxButtonData buttons[] = {
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel" },
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "End and close" },
    };
    SDL_MessageBoxData box = { SDL_MESSAGEBOX_INFORMATION, NULL, "The phone is still running", NULL, 2, buttons, NULL };
    const int live = gui_live(a);
    int pressed = 0;
    if (!a->process) {
        return 1; /* one started elsewhere runs on */
    }
    if (a->stopping) {
        a->closing = 1;
        return 0;
    }
    box.window = a->window;
    box.message = live ? "End the emulator and close? The phone's state is kept."
                       : "The emulator does not answer yet. End it at once and close? What the phone saved in this run is lost.";
    if (SDL_ShowMessageBox(&box, &pressed) && pressed == 1) {
        a->closing = 1;
        if (live) {
            gui_stop(a);
        } else {
            gui_kill(a);
        }
    }
    return 0;
}

/* One event; 0 to leave. */
static int handle_event(GuiApp *a, SDL_Event *e, int *rescale)
{
    if (e->type == SDL_EVENT_QUIT || e->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        return !may_leave(a);
    }
    if (e->type == path_event) {
        SDL_strlcpy((char *)e->user.data2, (const char *)e->user.data1, GUI_PATH);
        SDL_free(e->user.data1);
        return 1;
    }
    if (e->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
        *rescale = 1;
        return 1;
    }
    SDL_ConvertEventToRenderCoordinates(a->renderer, e);
    nk_sdl_handle_event(a->ctx, e);
    return 1;
}

static void draw(GuiApp *a)
{
    int w = 0, h = 0;
    float sx = 1.0f, sy = 1.0f;
    SDL_GetRenderOutputSize(a->renderer, &w, &h);
    SDL_GetRenderScale(a->renderer, &sx, &sy);
    gui_ui(a, (int)((float)w / sx), (int)((float)h / sy));
    SDL_SetRenderDrawColor(a->renderer, 36, 39, 44, 255);
    SDL_RenderClear(a->renderer);
    nk_sdl_render(a->ctx, NK_ANTI_ALIASING_ON);
    nk_sdl_update_TextInput(a->ctx);
    SDL_RenderPresent(a->renderer);
}

/* Takes in what has happened and draws; 0 to leave. */
static int frame(GuiApp *a, int wait_ms)
{
    SDL_Event e;
    int more, stay = 1, rescale = 0;
    nk_input_begin(a->ctx);
    more = SDL_WaitEventTimeout(&e, wait_ms);
    while (more && stay) {
        stay = handle_event(a, &e, &rescale);
        more = SDL_PollEvent(&e);
    }
    nk_input_end(a->ctx);
    if (rescale) {
        make_ui(a);
    }
    gui_run_poll(a);
    if (a->closing && !a->process) {
        return 0;
    }
    draw(a);
    return stay;
}

int main(int argc, char **argv)
{
    static GuiApp app;
    GuiApp *a = &app;
    (void)argc;
    (void)argv;
    if (!SDL_Init(SDL_INIT_VIDEO) || !NET_Init()) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ngage-emu", SDL_GetError(), NULL);
        return 1;
    }
    path_event = SDL_RegisterEvents(1);
    load_options(&a->opt);
    a->speed_mhz = a->speed_percent = -1.0;
    a->channel = (int)NG_ADC_VBAT;
    a->log_follow = 1;
    a->mem.addr = 0x0A000000u;
    SDL_strlcpy(a->mem.addr_text, "0A000000", sizeof a->mem.addr_text);
    if (!a->opt.emulator[0]) {
        gui_say(a, 1, "Choose the ngage-emu program under Files");
    }
    if (!open_window(a)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ngage-emu", SDL_GetError(), NULL);
        return 1;
    }
    while (frame(a, 30)) {
    }
    save_options(a);
    gui_client_close(&a->client);
    nk_sdl_shutdown(a->ctx);
    SDL_DestroyRenderer(a->renderer);
    SDL_DestroyWindow(a->window);
    NET_Quit();
    SDL_Quit();
    return 0;
}
