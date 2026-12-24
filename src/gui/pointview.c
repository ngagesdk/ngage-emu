/* ngage-emu-gui: the test points tab, the service manual's test points and
 * what the emulator knows of them (testpoint.h). */
#include "app.h"
#include "readings.h"
#include "testpoint.h"

#define ROW_H 24.0f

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
        SDL_strlcpy(out, ng_testpoint_dsp(i) ? "only with the audio DSP's own firmware (Launch tab)" : "not known", cap);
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

static void columns(struct nk_context *ctx)
{
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 44);
    nk_layout_row_template_push_static(ctx, 260);
    nk_layout_row_template_push_static(ctx, 270);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_end(ctx);
}

static void point(GuiApp *a, int i)
{
    struct nk_context *ctx = a->ctx;
    const NgTestPoint *t = ng_testpoint(i);
    struct nk_rect where;
    char state[160];
    struct nk_color color = state_text(a, i, state, sizeof state);
    columns(ctx);
    where = nk_widget_bounds(ctx);
    nk_labelf(ctx, NK_TEXT_LEFT, "J%03u", t->j);
    gui_hint(ctx, where, t->wiring);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, t->signal, NK_TEXT_LEFT);
    gui_hint(ctx, where, t->wiring);
    nk_label_colored(ctx, t->expect, NK_TEXT_LEFT, gui_color(GUI_MUTED));
    nk_label_colored(ctx, state, NK_TEXT_LEFT, color);
}

void gui_points_tab(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    int i = 0;
    nk_layout_row_template_begin(ctx, 26);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_end(ctx);
    nk_label(ctx, "Levels and traffic are the emulator's. Voltages are the supplies' nominal ones, not measured.", NK_TEXT_LEFT);
    if (gui_button(ctx, "Copy all", 1)) {
        copy_all(a);
    }
    nk_layout_row_dynamic(ctx, height - 26.0f - ctx->style.window.spacing.y, 1);
    if (!nk_group_begin(ctx, "points", NK_WINDOW_BORDER)) {
        return;
    }
    columns(ctx);
    nk_label(ctx, "Point", NK_TEXT_LEFT);
    nk_label(ctx, "Signal", NK_TEXT_LEFT);
    nk_label(ctx, "Expected on a phone that works", NK_TEXT_LEFT);
    nk_label(ctx, "Now", NK_TEXT_LEFT);
    while (i < NG_TESTPOINTS) {
        const char *group = ng_testpoint(i)->group;
        int open = gui_section(ctx, group, NK_MAXIMIZED);
        for (; i < NG_TESTPOINTS && !SDL_strcmp(ng_testpoint(i)->group, group); i++) {
            if (open) {
                point(a, i);
            }
        }
        if (open) {
            nk_tree_pop(ctx);
        }
    }
    nk_group_end(ctx);
}
