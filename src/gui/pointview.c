/* ngage-emu-gui: the test points tab, the service manual's test points and
 * what the emulator knows of them (testpoint.h). */
#include "app.h"
#include "readings.h"
#include "testpoint.h"

/* The number with a comma after every third digit. */
static void grouped(Uint64 v, char *out, size_t cap)
{
    char s[24];
    int n = SDL_snprintf(s, sizeof s, "%" SDL_PRIu64, v), i;
    size_t k = 0;
    for (i = 0; i < n && k + 2 < cap; i++) {
        if (i && (n - i) % 3 == 0) {
            out[k++] = ',';
        }
        out[k++] = s[i];
    }
    out[k] = 0;
}

/* The state in words, and its color. */
static struct nk_color state_text(const GuiApp *a, int i, char *out, size_t cap)
{
    const NgTestPoint *t = ng_testpoint(i);
    const GuiPoint *p = &a->client.point[i];
    char total[32], rate[32], volts[32];
    if (t->kind == NG_TP_NONE) {
        SDL_snprintf(out, cap, "not available: %s", t->high);
        return gui_color(GUI_MUTED);
    }
    if (!gui_live(a) || !a->client.have_points) {
        SDL_strlcpy(out, "", cap);
        return gui_color(GUI_MUTED);
    }
    if (!p->known) {
        SDL_strlcpy(out, ng_testpoint_dsp(i) ? "needs the audio DSP's own firmware" : "not known", cap);
        return gui_color(GUI_MUTED);
    }
    switch (t->kind) {
    case NG_TP_LEVEL:
        SDL_strlcpy(out, p->value ? t->high ? t->high : "high (1.8 V)" : t->low ? t->low
                                                                                : "low",
                    cap);
        return gui_color(p->value ? GUI_GOOD : GUI_TEXT);
    case NG_TP_ADC:
        SDL_snprintf(out, cap, "%s, as the phone reads it",
                     gui_reading_text((int)NG_ADC_VBAT, (int)p->value, volts, (int)sizeof volts));
        return gui_color(GUI_GOOD);
    case NG_TP_HZ:
        grouped(p->value, total, sizeof total);
        if (p->value) {
            SDL_snprintf(out, cap, "runs at %s Hz", total);
        } else {
            SDL_strlcpy(out, "stands still", cap);
        }
        return gui_color(p->value ? GUI_GOOD : GUI_TEXT);
    default:
        grouped(p->value, total, sizeof total);
        if (p->rate > 0.0) {
            grouped((Uint64)(p->rate + 0.999), rate, sizeof rate);
            SDL_snprintf(out, cap, "busy, %s a second; %s %s", rate, total, t->high);
        } else {
            SDL_snprintf(out, cap, "quiet; %s %s", total, t->high);
        }
        return gui_color(p->rate > 0.0 ? GUI_GOOD : GUI_TEXT);
    }
}

static void copy_all(const GuiApp *a)
{
    char *all = NULL, state[160];
    int i;
    for (i = 0; i < NG_TESTPOINTS; i++) {
        const NgTestPoint *t = ng_testpoint(i);
        char *more = NULL;
        state_text(a, i, state, sizeof state);
        if (SDL_asprintf(&more, "%sJ%03u\t%s\t%s\t%s\t%s\t%s\n", all ? all : "", t->j, t->group, t->signal, t->wiring, t->expect, state) < 0) {
            SDL_free(all);
            return;
        }
        SDL_free(all);
        all = more;
    }
    SDL_SetClipboardText(all);
    SDL_free(all);
}

static void point(GuiApp *a, int i)
{
    static const GuiCell cells[] = { { 42, 0 }, { 230, 250 }, { 230, 250 }, { 170, GUI_GROW } };
    struct nk_context *ctx = a->ctx;
    const NgTestPoint *t = ng_testpoint(i);
    struct nk_rect where;
    char state[160];
    struct nk_color color = state_text(a, i, state, sizeof state);
    gui_flow_labelled(ctx, 22, cells, (int)SDL_arraysize(cells));
    where = gui_cell(ctx);
    nk_labelf(ctx, NK_TEXT_LEFT, "J%03u", t->j);
    gui_hint(ctx, where, t->wiring);
    where = gui_cell(ctx);
    nk_label(ctx, t->signal, NK_TEXT_LEFT);
    gui_hint(ctx, where, t->wiring);
    gui_cell(ctx);
    nk_label_colored(ctx, t->expect, NK_TEXT_LEFT, gui_color(GUI_MUTED));
    where = gui_cell(ctx);
    nk_label_colored(ctx, state, NK_TEXT_LEFT, color);
    if (gui_text_w(ctx, state) > where.w) {
        gui_hint(ctx, where, state);
    }
}

/* The points of one group, from the first on. */
static void group(GuiApp *a, int first)
{
    const char *name = ng_testpoint(first)->group;
    int i;
    for (i = first; i < NG_TESTPOINTS && !SDL_strcmp(ng_testpoint(i)->group, name); i++) {
        point(a, i);
    }
}

void gui_points_tab(GuiApp *a)
{
    static const char note[] = "Each signal, what a phone that works shows, and what it is now";
    static GuiCard cards[GUI_PANELS];
    static int n;
    struct nk_context *ctx = a->ctx;
    GuiCell cells[2];
    struct nk_rect where;
    int i;
    for (i = 0; !n || (i && i < NG_TESTPOINTS); i++) {
        const char *name = ng_testpoint(i)->group;
        if (!n || SDL_strcmp(cards[n - 1].title, name) != 0) {
            SDL_assert(n < GUI_PANELS);
            cards[n].title = name;
            cards[n].state = NK_MAXIMIZED;
            cards[n].weight = 30.0f;
            cards[n].draw = group;
            cards[n++].arg = i;
        }
        cards[n - 1].weight += 26.0f;
    }
    cells[0] = gui_fit(ctx, note);
    cells[1] = gui_fit(ctx, "Copy all");
    gui_flow(ctx, GUI_ROW_H, cells, 2);
    where = gui_cell(ctx);
    nk_label(ctx, note, NK_TEXT_LEFT);
    gui_hint(ctx, where,
             "Levels and traffic are the emulator's. Voltages are the supplies' nominal ones, not measured. The audio DSP's points "
             "need its own firmware: Launch, Phone.");
    gui_cell(ctx);
    if (gui_button(ctx, "Copy all", 1)) {
        copy_all(a);
    }
    gui_cards(a, "points", cards, n, 710, 0);
}
