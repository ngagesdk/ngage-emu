/* ngage-emu-gui: the faults tab. It puts together what fault.h takes, for
 * the running phone or, when there is none, for the next start. */
#include "app.h"
#include "fault.h"

#include <stdarg.h>

static const char *const levels[] = { "low (0)", "high (1)" };

/* ---- the faults of the next start, "FAULT; FAULT" ---- */

/* Copies the i-th into out; 0 when there are not so many. */
static int start_fault(const char *list, int i, char *out, size_t cap)
{
    const char *end;
    size_t n;
    while (i-- > 0) {
        list = SDL_strchr(list, ';');
        if (!list) {
            return 0;
        }
        list++;
    }
    list += *list == ' ';
    end = SDL_strchr(list, ';');
    n = end ? (size_t)(end - list) : SDL_strlen(list);
    SDL_strlcpy(out, list, SDL_min(cap, n + 1));
    return n > 0;
}

static void add_start_fault(GuiApp *a, const char *spec)
{
    char *list = a->opt.faults;
    if (SDL_strlen(list) + SDL_strlen(spec) + 3 > sizeof a->opt.faults) {
        gui_say(a, 1, "Too many faults");
        return;
    }
    if (list[0]) {
        SDL_strlcat(list, "; ", sizeof a->opt.faults);
    }
    SDL_strlcat(list, spec, sizeof a->opt.faults);
    gui_say(a, 0, "The next start has this fault: %s", spec);
}

static void remove_start_fault(GuiApp *a, int gone)
{
    char kept[GUI_PATH] = "", one[128];
    int i;
    for (i = 0; start_fault(a->opt.faults, i, one, sizeof one); i++) {
        if (i != gone) {
            if (kept[0]) {
                SDL_strlcat(kept, "; ", sizeof kept);
            }
            SDL_strlcat(kept, one, sizeof kept);
        }
    }
    SDL_strlcpy(a->opt.faults, kept, sizeof a->opt.faults);
}

/* ---- injecting ---- */

static void inject(GuiApp *a, SDL_PRINTF_FORMAT_STRING const char *fmt, ...) SDL_PRINTF_VARARG_FUNC(2);
static void inject(GuiApp *a, const char *fmt, ...)
{
    char what[128], spec[192], err[128];
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    if (a->faults.at[0]) {
        SDL_snprintf(spec, sizeof spec, "at %s %s", a->faults.at, what);
    } else {
        SDL_strlcpy(spec, what, sizeof spec);
    }
    if (!ng_fault_check(spec, err, (int)sizeof err)) {
        gui_say(a, 1, "%s", err);
    } else if (!gui_live(a)) {
        add_start_fault(a, spec);
    } else if (gui_client_fault(&a->client, spec)) {
        gui_say(a, 0, "Injected: %s", spec);
    }
}

/* A row of fields with "Inject" at its end. */
static void fields(struct nk_context *ctx, const char *label, const char *hint, const GuiCell *cells, int n)
{
    GuiCell all[GUI_CELLS];
    SDL_memcpy(all, cells, (size_t)n * sizeof *cells);
    all[n].min = 70;
    all[n].max = 0;
    gui_fields(ctx, label, hint, all, n + 1);
}

static void field(struct nk_context *ctx, char *text, size_t cap, const char *hint)
{
    struct nk_rect where = gui_cell(ctx);
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, text, (int)cap, nk_filter_default);
    gui_hint(ctx, where, hint);
}

static void choice(struct nk_context *ctx, const char *const *items, int n, int *chosen)
{
    gui_cell(ctx);
    *chosen = nk_combo(ctx, items, n, *chosen, 24, nk_vec2(nk_widget_width(ctx), 220));
}

static void number(struct nk_context *ctx, const char *name, int *v, int low, int high, int step, float drag)
{
    gui_cell(ctx);
    nk_property_int(ctx, name, low, v, high, step, drag);
}

static int go(struct nk_context *ctx)
{
    gui_cell(ctx);
    return nk_button_label(ctx, "Inject");
}

/* ---- the groups ---- */

static void serial_bus(GuiApp *a, int arg)
{
    static const char *const chips[] = { "Power chip (UEM)", "Current sensor (Zocus)", "Bluetooth module", "Every chip" };
    static const char *const names[] = { "uem", "zocus", "bt", "all" };
    static const GuiCell chip[] = { { 170, 260 }, { 80, 110 } };
    struct nk_context *ctx = a->ctx;
    GuiFaults *f = &a->faults;
    (void)arg;
    fields(ctx, "Data line held",
           "The line between the processor and these chips, shorted to ground or to the supply while the chip is addressed: "
           "reads give all zeros or all ones, writes are lost.",
           chip, 2);
    choice(ctx, chips, (int)SDL_arraysize(chips), &f->chip);
    choice(ctx, levels, 2, &f->level);
    if (go(ctx)) {
        inject(a, "cbus %s %s", names[f->chip], f->level ? "high" : "low");
    }
}

static void processor(GuiApp *a, int arg)
{
    static const char *const whats[] = { "skip it", "its load loses a bit", "it loses a bit" };
    static const char *const names[] = { "skip", "load", "code" };
    static const GuiCell rate[] = { { 80, 110 }, { 148, 200 } };
    static const GuiCell glitch[] = { { 90, 120 }, { 100, 140 }, { 150, 180 }, { 80, 110 } };
    struct nk_context *ctx = a->ctx;
    GuiFaults *f = &a->faults;
    (void)arg;
    fields(ctx, "Too little voltage",
           "Loads from memory lose one bit now and then: it reads 0 instead of 1. Measured on ARM926EJ-S chips, a relative of this "
           "processor, with about 1864 in a million. How a voltage on an N-Gage maps to a rate is not known.",
           rate, 2);
    number(ctx, "#Bit", &f->load_bit, 0, 31, 1, 0.2f);
    number(ctx, "#In a million", &f->load_rate, 0, 1000000, 10, 5.0f);
    if (go(ctx)) {
        inject(a, "load %d %d", f->load_bit, f->load_rate);
    }
    fields(ctx, "Glitch at an instruction",
           "Once, when the instruction at this virtual address runs for the given time from now. That a pulse on the supply does "
           "this is known of other processors, not measured on this one.",
           glitch, f->glitch ? 4 : 3);
    field(ctx, f->pc, sizeof f->pc, "Virtual address, hexadecimal");
    number(ctx, "#Time", &f->count, 1, 1000000000, 1, 1.0f);
    choice(ctx, whats, (int)SDL_arraysize(whats), &f->glitch);
    if (f->glitch) {
        number(ctx, "#Bit", &f->glitch_bit, 0, 31, 1, 0.2f);
    }
    if (go(ctx)) {
        if (f->glitch) {
            inject(a, "glitch %s %d %s %d", f->pc, f->count, names[f->glitch], f->glitch_bit);
        } else {
            inject(a, "glitch %s %d skip", f->pc, f->count);
        }
    }
}

static void memories(GuiApp *a, int arg)
{
    static const char *const chips[] = { "Chip 0", "Chip 1", "Chip 2" };
    static const char *const sectors[] = { "no longer programs or erases", "is write-protected" };
    static const char *const cells[] = { "always reads 0", "always reads 1", "turns over once" };
    static const GuiCell sector[] = { { 80, 90 }, { 80, 120 }, { 210, 240 } };
    static const GuiCell bit[] = { { 80, 90 }, { 80, 120 }, { 80, 100 }, { 130, 160 } };
    static const GuiCell ram[] = { { 90, 120 }, { 80, 100 }, { 130, 160 } };
    struct nk_context *ctx = a->ctx;
    GuiFaults *f = &a->faults;
    (void)arg;
    fields(ctx, "Flash sector",
           "As the chip's data sheet has it: a worn sector reports a timeout (DQ5) until it is reset, a protected one goes back to "
           "reading at once, unchanged.",
           sector, 3);
    choice(ctx, chips, (int)SDL_arraysize(chips), &f->flash);
    field(ctx, f->sector, sizeof f->sector, "An offset in the sector, hexadecimal, below 800000");
    choice(ctx, sectors, (int)SDL_arraysize(sectors), &f->sector_how);
    if (go(ctx)) {
        inject(a, "flash %d %s %s", f->flash, f->sector_how ? "lock" : "fail", f->sector);
    }
    fields(ctx, "Flash bit", "One cell of the chip that always reads the same, whatever is written.", bit, 4);
    choice(ctx, chips, (int)SDL_arraysize(chips), &f->flash);
    field(ctx, f->word, sizeof f->word, "The 16-bit word's offset, hexadecimal, below 800000");
    number(ctx, "#Bit", &f->flash_bit, 0, 15, 1, 0.2f);
    choice(ctx, cells, 2, &f->flash_value);
    if (go(ctx)) {
        inject(a, "flash %d stuck %s %d %d", f->flash, f->word, f->flash_bit, f->flash_value);
    }
    fields(ctx, "RAM bit", "One cell of the 16 MB of RAM.", ram, 3);
    field(ctx, f->ram, sizeof f->ram, "Physical address, hexadecimal, A000000 to AFFFFFF");
    number(ctx, "#Bit", &f->ram_bit, 0, 7, 1, 0.2f);
    choice(ctx, cells, 3, &f->ram_how);
    if (go(ctx)) {
        if (f->ram_how == 2) {
            inject(a, "ram flip %s %d", f->ram, f->ram_bit);
        } else {
            inject(a, "ram stuck %s %d %d", f->ram, f->ram_bit, f->ram_how);
        }
    }
}

static void contacts(GuiApp *a, int arg)
{
    static const char *const cards[] = { "SIM card", "Memory card" };
    static const char *const hows[] = { "always pressed", "no longer works" };
    const char *keys[NG_KEY_COUNT];
    static const GuiCell one[] = { { 130, 200 } }, key[] = { { 100, 160 }, { 126, 160 } };
    struct nk_context *ctx = a->ctx;
    GuiFaults *f = &a->faults;
    int i;
    (void)arg;
    for (i = 0; i < NG_KEY_COUNT; i++) {
        keys[i] = ng_fault_key_name(i);
    }
    fields(ctx, "Without contact", "It does not answer. A SIM card stays silent until the phone resets it again.", one, 1);
    choice(ctx, cards, 2, &f->card);
    if (go(ctx)) {
        inject(a, "%s open", f->card ? "card" : "sim");
    }
    fields(ctx, "Key", "The key's contact is always closed, or never closes.", key, 2);
    choice(ctx, keys, NG_KEY_COUNT, &f->key);
    choice(ctx, hows, 2, &f->key_how);
    if (go(ctx)) {
        inject(a, "key %s %s", ng_fault_key_name(f->key), f->key_how ? "dead" : "stuck");
    }
}

/* What is wrong now, each with a way to mend it. */
static void list(GuiApp *a)
{
    struct nk_context *ctx = a->ctx;
    const GuiClient *c = &a->client;
    const int live = gui_live(a);
    static const GuiCell cells[] = { { 100, GUI_GROW }, { 80, 0 } };
    char one[128];
    int i;
    for (i = 0; live ? i < c->fault_n : start_fault(a->opt.faults, i, one, sizeof one); i++) {
        gui_flow(ctx, GUI_ROW_H, cells, 2);
        gui_cell(ctx);
        nk_label_colored(ctx, live ? c->fault[i] : one, NK_TEXT_LEFT, gui_color(GUI_WARNING));
        gui_cell(ctx);
        if (nk_button_label(ctx, "Remove")) {
            if (live) {
                SDL_snprintf(one, sizeof one, "remove %d", i);
                gui_client_fault(&a->client, one);
            } else {
                remove_start_fault(a, i);
            }
        }
    }
    if (!i) {
        nk_layout_row_dynamic(ctx, GUI_ROW_H, 1);
        nk_label(ctx, "No faults", NK_TEXT_LEFT);
    }
    if (live && c->lost_bits) {
        nk_layout_row_dynamic(ctx, GUI_ROW_H, 1);
        nk_labelf(ctx, NK_TEXT_LEFT, "The processor has lost %llu bits", (unsigned long long)c->lost_bits);
    }
}

static void in_force(GuiApp *a, int arg)
{
    struct nk_context *ctx = a->ctx;
    struct nk_rect where;
    nk_bool keep = a->opt.keep_damage != 0;
    (void)arg;
    list(a);
    gui_row_short(ctx, "Begin at cycle", "For the faults injected from now on, in CPU cycles. Empty: at once.");
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, a->faults.at, (int)sizeof a->faults.at, nk_filter_decimal);
    nk_layout_row_dynamic(ctx, GUI_ROW_H, 1);
    where = nk_widget_bounds(ctx);
    nk_checkbox_label(ctx, "Keep what a run with faults writes", &keep);
    a->opt.keep_damage = keep;
    gui_hint(ctx, where, "From the next start on. Otherwise the phone's kept state and the card stay as they were before such a run.");
}

void gui_faults_tab(GuiApp *a)
{
    static const GuiCard cards[] = {
        { "Faults in force", NK_MAXIMIZED, 130, in_force, 0 },
        { "Processor", NK_MAXIMIZED, 160, processor, 0 },
        { "Flash and RAM", NK_MAXIMIZED, 220, memories, 0 },
        { "Serial bus between the chips", NK_MAXIMIZED, 90, serial_bus, 0 },
        { "Cards and keys", NK_MAXIMIZED, 120, contacts, 0 },
    };
    struct nk_context *ctx = a->ctx;
    const int live = gui_live(a);
    const char *note = live ? "The running phone: faults take effect at once" : "No phone is running: the next one starts with these faults";
    struct nk_rect where;
    GuiCell cells[4];
    cells[0] = gui_fit(ctx, note);
    cells[1] = gui_fit(ctx, "Cut the power");
    cells[2] = gui_fit(ctx, "Power off and on");
    cells[3] = gui_fit(ctx, "Clear all");
    gui_flow(ctx, GUI_ROW_H, cells, 4);
    gui_cell(ctx);
    nk_label(ctx, note, NK_TEXT_LEFT);
    where = gui_cell(ctx);
    if (gui_button(ctx, "Cut the power", live)) {
        inject(a, "power cut");
    }
    gui_hint(ctx, where, "The battery goes away. A write to the flash that is under way is left half done.");
    where = gui_cell(ctx);
    if (gui_button(ctx, "Power off and on", live)) {
        inject(a, "power cycle");
    }
    gui_hint(ctx, where, "The battery goes away and comes back: a cold start. The other faults stay, so this shows them from the start.");
    gui_cell(ctx);
    if (gui_button(ctx, "Clear all", live ? a->client.fault_n > 0 : a->opt.faults[0] != 0)) {
        if (live) {
            gui_client_fault(&a->client, "clear");
        } else {
            a->opt.faults[0] = 0;
        }
    }
    gui_cards(a, "faults", cards, (int)SDL_arraysize(cards), 460, 0);
}
