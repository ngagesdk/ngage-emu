/* ngage-emu-gui: the window's contents, but for the memory tab
 * (memview.c). */
#include "app.h"
#include "readings.h"

/* ---- helpers ---- */

void gui_hint(struct nk_context *ctx, struct nk_rect where, const char *text)
{
    const struct nk_user_font *f = ctx->style.font;
    const float room = nk_window_get_width(ctx) - 8.0f, most = SDL_min(380.0f, room - 24.0f);
    const float line = f->height + 5.0f, at = ctx->input.mouse.pos.x;
    static Uint64 scrolled;
    float w;
    int rows;
    /* Nuklear does not scroll what is behind a hint. */
    if (ctx->input.mouse.scroll_delta.y != 0.0f) {
        scrolled = SDL_GetTicks();
    }
    if (scrolled && SDL_GetTicks() - scrolled < 500) {
        return;
    }
    if (!nk_window_is_hovered(ctx) || !nk_input_is_mouse_hovering_rect(&ctx->input, where)) {
        return;
    }
    w = f->width(f->userdata, f->height, text, (int)SDL_strlen(text));
    rows = w > most ? (int)(w * 1.15f / most) + 1 : 1;
    w = SDL_min(w, most) + 24.0f;
    /* Further left where it would leave the window. */
    if (nk_tooltip_begin_offset(ctx, w, NK_TOP_LEFT, nk_vec2(SDL_min(room - w - at, 0.0f), 16))) {
        nk_layout_row_dynamic(ctx, line * (float)rows, 1);
        if (rows > 1) {
            nk_label_wrap(ctx, text);
        } else {
            nk_label(ctx, text, NK_TEXT_LEFT);
        }
        nk_tooltip_end(ctx);
    }
}

int gui_button(struct nk_context *ctx, const char *label, int enabled)
{
    struct nk_style_button style = ctx->style.button;
    if (enabled) {
        return nk_button_label(ctx, label);
    }
    /* Nuklear only makes colors darker, which on a light window looks as if
     * the button could be pressed. */
    style.normal = style.hover = style.active = nk_style_item_color(gui_color(GUI_WINDOW));
    style.text_normal = style.text_hover = style.text_active = gui_color(GUI_OFF);
    style.disabled_factor = 1.0f;
    nk_widget_disable_begin(ctx);
    nk_button_label_styled(ctx, &style, label);
    nk_widget_disable_end(ctx);
    return 0;
}

void gui_fields(struct nk_context *ctx, const char *label, const char *hint, const GuiCell *fields, int n)
{
    GuiCell cells[GUI_CELLS] = { { GUI_LABEL_W, 0 } };
    struct nk_rect where;
    SDL_memcpy(cells + 1, fields, (size_t)n * sizeof *fields);
    gui_flow_labelled(ctx, GUI_ROW_H, cells, n + 1);
    where = gui_cell(ctx);
    nk_label(ctx, label, NK_TEXT_LEFT);
    if (hint) {
        gui_hint(ctx, where, hint);
    }
}

void gui_row(struct nk_context *ctx, const char *label, const char *hint)
{
    static const GuiCell one = { 170, GUI_GROW };
    gui_fields(ctx, label, hint, &one, 1);
    gui_cell(ctx);
}

void gui_row_short(struct nk_context *ctx, const char *label, const char *hint)
{
    static const GuiCell one = { 130, 200 };
    gui_fields(ctx, label, hint, &one, 1);
    gui_cell(ctx);
}

/* For Nuklear (nk.h): str has NK_MAX_NUMBER_BUFFER bytes. */
char *gui_dtoa(char *str, double d)
{
    SDL_snprintf(str, NK_MAX_NUMBER_BUFFER, "%.17g", d);
    return str;
}

float gui_left(const GuiApp *a, float below)
{
    const struct nk_panel *l = a->ctx->current->layout;
    return SDL_max(a->bottom - (l->at_y + l->row.height) - a->ctx->style.window.spacing.y - below, 60.0f);
}

void gui_cards(GuiApp *a, const char *name, const GuiCard *cards, int n, float min_w, float below)
{
    struct nk_context *ctx = a->ctx;
    GuiPage *p = &a->page[a->tab];
    float weight[GUI_PANELS] = { 0 };
    int i;
    for (i = 0; i < n; i++) {
        weight[i] = cards[i].state == NK_MAXIMIZED ? cards[i].weight : 40.0f;
    }
    if (!gui_page_begin(ctx, p, name, gui_left(a, below), weight, n, min_w)) {
        return;
    }
    for (i = 0; i < n; i++) {
        if (!gui_panel_begin(ctx, p, i)) {
            continue; /* scrolled away */
        }
        if (gui_section(ctx, cards[i].title, cards[i].state)) {
            cards[i].draw(a, cards[i].arg);
            nk_tree_pop(ctx);
        }
        gui_panel_end(ctx, p, i);
    }
    gui_page_end(ctx);
}

static void edit(struct nk_context *ctx, char *field, size_t cap)
{
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, field, (int)cap, nk_filter_default);
}

static void text_row(struct nk_context *ctx, const char *label, char *field, size_t cap, const char *hint)
{
    gui_row(ctx, label, hint);
    edit(ctx, field, cap);
}

/* A path of GUI_PATH bytes. */
static void path_row(GuiApp *a, const char *label, char *field, int kind, const char *hint)
{
    static const GuiCell cells[] = { { 170, GUI_GROW }, { 70, 0 } };
    gui_fields(a->ctx, label, hint, cells, 2);
    gui_cell(a->ctx);
    edit(a->ctx, field, GUI_PATH);
    gui_cell(a->ctx);
    if (nk_button_label(a->ctx, "Browse")) {
        gui_browse(a, field, kind);
    }
}

typedef struct Check
{
    const char *label;
    int *on;
    const char *hint;
} Check;

static void checks(struct nk_context *ctx, const Check *c, int n)
{
    GuiCell cells[GUI_CELLS];
    int i;
    for (i = 0; i < n; i++) {
        cells[i] = gui_fit_check(ctx, c[i].label);
        cells[i].max = GUI_GROW;
    }
    gui_flow(ctx, GUI_ROW_H, cells, n);
    for (i = 0; i < n; i++) {
        struct nk_rect where = gui_cell(ctx);
        nk_bool v = *c[i].on != 0;
        nk_checkbox_label(ctx, c[i].label, &v);
        *c[i].on = v;
        gui_hint(ctx, where, c[i].hint);
    }
}

static void choice_row(struct nk_context *ctx, const char *label, const char *const *items, int n, int *chosen,
                       const char *hint)
{
    gui_row(ctx, label, hint);
    *chosen = nk_combo(ctx, items, n, *chosen, 24, nk_vec2(nk_widget_width(ctx), 200));
}

/* A service that listens on a port. */
static void port_row(struct nk_context *ctx, const char *label, int *port, const char *hint)
{
    gui_row_short(ctx, label, hint);
    nk_property_int(ctx, "#Port", 1, port, 65535, 1, 1.0f);
}

/* nk_tree_push, whose __COUNTER__ is not C99. */
int gui_section(struct nk_context *ctx, const char *title, enum nk_collapse_states state)
{
    return nk_tree_push_hashed(ctx, NK_TREE_TAB, title, state, title, (int)SDL_strlen(title), 0);
}

/* ---- the tabs ---- */

static void card_and_app(GuiApp *a, int arg)
{
    static const GuiCell cells[] = { { 170, GUI_GROW }, { 70, 0 }, { 50, 0 } };
    struct nk_context *ctx = a->ctx;
    GuiOptions *o = &a->opt;
    const Check two[] = {
        { "Write changes back to the card folder", &o->writable, "Otherwise what the phone writes to its card is dropped when the run ends." },
        { "Start fresh and keep nothing", &o->fresh, "Starts from the firmware as it was installed, without the kept C: drive and settings." },
    };
    (void)arg;
    gui_fields(ctx, "Memory card", "A folder, a zip file or an AaruFormat image of a card. Empty: an empty card.", cells, 3);
    gui_cell(ctx);
    edit(ctx, o->card, sizeof o->card);
    gui_cell(ctx);
    if (nk_button_label(ctx, "Folder")) {
        gui_browse(a, o->card, GUI_BROWSE_FOLDER);
    }
    gui_cell(ctx);
    if (nk_button_label(ctx, "File")) {
        gui_browse(a, o->card, GUI_BROWSE_OPEN);
    }
    path_row(a, "Application", o->app, GUI_BROWSE_OPEN,
             "An .exe or .app to put on the emulated card and start with the phone.");
    path_row(a, "Recognizer", o->recognizer, GUI_BROWSE_OPEN,
             "What starts the application at boot. Empty: ngagelink.mdl of the N-Gage SDK.");
    checks(ctx, two, 2);
}

/* A real N-Gage as the controller: --controller auto or its address. */
static void controller_option(struct nk_context *ctx, char *where, size_t cap)
{
    enum
    {
        NONE,
        PAIRED,
        ADDRESS
    };
    static const char *const phones[] = { "None", "The paired one (Windows)", "The one with this Bluetooth address:" };
    static int by_address; /* the field is there while it is empty, too */
    int is = !SDL_strcmp(where, "auto") ? PAIRED : where[0] || by_address ? ADDRESS
                                                                          : NONE;
    int now = is;
    choice_row(ctx, "N-Gage as controller", phones, (int)SDL_arraysize(phones), &now,
               "Play with the keys of a real N-Gage that runs PhantomOS: open Gamepad there, under Apps, and start here.");
    if (now != is) {
        SDL_strlcpy(where, now == PAIRED ? "auto" : "", cap);
    }
    by_address = now == ADDRESS;
    if (by_address) {
        text_row(ctx, "Its address", where, cap, "Such as 00:60:57:12:34:56. PhantomOS shows it on its Bluetooth page.");
    }
}

static void window_options(GuiApp *a, int arg)
{
    static const char *const screens[] = { "The phone, with its keys around the screen", "Only the phone's screen",
                                           "Only the phone's screen, filling the window" };
    struct nk_context *ctx = a->ctx;
    GuiOptions *o = &a->opt;
    const Check two[] = {
        { "Start fullscreen", &o->fullscreen, "F11 changes between fullscreen and window while it runs." },
        { "No window, as fast as possible", &o->headless,
          "For automatic runs. The phone stops after 10 seconds of its own time unless \"Stop after\" says otherwise." },
    };
    (void)arg;
    choice_row(ctx, "Show", screens, (int)SDL_arraysize(screens), &o->screen, NULL);
    gui_row_short(ctx, "Size", "Times 640 x 480 pixels.");
    nk_property_int(ctx, "#Times", 1, &o->scale, 8, 1, 0.05f);
    controller_option(ctx, o->controller, sizeof o->controller);
    checks(ctx, two, 2);
    text_row(ctx, "Stop after", o->cycles, sizeof o->cycles, "CPU cycles, 104000000 to a second at the usual CPU speed. Empty: no limit.");
    if (o->headless) {
        text_row(ctx, "Key presses", o->presses, sizeof o->presses,
                 "CPU cycle and key, such as: 4300000000 left softkey; 5000000000 menu");
    }
}

static void phone_options(GuiApp *a, int arg)
{
    static const char *const nets[] = { "As kept by ngage-emu network", "On, for this run", "Off, for this run" };
    struct nk_context *ctx = a->ctx;
    GuiOptions *o = &a->opt;
    const Check dsps[] = {
        { "Use a stand-in for the audio DSP", &o->adsp_stand_in,
          "Instead of its own firmware, which runs when it is installed. Faster while music would play, but plays none." },
    };
    (void)arg;
    gui_note(ctx, "For the next run only. What is kept for every start is on the Connections tab.", gui_color(GUI_MUTED));
    text_row(ctx, "IMEI", o->imei, sizeof o->imei, "15 digits, for this run; with 14, the check digit is added. Empty: the kept one, or a GSM modem's.");
    text_row(ctx, "Card id (CID)", o->cid, sizeof o->cid, "32 hex digits, for this run. Empty: the kept one.");
    text_row(ctx, "GSM modem", o->modem, sizeof o->modem, "auto, off or a serial port, for this run. Empty: as kept.");
    text_row(ctx, "Bluetooth", o->bluetooth, sizeof o->bluetooth,
             "The host's controller for this run, as ngage-emu bluetooth takes it: off, module, usb, wsl and so on. Empty: as kept.");
    choice_row(ctx, "Network", nets, (int)SDL_arraysize(nets), &o->network,
               "Does the phone's data connection reach this computer's network and the Internet?");
    text_row(ctx, "CPU speed", o->cpu_mhz, sizeof o->cpu_mhz,
             "In MHz, 52 to 312, such as 130 or 156. Empty: the phone's 104. At multiples of 26 all its timers stay right.");
    checks(ctx, dsps, (int)SDL_arraysize(dsps));
    gui_note(ctx, "Start with other voltages: set them on the Voltages tab. With hardware faults: on the Faults tab.",
             gui_color(GUI_MUTED));
}

static void debug_options(GuiApp *a, int arg)
{
    static const char *const logs[] = { "Normal", "Messages and settings between the chips",
                                        "Every instruction (very slow)" };
    static const char *const gdbs[] = { "Off", "On", "On; the phone waits for the debugger",
                                        "On; the phone waits when the application starts" };
    struct nk_context *ctx = a->ctx;
    GuiOptions *o = &a->opt;
    const Check some[] = {
        { "Serve the FBUS service port", &o->fbus, "The bytes on the phone's service line, on a local port." },
        { "Log the memory card driver", &o->trace_mmcif, "What games ask the card driver, and its answers." },
        { "Report where the time went", &o->profile, "In the log, when the run ends." },
        { "Run on after bad memory accesses", &o->lenient, "Gives the phone an external abort instead of stopping the emulation." },
        { "Run every idle pass", &o->no_idle_skip, "The run is the same, only slower. For checking the emulator." },
        { "Use the interpreter", &o->interpreter, "Instead of machine code. The run is the same, only slower. For checking the emulator." },
    };
    (void)arg;
    choice_row(ctx, "GDB server", gdbs, (int)SDL_arraysize(gdbs), &o->gdb, "For gdb, VS Code or Visual Studio.");
    if (o->gdb != GUI_GDB_OFF) {
        port_row(ctx, "GDB port", &o->gdb_port, NULL);
    }
    choice_row(ctx, "Log", logs, (int)SDL_arraysize(logs), &o->log, NULL);
    if (o->log == GUI_LOG_TRACE) {
        text_row(ctx, "Trace from", o->trace_from, sizeof o->trace_from, "CPU cycle. Empty: from the start.");
    }
    port_row(ctx, "Monitor port", &o->mon_port,
             "Where this program reaches the emulator. A start takes the next free one from here on.");
    checks(ctx, some, (int)SDL_arraysize(some));
    if (o->fbus) {
        port_row(ctx, "FBUS port", &o->fbus_port, NULL);
    }
}

static void file_options(GuiApp *a, int arg)
{
    GuiOptions *o = &a->opt;
    (void)arg;
    path_row(a, "Emulator", o->emulator, GUI_BROWSE_OPEN, "The ngage-emu program.");
    path_row(a, "Data folder", o->data_dir, GUI_BROWSE_FOLDER,
             "Another folder with the firmware and the phone's state, for tests that must not change the usual one. Empty: the usual one.");
    path_row(a, "Record sound to", o->wav, GUI_BROWSE_SAVE, "A WAV file.");
    path_row(a, "Save the screen to", o->screenshot, GUI_BROWSE_SAVE, "A BMP file, written when the run ends.");
}

static void launch_tab(GuiApp *a)
{
    static const GuiCard cards[] = {
        { "Firmware or Linux", NK_MAXIMIZED, 160, gui_firmware_card, 0 },
        { "Card and application", NK_MAXIMIZED, 160, card_and_app, 0 },
        { "Phone", NK_MAXIMIZED, 328, phone_options, 0 },
        { "Window and controller", NK_MAXIMIZED, 188, window_options, 0 },
        { "Debugging and logging", NK_MAXIMIZED, 220, debug_options, 0 },
        { "Files", NK_MAXIMIZED, 160, file_options, 0 },
    };
    static const GuiCell line[] = { { 220, GUI_GROW }, { 120, 0 }, { 80, 0 } };
    static char shown[8192];
    struct nk_context *ctx = a->ctx;
    char err[256], **args;
    gui_cards(a, "options", cards, (int)SDL_arraysize(cards), 440, gui_flow_height(ctx, GUI_ROW_H, line, 3, 0));
    args = gui_args(&a->opt, a->opt.mon_port, err, (int)sizeof err);
    if (args) {
        gui_args_show(args, shown, sizeof shown);
        gui_args_free(args);
    } else {
        shown[0] = 0;
    }
    gui_flow(ctx, GUI_ROW_H, line, 3);
    gui_cell(ctx);
    if (args) {
        nk_edit_string_zero_terminated(ctx, NK_EDIT_READ_ONLY | NK_EDIT_SELECTABLE | NK_EDIT_CLIPBOARD, shown,
                                       (int)sizeof shown, nk_filter_default);
    } else {
        nk_label_colored(ctx, err, NK_TEXT_LEFT, gui_color(GUI_BAD));
    }
    gui_cell(ctx);
    if (gui_button(ctx, "Copy command", args != NULL)) {
        SDL_SetClipboardText(shown);
    }
    gui_cell(ctx);
    if (nk_button_label(ctx, "Defaults")) {
        const int dark = a->opt.dark;
        char emulator[GUI_PATH];
        SDL_strlcpy(emulator, a->opt.emulator, sizeof emulator);
        gui_options_default(&a->opt);
        SDL_strlcpy(a->opt.emulator, emulator, sizeof a->opt.emulator);
        a->opt.dark = dark;
    }
}

/* ---- voltages ---- */

/* The readings as they are now, or as the next run starts with. */
static void readings_now(const GuiApp *a, NgSense *s)
{
    int i;
    if (gui_live(a) && a->client.have_sense) {
        *s = a->client.sense;
        return;
    }
    ng_asic_sense_defaults(s, gui_client_model(&a->client));
    for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
        if (a->opt.adc[i] >= 0) {
            s->adc[i] = (u16)a->opt.adc[i];
        }
    }
}

static void set_reading(GuiApp *a, int channel, int raw)
{
    raw = SDL_clamp(raw, 0, (int)NG_ADC_MAX);
    if (gui_live(a)) {
        gui_client_set_adc(&a->client, channel, raw);
    } else {
        a->opt.adc[channel] = raw;
    }
}

static void chart(GuiApp *a, int arg)
{
    struct nk_context *ctx = a->ctx;
    NgSense sense;
    const NgSense *now = &sense;
    int i, low = NG_ADC_MAX, high = 0;
    char s[96], t[32], u[32];
    const int ch = a->channel;
    (void)arg;
    if (!gui_live(a)) {
        gui_note(ctx, "Start the phone to see how a reading changes.", gui_color(GUI_MUTED));
        return;
    }
    readings_now(a, &sense);
    for (i = 0; i < a->history_n; i++) {
        int v = a->history[(a->history_first + i) % GUI_HISTORY][ch];
        low = SDL_min(low, v);
        high = SDL_max(high, v);
    }
    if (!a->history_n) {
        low = high = now->adc[ch];
    }
    nk_layout_row_dynamic(ctx, 20, 1);
    if (gui_reading(ch)->unit) {
        SDL_snprintf(s, sizeof s, "%s: %s to %s", gui_reading(ch)->name,
                     gui_reading_text(ch, low, t, (int)sizeof t), gui_reading_text(ch, high, u, (int)sizeof u));
    } else {
        SDL_snprintf(s, sizeof s, "%s: raw %d to %d", gui_reading(ch)->name, low, high);
    }
    nk_label(ctx, s, NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 90, 1);
    low = SDL_max(low - 20, 0);
    high = SDL_min(high + 20, (int)NG_ADC_MAX);
    if (nk_chart_begin(ctx, NK_CHART_LINES, GUI_HISTORY, (float)low, (float)high)) {
        /* The newest at the right edge. */
        for (i = 0; i < GUI_HISTORY; i++) {
            int k = i - (GUI_HISTORY - a->history_n);
            int v = k >= 0 ? a->history[(a->history_first + k) % GUI_HISTORY][ch] : a->history_n ? a->history[a->history_first][ch]
                                                                                                 : now->adc[ch];
            nk_chart_push(ctx, (float)v);
        }
        nk_chart_end(ctx);
    }
}

static void battery(GuiApp *a, const NgSense *now)
{
    /* From test boots of the emulated phone (docs/HARDWARE.md). */
    static const struct
    {
        const char *name;
        int mv;
        const char *hint;
    } levels[] = {
        { "Full", 4200, "4.2 V" },
        { "Half", 3850, "3.85 V" },
        { "Low", 3600, "3.6 V" },
        { "Almost empty", 3480, "3.48 V: the phone still starts." },
        { "Empty", 3200, "3.2 V: with this at the start the phone switches itself off after a few seconds." },
    };
    struct nk_context *ctx = a->ctx;
    const int ch = (int)NG_ADC_VBAT, was = gui_reading_value(ch, now->adc[ch]);
    int i, mv = was;
    static const GuiCell cells[] = { { 100, GUI_GROW }, { 130, 0 } };
    GuiCell buttons[SDL_arraysize(levels)];
    gui_fields(ctx, "Battery voltage", NULL, cells, 2);
    gui_cell(ctx);
    nk_slider_int(ctx, 3000, &mv, 4600, 10);
    gui_cell(ctx);
    if (mv == was) {
        nk_property_int(ctx, "#mV", gui_reading_value(ch, 0), &mv, gui_reading_value(ch, NG_ADC_MAX), 10, 3.0f);
    } else {
        nk_labelf(ctx, NK_TEXT_CENTERED, "%d mV", mv);
    }
    /* The slider leaves a voltage outside its ends alone until it is moved. */
    if (mv != was && !((was < 3000 && mv == 3000) || (was > 4600 && mv == 4600))) {
        set_reading(a, ch, gui_reading_raw(ch, mv));
        a->channel = ch;
    }
    for (i = 0; i < (int)SDL_arraysize(levels); i++) {
        buttons[i] = gui_fit(ctx, levels[i].name);
        buttons[i].max = 130;
    }
    gui_flow(ctx, GUI_ROW_H, buttons, (int)SDL_arraysize(levels));
    for (i = 0; i < (int)SDL_arraysize(levels); i++) {
        struct nk_rect where = gui_cell(ctx);
        if (nk_button_label(ctx, levels[i].name)) {
            set_reading(a, ch, gui_reading_raw(ch, levels[i].mv));
            a->channel = ch;
        }
        gui_hint(ctx, where, levels[i].hint);
    }
}

static void reading_columns(struct nk_context *ctx)
{
    static const GuiCell cells[] = { { 126, 150 }, { 60, GUI_GROW }, { 104, 120 }, { 86, 100 }, { 44, 60 } };
    gui_flow(ctx, 24, cells, (int)SDL_arraysize(cells));
}

/* The next cell of such a row. */
static void cell_text(struct nk_context *ctx, const char *s, nk_flags align)
{
    gui_cell(ctx);
    nk_label(ctx, s, align);
}

static void all_readings(GuiApp *a, const NgSense *now)
{
    struct nk_context *ctx = a->ctx;
    const int live = gui_live(a);
    int ch;
    reading_columns(ctx);
    cell_text(ctx, "Reading", NK_TEXT_LEFT);
    cell_text(ctx, "", NK_TEXT_LEFT);
    cell_text(ctx, "Raw, 0-1023", NK_TEXT_CENTERED);
    cell_text(ctx, "Phone sees", NK_TEXT_RIGHT);
    cell_text(ctx, "Reads", NK_TEXT_RIGHT);
    for (ch = 0; ch < (int)NG_ADC_CHANNELS; ch++) {
        const int was = now->adc[ch], modelled = ng_battery_channel((unsigned)ch) && gui_battery_on(a);
        int raw = was;
        char s[32], id[16];
        nk_bool chosen = a->channel == ch;
        struct nk_rect where;
        reading_columns(ctx);
        where = gui_cell(ctx);
        if (nk_selectable_label(ctx, gui_reading(ch)->name, NK_TEXT_LEFT, &chosen)) {
            a->channel = ch;
        }
        gui_hint(ctx, where, gui_reading(ch)->note);
        if (modelled) {
            cell_text(ctx, "modelled", NK_TEXT_CENTERED);
            SDL_snprintf(s, sizeof s, "%d", raw);
            cell_text(ctx, live ? s : "", NK_TEXT_CENTERED);
        } else {
            gui_cell(ctx);
            nk_slider_int(ctx, 0, &raw, (int)NG_ADC_MAX, 1);
            SDL_snprintf(id, sizeof id, "#%d:", ch);
            gui_cell(ctx);
            nk_property_int(ctx, id, 0, &raw, (int)NG_ADC_MAX, 1, 1.0f);
            if (raw != was) {
                set_reading(a, ch, raw);
                a->channel = ch;
            }
        }
        cell_text(ctx, modelled && !live ? "" : gui_reading_text(ch, raw, s, (int)sizeof s), NK_TEXT_RIGHT);
        SDL_snprintf(s, sizeof s, "%u", (unsigned)now->adc_reads[ch]);
        cell_text(ctx, live ? s : !modelled && a->opt.adc[ch] >= 0 ? "set"
                                                                   : "",
                  NK_TEXT_RIGHT);
    }
}

static void current_sensor(GuiApp *a, const NgSense *now)
{
    struct nk_context *ctx = a->ctx;
    const int was = gui_current_ma(now->zocus_ref, now->zocus_sample);
    int ma = was, ref = now->zocus_ref, sample = now->zocus_sample;
    struct nk_rect where;
    reading_columns(ctx);
    where = gui_cell(ctx);
    nk_label(ctx, "Battery current", NK_TEXT_LEFT);
    gui_hint(ctx, where, "The current sensor (Zocus). The firmware does not read it while it starts.");
    if (gui_battery_on(a)) {
        cell_text(ctx, "modelled", NK_TEXT_CENTERED);
        gui_cell(ctx);
        nk_labelf(ctx, NK_TEXT_CENTERED, "%d mA", ma);
    } else {
        gui_cell(ctx);
        nk_slider_int(ctx, -1100, &ma, 1100, 10);
        gui_cell(ctx);
        nk_property_int(ctx, "#mA", -1100, &ma, 1100, 10, 3.0f);
    }
    if (ma != was) {
        gui_client_set_zocus(&a->client, ref, gui_current_sample(ref, ma));
    }
    gui_cell(ctx);
    nk_labelf(ctx, NK_TEXT_RIGHT, "%d of %d", sample, ref);
    gui_cell(ctx);
    nk_labelf(ctx, NK_TEXT_RIGHT, "%u", (unsigned)now->zocus_reads);
}

static void battery_card(GuiApp *a, int arg)
{
    NgSense now;
    (void)arg;
    gui_battery_view(a);
    if (!gui_battery_on(a)) {
        readings_now(a, &now);
        battery(a, &now);
    }
}

static void readings_card(GuiApp *a, int arg)
{
    NgSense now;
    (void)arg;
    readings_now(a, &now);
    all_readings(a, &now);
    if (gui_live(a)) {
        current_sensor(a, &now);
    }
}

static void keep_readings(GuiApp *a)
{
    NgSense usual;
    int i;
    SDL_zero(usual);
    ng_asic_sense_defaults(&usual, gui_client_model(&a->client));
    for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
        a->opt.adc[i] = a->client.sense.adc[i] == usual.adc[i] ? -1 : a->client.sense.adc[i];
    }
    gui_battery_keep(a);
    for (i = 0; a->opt.battery && i < (int)NG_ADC_CHANNELS; i++) {
        if (ng_battery_channel((unsigned)i)) {
            a->opt.adc[i] = -1;
        }
    }
    gui_say(a, 0, "The next start uses these readings");
}

static void voltages_tab(GuiApp *a)
{
    static const GuiCard cards[] = {
        { "Battery", NK_MAXIMIZED, 280, battery_card, 0 },
        { "All readings", NK_MAXIMIZED, 480, readings_card, 0 },
        { "Last minute", NK_MAXIMIZED, 150, chart, 0 },
    };
    struct nk_context *ctx = a->ctx;
    const int live = gui_live(a);
    const char *note = live ? "The running phone: changes take effect at once" : "No phone is running: the next one starts with these readings";
    GuiCell cells[3];
    int i;
    cells[0] = gui_fit(ctx, note);
    cells[1] = gui_fit(ctx, "Keep for next start");
    cells[2] = gui_fit(ctx, "Back to normal");
    gui_flow(ctx, GUI_ROW_H, cells, 3);
    gui_cell(ctx);
    nk_label(ctx, note, NK_TEXT_LEFT);
    gui_cell(ctx);
    if (gui_button(ctx, "Keep for next start", live)) {
        keep_readings(a);
    }
    gui_cell(ctx);
    if (nk_button_label(ctx, "Back to normal")) {
        if (live) {
            gui_client_battery(&a->client, "off");
            gui_client_sense_default(&a->client);
        } else {
            for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
                a->opt.adc[i] = -1;
            }
            a->opt.battery = 0;
            a->opt.charger = 0;
        }
    }
    gui_cards(a, "voltages", cards, (int)SDL_arraysize(cards), 460, 0);
}

/* ---- the log ---- */

void gui_log_copy(const GuiLog *l)
{
    size_t cap = (size_t)l->n * (GUI_LOG_LINE + 1) + 1, n = 0;
    char *all = (char *)SDL_malloc(cap);
    int i;
    if (!all) {
        return;
    }
    all[0] = 0;
    for (i = 0; i < l->n; i++) {
        n += (size_t)SDL_snprintf(all + n, cap - n, "%s\n", gui_log_line(l, i));
    }
    SDL_SetClipboardText(all);
    SDL_free(all);
}

/* Not beyond the end: a list would be empty until it is put right, for good
 * while lines keep coming. */
void gui_scroll_end(struct nk_context *ctx, const char *name, int content, float height)
{
    /* 40: the bar below, and room to see that it is the end */
    nk_group_set_scroll(ctx, name, 0, (nk_uint)SDL_max(content - (int)height + 40, 0));
}

void gui_log_view(GuiApp *a, const char *name, const GuiLog *l, unsigned *shown, int follow, struct nk_color (*color)(const char *line),
                  float height)
{
    struct nk_context *ctx = a->ctx;
    struct nk_list_view view;
    const struct nk_user_font *f = &a->mono_font->handle;
    const int line = (int)f->height + 3;
    const float width = f->width(f->userdata, f->height, "0", 1) * (float)GUI_LOG_LINE;
    int i;
    /* No space between the lines, but after the last row. */
    nk_style_push_vec2(ctx, &ctx->style.window.spacing, nk_vec2(4, 0));
    nk_layout_row_dynamic(ctx, height - 1.0f, 1);
    if (nk_list_view_begin(ctx, &view, name, NK_WINDOW_BORDER, line, l->n)) {
        nk_style_push_font(ctx, f);
        nk_layout_row_static(ctx, (float)line, (int)width, 1);
        for (i = view.begin; i < view.end && i < l->n; i++) {
            const char *s = gui_log_line(l, i);
            nk_text_colored(ctx, s, (int)SDL_strlen(s), NK_TEXT_LEFT, color(s));
        }
        nk_style_pop_font(ctx);
        nk_list_view_end(&view);
    }
    nk_style_pop_vec2(ctx);
    nk_layout_row_dynamic(ctx, 1, 1);
    if (follow && *shown != l->serial) {
        gui_scroll_end(ctx, name, l->n * line, height);
        *shown = l->serial;
    }
}

static struct nk_color log_color(const char *s)
{
    return gui_color(!SDL_strncmp(s, "[error]", 7) ? GUI_BAD : !SDL_strncmp(s, "[warn]", 6) ? GUI_WARNING
                                                                                            : GUI_TEXT);
}

static void log_tab(GuiApp *a)
{
    struct nk_context *ctx = a->ctx;
    struct nk_rect where;
    nk_bool follow = a->log_follow != 0;
    GuiCell cells[3];
    cells[0] = gui_fit_check(ctx, "Follow the newest line");
    cells[1] = gui_fit(ctx, "Copy all");
    cells[2] = gui_fit(ctx, "Clear");
    gui_flow(ctx, GUI_ROW_H, cells, 3);
    where = gui_cell(ctx);
    nk_checkbox_label(ctx, "Follow the newest line", &follow);
    a->log_follow = follow;
    gui_hint(ctx, where, "Turn this off to read further up while the phone runs.");
    gui_cell(ctx);
    if (gui_button(ctx, "Copy all", a->log.n > 0)) {
        gui_log_copy(&a->log);
    }
    gui_cell(ctx);
    if (gui_button(ctx, "Clear", a->log.n > 0)) {
        gui_log_clear(&a->log);
    }
    gui_log_view(a, "log", &a->log, &a->log_shown, a->log_follow, log_color, gui_left(a, 0));
}

/* ---- the top ---- */

static const char *state_text(const GuiApp *a, struct nk_color *color)
{
    const GuiClient *c = &a->client;
    *color = gui_color(GUI_BUSY);
    if (a->stopping) {
        return "Stopping";
    }
    if (gui_live(a)) {
        if (!SDL_strcmp(c->run, "running")) {
            *color = gui_color(GUI_GOOD);
            return "Running";
        }
        return !SDL_strcmp(c->run, "paused")     ? "Paused"
               : !SDL_strcmp(c->run, "debugger") ? "Held by the debugger"
                                                 : "Switched off";
    }
    if (a->process) {
        return "Starting";
    }
    if (c->state != GUI_CLIENT_OFF) {
        return "Waiting";
    }
    *color = gui_color(GUI_MUTED);
    return "Not running";
}

static int sure_to_kill(GuiApp *a)
{
    const SDL_MessageBoxButtonData buttons[] = {
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel" },
        { 0, 1, "End it" },
    };
    const SDL_MessageBoxData box = {
        SDL_MESSAGEBOX_WARNING, a->window, "End the emulator at once?",
        "What the phone saved in this run is lost. Stop ends it with the phone's state kept.",
        (int)SDL_arraysize(buttons), buttons, NULL
    };
    int pressed = 0;
    return SDL_ShowMessageBox(&box, &pressed) && pressed == 1;
}

static void top_bar(GuiApp *a)
{
    struct nk_context *ctx = a->ctx;
    const int live = gui_live(a), off = !a->process && a->client.state == GUI_CLIENT_OFF;
    const int paused = live && !SDL_strcmp(a->client.run, "paused");
    const int running = live && !SDL_strcmp(a->client.run, "running");
    static const GuiCell cells[] = { { 64, 80 }, { 64, 80 }, { 72, 80 }, { 90, 0 }, { 76, 80 }, { 110, 150 }, { 230, GUI_GROW }, { 60, 0 } };
    struct nk_color color;
    char speed[64] = "";
    struct nk_rect where;
    const char *state = state_text(a, &color);
    if (running && a->speed_percent >= 0.0) {
        SDL_snprintf(speed, sizeof speed, "%d%% speed   %d MHz   port %d", (int)(a->speed_percent + 0.5),
                     (int)(a->speed_mhz + 0.5), a->port);
    } else if (live) {
        SDL_snprintf(speed, sizeof speed, "port %d", a->port);
    }
    gui_flow(ctx, 30, cells, (int)SDL_arraysize(cells));
    gui_cell(ctx);
    if (gui_button(ctx, "Start", off)) {
        gui_start(a);
    }
    where = gui_cell(ctx);
    if (gui_button(ctx, "Stop", live && !a->stopping)) {
        gui_stop(a);
    }
    gui_hint(ctx, where, "Ends the emulator and keeps the phone's state.");
    gui_cell(ctx);
    if (gui_button(ctx, paused ? "Resume" : "Pause", (paused || running) && !a->stopping)) {
        gui_client_pause(&a->client, !paused);
        a->next_poll = 0;
    }
    where = gui_cell(ctx);
    if (a->process || off) {
        if (gui_button(ctx, "Force end", a->process != NULL) && sure_to_kill(a)) {
            gui_kill(a);
        }
        gui_hint(ctx, where, "For an emulator that no longer answers: ends it without keeping the phone's state.");
    } else {
        if (nk_button_label(ctx, "Disconnect")) {
            gui_client_close(&a->client);
            gui_say(a, 0, "Disconnected; the phone runs on");
        }
    }
    where = gui_cell(ctx);
    if (gui_button(ctx, "Connect", off)) {
        gui_attach(a);
    }
    gui_hint(ctx, where, "To an emulator that was started elsewhere with --monitor, on the monitor port of the Launch tab.");
    gui_cell(ctx);
    nk_label_colored(ctx, state, NK_TEXT_CENTERED, color);
    gui_cell(ctx);
    nk_label(ctx, speed, NK_TEXT_RIGHT);
    where = gui_cell(ctx);
    if (nk_button_label(ctx, a->opt.dark ? "Light" : "Dark")) {
        a->opt.dark = !a->opt.dark; /* main.c changes the colors before the next frame */
    }
    gui_hint(ctx, where, "Changes between the light and the dark theme.");
}

void gui_ui(GuiApp *a, int w, int h)
{
    static const char *const tabs[] = { "Launch", "Connections", "Memory", "Tasks", "Voltages", "Test points", "Faults", "Messages", "Modem", "Log" };
    struct nk_context *ctx = a->ctx;
    GuiCell cells[SDL_arraysize(tabs)];
    int i;
    if (nk_begin(ctx, "ngage-emu", nk_rect(0, 0, (float)w, (float)h), NK_WINDOW_NO_SCROLLBAR | NK_WINDOW_BACKGROUND)) {
        a->bottom = (float)h - 22.0f - ctx->style.window.spacing.y - ctx->style.window.padding.y;
        top_bar(a);
        for (i = 0; i < (int)SDL_arraysize(tabs); i++) {
            cells[i] = gui_fit(ctx, tabs[i]);
        }
        gui_flow(ctx, 28, cells, (int)SDL_arraysize(tabs));
        for (i = 0; i < (int)SDL_arraysize(tabs); i++) {
            struct nk_style_button style = ctx->style.button;
            if (a->tab == i) {
                style.normal = style.hover = style.active = nk_style_item_color(gui_color(GUI_MARKED));
                style.text_normal = style.text_hover = style.text_active = gui_color(GUI_TEXT);
            }
            gui_cell(ctx);
            if (nk_button_label_styled(ctx, &style, tabs[i])) {
                a->tab = i;
                a->next_poll = 0;
            }
        }
        switch (a->tab) {
        case GUI_TAB_LAUNCH:
            launch_tab(a);
            break;
        case GUI_TAB_CONN:
            gui_conn_tab(a);
            break;
        case GUI_TAB_MEMORY:
            gui_memory_tab(a);
            break;
        case GUI_TAB_TASKS:
            gui_tasks_tab(a);
            break;
        case GUI_TAB_VOLTAGES:
            voltages_tab(a);
            break;
        case GUI_TAB_POINTS:
            gui_points_tab(a);
            break;
        case GUI_TAB_FAULTS:
            gui_faults_tab(a);
            break;
        case GUI_TAB_MESSAGES:
            gui_messages_tab(a);
            break;
        case GUI_TAB_MODEM:
            gui_modem_tab(a);
            break;
        default:
            log_tab(a);
            break;
        }
        nk_layout_row_dynamic(ctx, 22, 1);
        nk_label_colored(ctx, a->message, NK_TEXT_LEFT, a->message_bad ? gui_color(GUI_BAD) : gui_color(GUI_MUTED));
    }
    nk_end(ctx);
}
