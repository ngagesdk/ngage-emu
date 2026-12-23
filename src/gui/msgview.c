/* ngage-emu-gui: the messages tab, what the phone's operating system and
 * its radio side say to each other. */
#include "app.h"
#include "msgname.h"

#define ROW_H 26.0f

static int from_phone(const NgPnMsg *m) { return m->way == NG_PN_FROM_PHONE; }

/* "12 34 ..."; how many characters. */
static int hex_text(const NgPnMsg *m, char *out, size_t cap)
{
    static const char digit[] = "0123456789ABCDEF";
    int i, k = 0;
    for (i = 0; i < m->n && (size_t)k + 4 < cap; i++) {
        out[k++] = digit[m->data[i] >> 4];
        out[k++] = digit[m->data[i] & 15];
        out[k++] = ' ';
    }
    k -= k > 0;
    out[k] = 0;
    return k;
}

static int msg_text(const NgPnMsg *m, char *out, size_t cap)
{
    static const char *const ways[] = { "phone > radio", "radio > phone", "put in > phone" };
    char name[128], hex[3 * NG_PN_BYTES + 4];
    gui_msg_name(m->data, m->n, from_phone(m), name, sizeof name);
    hex_text(m, hex, sizeof hex);
    return SDL_snprintf(out, cap, "%6u.%03u  %-14s  %-44s  %s", (unsigned)(m->ticks / 32768u),
                        (unsigned)(m->ticks % 32768u * 1000u / 32768u), ways[m->way % 3], name, hex);
}

/* Which messages are shown: worked out again when something changes. */
static void pick(GuiApp *a)
{
    GuiMsgView *v = &a->msg_view;
    const GuiMsgs *l = &a->msgs;
    char text[NG_PN_BYTES * 3 + 256];
    int i;
    if (v->picked && v->serial == l->serial && v->picked_all == a->msgs.routine && !SDL_strcmp(v->picked_filter, v->filter)) {
        return;
    }
    v->n = 0;
    for (i = 0; i < l->n; i++) {
        const NgPnMsg *m = gui_msgs_get(l, i);
        if (!l->routine && gui_msg_routine(m->data, m->n, from_phone(m))) {
            continue;
        }
        if (v->filter[0]) {
            msg_text(m, text, sizeof text);
            if (!SDL_strcasestr(text, v->filter)) {
                continue;
            }
        }
        v->index[v->n++] = i;
    }
    v->picked = 1;
    v->picked_all = l->routine;
    v->serial = l->serial;
    SDL_strlcpy(v->picked_filter, v->filter, sizeof v->picked_filter);
    v->scroll = v->follow;
}

static void copy_shown(GuiApp *a)
{
    const GuiMsgView *v = &a->msg_view;
    char text[NG_PN_BYTES * 3 + 256];
    SDL_IOStream *io = SDL_IOFromDynamicMem();
    int i;
    for (i = 0; io && i < v->n; i++) {
        int n = msg_text(gui_msgs_get(&a->msgs, v->index[i]), text, sizeof text);
        SDL_WriteIO(io, text, (size_t)n);
        SDL_WriteIO(io, "\n", 1);
    }
    if (io) {
        SDL_WriteU8(io, 0);
        SDL_SetClipboardText((const char *)SDL_GetPointerProperty(SDL_GetIOProperties(io), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, ""));
        SDL_CloseIO(io);
    }
}

/* The bytes typed; -1 when they are none. */
static int typed(const char *s, Uint8 *out, int cap)
{
    int n = 0, half = -1;
    for (; *s; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'A' && *s <= 'F' ? *s - 'A' + 10
                                                : *s >= 'a' && *s <= 'f'   ? *s - 'a' + 10
                                                                           : -1;
        if (*s == ' ' && half < 0) {
            continue;
        }
        if (d < 0 || (half >= 0 && n == cap)) {
            return -1;
        }
        if (half < 0) {
            half = d;
        } else {
            out[n++] = (Uint8)(half << 4 | d);
            half = -1;
        }
    }
    return half < 0 ? n : -1;
}

static void send_row(GuiApp *a)
{
    struct nk_context *ctx = a->ctx;
    GuiMsgView *v = &a->msg_view;
    Uint8 data[NG_PN_BYTES];
    int n = typed(v->send, data, (int)sizeof data), fits = n >= (int)NG_PN_HEAD;
    char name[128] = "";
    struct nk_rect where;
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 170);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, "Put in for the phone", NK_TEXT_LEFT);
    gui_hint(ctx, where,
             "The phone gets this as if its radio side had sent it. Bytes in hexadecimal, the header first; the length in bytes 5 "
             "and 6 is made right. Click a message to have it here.");
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, v->send, (int)sizeof v->send, nk_filter_default);
    if (gui_button(ctx, "Send", fits && gui_live(a)) && gui_client_send(&a->client, data, n)) {
        gui_say(a, 0, "Sent to the phone");
    }
    if (fits) {
        gui_msg_name(data, n, 0, name, sizeof name);
    }
    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label_colored(ctx, !v->send[0] ? "" : n < 0 ? "These are not bytes in hexadecimal, or too many"
                                         : !fits   ? "A message has at least the 6 bytes of its header"
                                                   : name,
                     NK_TEXT_LEFT, gui_color(n < 0 ? GUI_WARNING : GUI_MUTED));
}

static void level_row(GuiApp *a)
{
    struct nk_context *ctx = a->ctx;
    GuiClient *c = &a->client;
    struct nk_rect where;
    int dbm = c->have_level ? c->level : NG_CELL_LEVEL;
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 170);
    nk_layout_row_template_push_static(ctx, 200);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, "Signal at the phone", NK_TEXT_LEFT);
    gui_hint(ctx, where, "How strongly the simulated network is received. The phone averages five reports, about 1.2 seconds of its time.");
    nk_property_int(ctx, "#dBm", NG_CELL_LEVEL_MIN, &dbm, NG_CELL_LEVEL_MAX, 1, 0.5f);
    if (gui_live(a) && c->have_level && dbm != c->level) {
        gui_client_level(c, dbm);
    }
    if (a->msgs.lost) {
        nk_labelf_colored(ctx, NK_TEXT_RIGHT, gui_color(GUI_WARNING), "%u messages came too fast to be kept", a->msgs.lost);
    } else {
        nk_labelf(ctx, NK_TEXT_RIGHT, "%d shown of %d", a->msg_view.n, a->msgs.n);
    }
}

static void list(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    GuiMsgView *v = &a->msg_view;
    const struct nk_user_font *f = &a->mono_font->handle;
    const int line = (int)f->height + 3;
    const float width = f->width(f->userdata, f->height, "0", 1) * 200.0f;
    char text[NG_PN_BYTES * 3 + 256];
    struct nk_list_view view;
    int i;
    nk_layout_row_dynamic(ctx, height, 1);
    nk_style_push_vec2(ctx, &ctx->style.window.spacing, nk_vec2(4, 0));
    if (nk_list_view_begin(ctx, &view, "messages", NK_WINDOW_BORDER, line, v->n)) {
        nk_style_push_font(ctx, f);
        nk_layout_row_static(ctx, (float)line, (int)width, 1);
        for (i = view.begin; i < view.end && i < v->n; i++) {
            const NgPnMsg *m = gui_msgs_get(&a->msgs, v->index[i]);
            struct nk_color color = gui_color(m->way == NG_PN_PUT_IN ? GUI_WARNING : from_phone(m) ? GUI_GOOD
                                                                                                   : GUI_TEXT);
            int n = msg_text(m, text, sizeof text);
            if (nk_widget_is_mouse_clicked(ctx, NK_BUTTON_LEFT)) {
                hex_text(m, v->send, sizeof v->send);
            }
            nk_text_colored(ctx, text, n, NK_TEXT_LEFT, color);
        }
        nk_style_pop_font(ctx);
        nk_list_view_end(&view);
    }
    nk_style_pop_vec2(ctx);
    if (v->scroll) {
        gui_scroll_end(ctx, "messages", v->n * line, height);
        v->scroll = 0;
    }
}

void gui_messages_tab(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    GuiMsgView *v = &a->msg_view;
    const float gap = ctx->style.window.spacing.y;
    struct nk_rect where;
    nk_bool follow = v->follow, all = a->msgs.routine;
    pick(a);
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 150);
    nk_layout_row_template_push_static(ctx, 190);
    nk_layout_row_template_push_static(ctx, 40);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_checkbox_label(ctx, "Follow the newest", &follow);
    gui_hint(ctx, where, "Turn this off to read further up while the phone runs.");
    where = nk_widget_bounds(ctx);
    nk_checkbox_label(ctx, "Routine ones, too", &all);
    gui_hint(ctx, where, "The network's broadcasts, paging blocks that call nobody, and signal reports: about 45 a second. They are kept from the moment this is on.");
    nk_label(ctx, "Find", NK_TEXT_RIGHT);
    where = nk_widget_bounds(ctx);
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, v->filter, (int)sizeof v->filter, nk_filter_default);
    gui_hint(ctx, where, "Shows only the messages with this text, in the name or in the bytes.");
    v->follow = follow;
    a->msgs.routine = all;
    if (gui_button(ctx, "Copy shown", v->n > 0)) {
        copy_shown(a);
    }
    if (gui_button(ctx, "Clear", a->msgs.n > 0)) {
        gui_msgs_clear(&a->msgs);
        pick(a);
    }
    level_row(a);
    list(a, height - 3.0f * ROW_H - 20.0f - 4.0f * gap);
    send_row(a);
}
