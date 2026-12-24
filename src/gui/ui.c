/* ngage-emu-gui: the window's contents, but for the memory tab
 * (memview.c). */
#include "app.h"
#include "readings.h"

#define ROW_H 26.0f

/* ---- helpers ---- */

void gui_hint(struct nk_context *ctx, struct nk_rect where, const char *text)
{
    const struct nk_user_font *f = ctx->style.font;
    const float most = 380.0f, line = f->height + 5.0f, at = ctx->input.mouse.pos.x;
    float w;
    int rows;
    if (!nk_window_is_hovered(ctx) || !nk_input_is_mouse_hovering_rect(&ctx->input, where)) {
        return;
    }
    w = f->width(f->userdata, f->height, text, (int)SDL_strlen(text));
    rows = w > most ? (int)(w * 1.15f / most) + 1 : 1;
    w = SDL_min(w, most) + 24.0f;
    /* Left of the mouse where it would leave the window. */
    if (nk_tooltip_begin_offset(ctx, w, at + w > nk_window_get_width(ctx) ? NK_TOP_RIGHT : NK_TOP_LEFT, nk_vec2(0, 16))) {
        nk_layout_row_dynamic(ctx, line * (float)rows, 1);
        if (rows > 1) {
            nk_label_wrap(ctx, text);
        } else {
            nk_label(ctx, text, NK_TEXT_LEFT);
        }
        nk_tooltip_end(ctx);
    }
}

/* A free cell: nk_spacing at the end of a row would add an empty one. */
static void blank(struct nk_context *ctx) { nk_label(ctx, "", NK_TEXT_LEFT); }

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

/* A label and what belongs to it; extra: buttons of this width at the end. */
static void row(struct nk_context *ctx, const char *label, const char *hint, int buttons, float width)
{
    struct nk_rect where;
    int i;
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 170);
    nk_layout_row_template_push_dynamic(ctx);
    for (i = 0; i < buttons; i++) {
        nk_layout_row_template_push_static(ctx, width);
    }
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, label, NK_TEXT_LEFT);
    if (hint) {
        gui_hint(ctx, where, hint);
    }
}

void gui_row(struct nk_context *ctx, const char *label, const char *hint) { row(ctx, label, hint, 0, 0.0f); }

static void edit(struct nk_context *ctx, char *field, size_t cap)
{
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, field, (int)cap, nk_filter_default);
}

static void text_row(struct nk_context *ctx, const char *label, char *field, size_t cap, const char *hint)
{
    row(ctx, label, hint, 0, 0.0f);
    edit(ctx, field, cap);
}

/* A path of GUI_PATH bytes. */
static void path_row(GuiApp *a, const char *label, char *field, int kind, const char *hint)
{
    row(a->ctx, label, hint, 1, 80.0f);
    edit(a->ctx, field, GUI_PATH);
    if (nk_button_label(a->ctx, "Browse")) {
        gui_browse(a, field, kind);
    }
}

static void check(struct nk_context *ctx, const char *label, int *on, const char *hint)
{
    struct nk_rect where = nk_widget_bounds(ctx);
    nk_bool v = *on != 0;
    nk_checkbox_label(ctx, label, &v);
    *on = v;
    gui_hint(ctx, where, hint);
}

static void choice_row(struct nk_context *ctx, const char *label, const char *const *items, int n, int *chosen,
                       const char *hint)
{
    row(ctx, label, hint, 0, 0.0f);
    *chosen = nk_combo(ctx, items, n, *chosen, 24, nk_vec2(nk_widget_width(ctx), 200));
}

/* A service that listens on a port. */
static void port_row(struct nk_context *ctx, const char *label, int *port, const char *hint)
{
    row(ctx, label, hint, 0, 0.0f);
    nk_property_int(ctx, "#Port", 1, port, 65535, 1, 1.0f);
}

/* nk_tree_push, whose __COUNTER__ is not C99. */
int gui_section(struct nk_context *ctx, const char *title, enum nk_collapse_states state)
{
    return nk_tree_push_hashed(ctx, NK_TREE_TAB, title, state, title, (int)SDL_strlen(title), 0);
}

/* ---- the tabs ---- */

static void launch_options(GuiApp *a)
{
    static const char *const screens[] = { "The phone, with its keys around the screen", "Only the phone's screen",
                                           "Only the phone's screen, filling the window" };
    static const char *const nets[] = { "As kept by ngage-emu network", "On, for this run", "Off, for this run" };
    static const char *const logs[] = { "Normal", "Messages and settings between the chips",
                                        "Every instruction (very slow)" };
    static const char *const gdbs[] = { "Off", "On", "On; the phone waits for the debugger",
                                        "On; the phone waits when the application starts" };
    struct nk_context *ctx = a->ctx;
    GuiOptions *o = &a->opt;

    if (gui_section(ctx, "Card and application", NK_MAXIMIZED)) {
        row(ctx, "Memory card", "A folder, a zip file or an AaruFormat image of a card. Empty: an empty card.", 2, 80.0f);
        edit(ctx, o->card, sizeof o->card);
        if (nk_button_label(ctx, "Folder")) {
            gui_browse(a, o->card, GUI_BROWSE_FOLDER);
        }
        if (nk_button_label(ctx, "File")) {
            gui_browse(a, o->card, GUI_BROWSE_OPEN);
        }
        path_row(a, "Application", o->app, GUI_BROWSE_OPEN,
                 "An .exe or .app to put on the emulated card and start with the phone.");
        path_row(a, "Recognizer", o->recognizer, GUI_BROWSE_OPEN,
                 "What starts the application at boot. Empty: ngagelink.mdl of the N-Gage SDK.");
        nk_layout_row_dynamic(ctx, ROW_H, 2);
        check(ctx, "Write changes back to the card folder", &o->writable,
              "Otherwise what the phone writes to its card is dropped when the run ends.");
        check(ctx, "Start fresh and keep nothing", &o->fresh,
              "Starts from the installed firmware, without the kept C: drive and settings.");
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Window", NK_MAXIMIZED)) {
        choice_row(ctx, "Show", screens, (int)SDL_arraysize(screens), &o->screen, NULL);
        row(ctx, "Size", "Times 640 x 480 pixels.", 0, 0.0f);
        nk_property_int(ctx, "#Times", 1, &o->scale, 8, 1, 0.05f);
        nk_layout_row_dynamic(ctx, ROW_H, 2);
        check(ctx, "Start fullscreen", &o->fullscreen, "F11 changes between fullscreen and window while it runs.");
        check(ctx, "No window, as fast as possible", &o->headless,
              "For automatic runs. The phone stops after 10 seconds of its own time unless \"Stop after\" says otherwise.");
        text_row(ctx, "Stop after", o->cycles, sizeof o->cycles, "CPU cycles, 104000000 to a second. Empty: no limit.");
        if (o->headless) {
            text_row(ctx, "Key presses", o->presses, sizeof o->presses,
                     "CPU cycle and key, such as: 4300000000 left softkey; 5000000000 menu");
        }
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Phone", NK_MINIMIZED)) {
        nk_layout_row_dynamic(ctx, ROW_H, 1);
        nk_label(ctx, "For the next run only. What is kept for every start is on the Connections tab", NK_TEXT_LEFT);
        text_row(ctx, "IMEI", o->imei, sizeof o->imei, "15 digits, for this run. Empty: the kept one, or a GSM modem's.");
        text_row(ctx, "Card id (CID)", o->cid, sizeof o->cid, "32 hex digits, for this run. Empty: the kept one.");
        text_row(ctx, "GSM modem", o->modem, sizeof o->modem, "auto, off or a serial port, for this run. Empty: as kept.");
        text_row(ctx, "Bluetooth", o->bluetooth, sizeof o->bluetooth,
                 "The host's controller for this run, as ngage-emu bluetooth takes it: off, module, usb, wsl and so on. Empty: as kept.");
        choice_row(ctx, "Network", nets, (int)SDL_arraysize(nets), &o->network,
                   "Does the phone's data connection reach this computer's network and the Internet?");
        nk_layout_row_dynamic(ctx, ROW_H, 1);
        check(ctx, "Run the audio DSP's own firmware", &o->adsp_firmware,
              "Instead of its stand-in. Needs the DSP firmware to be installed; slower.");
        nk_label(ctx, "Start with other voltages: set them on the Voltages tab. With hardware faults: on the Faults tab", NK_TEXT_LEFT);
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Debugging and logging", NK_MINIMIZED)) {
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
        nk_layout_row_dynamic(ctx, ROW_H, 2);
        check(ctx, "Serve the FBUS service port", &o->fbus, "The bytes on the phone's service line, on a local port.");
        check(ctx, "Log the memory card driver", &o->trace_mmcif, "What games ask the card driver, and its answers.");
        check(ctx, "Report where the time went", &o->profile, "In the log, when the run ends.");
        check(ctx, "Run on after bad memory accesses", &o->lenient,
              "Gives the phone an external abort instead of stopping the emulation.");
        check(ctx, "Run every idle pass", &o->no_idle_skip, "The run is the same, only slower. For checking the emulator.");
        blank(ctx);
        if (o->fbus) {
            port_row(ctx, "FBUS port", &o->fbus_port, NULL);
        }
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Files", NK_MINIMIZED)) {
        path_row(a, "Emulator", o->emulator, GUI_BROWSE_OPEN, "The ngage-emu program.");
        path_row(a, "Data folder", o->data_dir, GUI_BROWSE_FOLDER,
                 "Another folder with the firmware and the phone's state, for tests that must not change the usual one. Empty: the usual one.");
        path_row(a, "Record sound to", o->wav, GUI_BROWSE_SAVE, "A WAV file.");
        path_row(a, "Save the screen to", o->screenshot, GUI_BROWSE_SAVE, "A BMP file, written when the run ends.");
        nk_tree_pop(ctx);
    }
}

static void launch_tab(GuiApp *a, float height)
{
    static char shown[8192];
    struct nk_context *ctx = a->ctx;
    char err[256], **args;
    nk_layout_row_dynamic(ctx, SDL_max(height - ROW_H - ctx->style.window.spacing.y, 80.0f), 1);
    if (nk_group_begin(ctx, "options", NK_WINDOW_BORDER)) {
        launch_options(a);
        nk_group_end(ctx);
    }
    args = gui_args(&a->opt, a->opt.mon_port, err, (int)sizeof err);
    if (args) {
        gui_args_show(args, shown, sizeof shown);
        gui_args_free(args);
    } else {
        shown[0] = 0;
    }
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 130);
    nk_layout_row_template_push_static(ctx, 130);
    nk_layout_row_template_end(ctx);
    if (args) {
        nk_edit_string_zero_terminated(ctx, NK_EDIT_READ_ONLY | NK_EDIT_SELECTABLE | NK_EDIT_CLIPBOARD, shown,
                                       (int)sizeof shown, nk_filter_default);
    } else {
        nk_label_colored(ctx, err, NK_TEXT_LEFT, gui_color(GUI_BAD));
    }
    if (gui_button(ctx, "Copy command", args != NULL)) {
        SDL_SetClipboardText(shown);
    }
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
    ng_asic_sense_defaults(s);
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

static void chart(GuiApp *a, const NgSense *now)
{
    struct nk_context *ctx = a->ctx;
    int i, low = NG_ADC_MAX, high = 0;
    char s[96], t[32], u[32];
    const int ch = a->channel;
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
        SDL_snprintf(s, sizeof s, "%s, last minute: %s to %s", gui_reading(ch)->name,
                     gui_reading_text(ch, low, t, (int)sizeof t), gui_reading_text(ch, high, u, (int)sizeof u));
    } else {
        SDL_snprintf(s, sizeof s, "%s, last minute: raw %d to %d", gui_reading(ch)->name, low, high);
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
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 130);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 160);
    nk_layout_row_template_end(ctx);
    nk_label(ctx, "Battery voltage", NK_TEXT_LEFT);
    nk_slider_int(ctx, 3000, &mv, 4600, 10);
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
    nk_layout_row_dynamic(ctx, ROW_H, (int)SDL_arraysize(levels));
    for (i = 0; i < (int)SDL_arraysize(levels); i++) {
        struct nk_rect where = nk_widget_bounds(ctx);
        if (nk_button_label(ctx, levels[i].name)) {
            set_reading(a, ch, gui_reading_raw(ch, levels[i].mv));
            a->channel = ch;
        }
        gui_hint(ctx, where, levels[i].hint);
    }
}

static void reading_columns(struct nk_context *ctx)
{
    nk_layout_row_template_begin(ctx, 24);
    nk_layout_row_template_push_static(ctx, 150);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 130);
    nk_layout_row_template_push_static(ctx, 110);
    nk_layout_row_template_push_static(ctx, 80);
    nk_layout_row_template_end(ctx);
}

static void all_readings(GuiApp *a, const NgSense *now)
{
    struct nk_context *ctx = a->ctx;
    const int live = gui_live(a);
    int ch;
    reading_columns(ctx);
    nk_label(ctx, "Reading", NK_TEXT_LEFT);
    blank(ctx);
    nk_label(ctx, "Raw, 0-1023", NK_TEXT_CENTERED);
    nk_label(ctx, "The phone sees", NK_TEXT_RIGHT);
    nk_label(ctx, "Times read", NK_TEXT_RIGHT);
    for (ch = 0; ch < (int)NG_ADC_CHANNELS; ch++) {
        const int was = now->adc[ch];
        int raw = was;
        char s[32], id[16];
        nk_bool chosen = a->channel == ch;
        struct nk_rect where;
        reading_columns(ctx);
        where = nk_widget_bounds(ctx);
        if (nk_selectable_label(ctx, gui_reading(ch)->name, NK_TEXT_LEFT, &chosen)) {
            a->channel = ch;
        }
        gui_hint(ctx, where, gui_reading(ch)->note);
        if (ng_battery_channel((unsigned)ch) && gui_battery_on(a)) {
            nk_label(ctx, "set by the battery model", NK_TEXT_CENTERED);
            if (live) {
                nk_labelf(ctx, NK_TEXT_CENTERED, "%d", raw);
                nk_label(ctx, gui_reading_text(ch, raw, s, (int)sizeof s), NK_TEXT_RIGHT);
                nk_labelf(ctx, NK_TEXT_RIGHT, "%u", (unsigned)now->adc_reads[ch]);
            } else {
                blank(ctx);
                blank(ctx);
                blank(ctx);
            }
            continue;
        }
        nk_slider_int(ctx, 0, &raw, (int)NG_ADC_MAX, 1);
        SDL_snprintf(id, sizeof id, "#%d:", ch);
        nk_property_int(ctx, id, 0, &raw, (int)NG_ADC_MAX, 1, 1.0f);
        if (raw != was) {
            set_reading(a, ch, raw);
            a->channel = ch;
        }
        nk_label(ctx, gui_reading_text(ch, raw, s, (int)sizeof s), NK_TEXT_RIGHT);
        if (live) {
            nk_labelf(ctx, NK_TEXT_RIGHT, "%u", (unsigned)now->adc_reads[ch]);
        } else {
            nk_label(ctx, a->opt.adc[ch] >= 0 ? "changed" : "", NK_TEXT_RIGHT);
        }
    }
}

static void current_sensor(GuiApp *a, const NgSense *now)
{
    struct nk_context *ctx = a->ctx;
    const int was = gui_current_ma(now->zocus_ref, now->zocus_sample);
    int ma = was, ref = now->zocus_ref, sample = now->zocus_sample;
    struct nk_rect where;
    reading_columns(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, "Battery current", NK_TEXT_LEFT);
    gui_hint(ctx, where, "The current sensor (Zocus). The firmware does not read it while it starts.");
    if (gui_battery_on(a)) {
        nk_label(ctx, "set by the battery model", NK_TEXT_CENTERED);
        nk_labelf(ctx, NK_TEXT_CENTERED, "%d mA", ma);
    } else {
        nk_slider_int(ctx, -1100, &ma, 1100, 10);
        nk_property_int(ctx, "#mA", -1100, &ma, 1100, 10, 3.0f);
    }
    if (ma != was) {
        gui_client_set_zocus(&a->client, ref, gui_current_sample(ref, ma));
    }
    nk_labelf(ctx, NK_TEXT_RIGHT, "%d of %d", sample, ref);
    nk_labelf(ctx, NK_TEXT_RIGHT, "%u", (unsigned)now->zocus_reads);
}

static void voltages_tab(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    const int live = gui_live(a);
    NgSense now;
    int i;
    readings_now(a, &now);
    nk_layout_row_dynamic(ctx, height, 1);
    if (!nk_group_begin(ctx, "voltages", 0)) {
        return;
    }
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 150);
    nk_layout_row_template_push_static(ctx, 150);
    nk_layout_row_template_end(ctx);
    nk_label(ctx, live ? "The running phone: changes take effect at once" : "No phone is running: the next one starts with these readings",
             NK_TEXT_LEFT);
    if (gui_button(ctx, "Keep for next start", live)) {
        SDL_zero(now);
        ng_asic_sense_defaults(&now);
        for (i = 0; i < (int)NG_ADC_CHANNELS; i++) {
            a->opt.adc[i] = a->client.sense.adc[i] == now.adc[i] ? -1 : a->client.sense.adc[i];
        }
        gui_battery_keep(a);
        for (i = 0; a->opt.battery && i < (int)NG_ADC_CHANNELS; i++) {
            if (ng_battery_channel((unsigned)i)) {
                a->opt.adc[i] = -1;
            }
        }
        gui_say(a, 0, "The next start uses these readings");
        readings_now(a, &now);
    }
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
    gui_battery_view(a);
    if (!gui_battery_on(a)) {
        battery(a, &now);
    }
    if (live) {
        chart(a, &now);
    }
    all_readings(a, &now);
    if (live) {
        current_sensor(a, &now);
    }
    nk_group_end(ctx);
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
    nk_layout_row_dynamic(ctx, height, 1);
    nk_style_push_vec2(ctx, &ctx->style.window.spacing, nk_vec2(4, 0));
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

static void log_tab(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_end(ctx);
    check(ctx, "Follow the newest line", &a->log_follow, "Turn this off to read further up while the phone runs.");
    if (gui_button(ctx, "Copy all", a->log.n > 0)) {
        gui_log_copy(&a->log);
    }
    if (gui_button(ctx, "Clear", a->log.n > 0)) {
        gui_log_clear(&a->log);
    }
    gui_log_view(a, "log", &a->log, &a->log_shown, a->log_follow, log_color, height - ROW_H - ctx->style.window.spacing.y);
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
    struct nk_color color;
    struct nk_rect where;
    const char *state = state_text(a, &color);
    nk_layout_row_template_begin(ctx, 32);
    nk_layout_row_template_push_static(ctx, 90);
    nk_layout_row_template_push_static(ctx, 90);
    nk_layout_row_template_push_static(ctx, 90);
    nk_layout_row_template_push_static(ctx, 90);
    nk_layout_row_template_push_static(ctx, 90);
    nk_layout_row_template_push_static(ctx, 150);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 70);
    nk_layout_row_template_end(ctx);
    if (gui_button(ctx, "Start", off)) {
        gui_start(a);
    }
    where = nk_widget_bounds(ctx);
    if (gui_button(ctx, "Stop", live && !a->stopping)) {
        gui_stop(a);
    }
    gui_hint(ctx, where, "Ends the emulator and keeps the phone's state.");
    if (gui_button(ctx, paused ? "Resume" : "Pause", (paused || running) && !a->stopping)) {
        gui_client_pause(&a->client, !paused);
        a->next_poll = 0;
    }
    where = nk_widget_bounds(ctx);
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
    where = nk_widget_bounds(ctx);
    if (gui_button(ctx, "Connect", off)) {
        gui_attach(a);
    }
    gui_hint(ctx, where, "To an emulator that was started elsewhere with --monitor, on the monitor port of the Launch tab.");
    nk_label_colored(ctx, state, NK_TEXT_CENTERED, color);
    if (running && a->speed_percent >= 0.0) {
        nk_labelf(ctx, NK_TEXT_RIGHT, "%d%% speed   %d MHz   port %d", (int)(a->speed_percent + 0.5),
                  (int)(a->speed_mhz + 0.5), a->port);
    } else if (live) {
        nk_labelf(ctx, NK_TEXT_RIGHT, "port %d", a->port);
    } else {
        blank(ctx);
    }
    where = nk_widget_bounds(ctx);
    if (nk_button_label(ctx, a->opt.dark ? "Light" : "Dark")) {
        a->opt.dark = !a->opt.dark; /* main.c changes the colors before the next frame */
    }
    gui_hint(ctx, where, "Changes between the light and the dark theme.");
}

void gui_ui(GuiApp *a, int w, int h)
{
    static const char *const tabs[] = { "Launch", "Connections", "Memory", "Voltages", "Test points", "Faults", "Messages", "Modem", "Log" };
    struct nk_context *ctx = a->ctx;
    float height;
    int i;
    if (nk_begin(ctx, "ngage-emu", nk_rect(0, 0, (float)w, (float)h), NK_WINDOW_NO_SCROLLBAR | NK_WINDOW_BACKGROUND)) {
        const float gap = ctx->style.window.spacing.y;
        top_bar(a);
        nk_layout_row_dynamic(ctx, 28, (int)SDL_arraysize(tabs));
        for (i = 0; i < (int)SDL_arraysize(tabs); i++) {
            struct nk_style_button style = ctx->style.button;
            if (a->tab == i) {
                style.normal = style.hover = style.active = nk_style_item_color(gui_color(GUI_MARKED));
                style.text_normal = style.text_hover = style.text_active = gui_color(GUI_TEXT);
            }
            if (nk_button_label_styled(ctx, &style, tabs[i])) {
                a->tab = i;
                a->next_poll = 0;
            }
        }
        height = (float)h - 32.0f - 28.0f - 22.0f - 4.0f * gap - 2.0f * ctx->style.window.padding.y;
        switch (a->tab) {
        case GUI_TAB_LAUNCH:
            launch_tab(a, height);
            break;
        case GUI_TAB_CONN:
            gui_conn_tab(a, height);
            break;
        case GUI_TAB_MEMORY:
            gui_memory_tab(a, height);
            break;
        case GUI_TAB_VOLTAGES:
            voltages_tab(a, height);
            break;
        case GUI_TAB_POINTS:
            gui_points_tab(a, height);
            break;
        case GUI_TAB_FAULTS:
            gui_faults_tab(a, height);
            break;
        case GUI_TAB_MESSAGES:
            gui_messages_tab(a, height);
            break;
        case GUI_TAB_MODEM:
            gui_modem_tab(a, height);
            break;
        default:
            log_tab(a, height);
            break;
        }
        nk_layout_row_dynamic(ctx, 22, 1);
        nk_label_colored(ctx, a->message, NK_TEXT_LEFT, a->message_bad ? gui_color(GUI_BAD) : gui_color(GUI_MUTED));
    }
    nk_end(ctx);
}
