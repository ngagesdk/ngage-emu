/* ngage-emu-gui: the memory tab, a hex view of the running phone. */
#include "app.h"

#define ALIGN     16
#define CHANGE_MS 1500u /* a byte that changed stays marked this long */

enum
{
    FORMAT_BYTES,
    FORMAT_HALF,
    FORMAT_WORD,
    FORMAT_TEXT
};

typedef struct Place
{
    const char *name;
    int virt;
    Uint32 addr;
    int models; /* bits by NgModelId */
} Place;

#define ON_NEM4 (1 << NG_MODEL_NEM4)
#define ON_RH29 (1 << NG_MODEL_RH29)
#define ON_BOTH (ON_NEM4 | ON_RH29)

/* docs/HARDWARE.md, "Memory map" */
static const Place places[] = {
    { "SDRAM, 16 MB", 0, 0x0A000000u, ON_BOTH },
    { "SDRAM: page directory", 0, 0x0A074000u, ON_BOTH },
    { "Flash 1: first part of the ROM", 0, 0x00000000u, ON_BOTH },
    { "Flash 2: second part of the ROM", 0, 0x02000000u, ON_BOTH },
    { "Flash 2: drive C", 0, 0x02400000u, ON_BOTH },
    { "Flash 3: third part of the ROM", 0, 0x04000000u, ON_NEM4 },
    { "Flash 3: language pack", 0, 0x04730000u, ON_NEM4 },
    { "ROM as programs see it (virtual)", 1, 0x50000000u, ON_BOTH },
    { "Exception vectors (virtual)", 1, 0x00000000u, ON_BOTH },
    { "Page tables (virtual)", 1, 0x42000000u, ON_BOTH },
};

static void go(GuiApp *a, int virt, Uint32 addr)
{
    a->mem.virt = virt;
    a->mem.addr = addr & ~(Uint32)(ALIGN - 1);
    SDL_snprintf(a->mem.addr_text, sizeof a->mem.addr_text, "%08X", (unsigned)addr);
    a->next_poll = 0;
}

static void go_select(GuiApp *a, int virt, Uint32 addr)
{
    go(a, virt, addr);
    a->mem.selected = 1;
    a->mem.at = addr;
    a->mem.result[0] = 0;
}

/* The byte at an address, or -1 when it is not known. */
static int byte_at(const GuiMemory *m, Uint32 addr)
{
    Uint32 off = addr - m->shown_addr;
    return m->shown_virt == m->virt && off < (Uint32)m->shown_len ? m->byte[off] : -1;
}

/* An answer that has come: what differs from the last one is marked. */
void gui_memory_poll(GuiApp *a)
{
    GuiMemory *m = &a->mem;
    const GuiClient *c = &a->client;
    Uint64 now = SDL_GetTicks();
    int i;
    if (m->writing && c->poked >= 0) {
        if (c->poked == m->writing) {
            SDL_snprintf(m->result, sizeof m->result, "Wrote %d byte%s", c->poked, c->poked == 1 ? "" : "s");
        } else {
            SDL_snprintf(m->result, sizeof m->result, "Wrote %d of %d bytes: only RAM can be changed", c->poked, m->writing);
        }
        m->writing = 0;
    }
    if (m->serial == c->mem_serial) {
        return;
    }
    m->serial = c->mem_serial;
    if (m->shown_virt != m->asked_virt || m->shown_addr != c->mem_addr) {
        m->shown_len = 0;
    }
    for (i = 0; i < c->mem_len; i++) {
        if (i >= m->shown_len) {
            m->changed[i] = 0;
        } else if (m->byte[i] != c->mem[i]) {
            m->changed[i] = now;
        }
        m->byte[i] = c->mem[i];
    }
    m->shown_virt = m->asked_virt;
    m->shown_addr = c->mem_addr;
    m->shown_len = c->mem_len;
}

/* ---- writing ---- */

/* "1E FF 2F E1", also without spaces; 0 if it is not that. */
static int hex_bytes(const char *s, Uint8 *out)
{
    int n = 0;
    while (*s) {
        char pair[3] = { 0, 0, 0 };
        if (*s == ' ') {
            s++;
            continue;
        }
        pair[0] = *s++;
        if (*s && *s != ' ') {
            pair[1] = *s++;
        }
        if (!SDL_isxdigit(pair[0]) || (pair[1] && !SDL_isxdigit(pair[1]))) {
            return 0;
        }
        out[n++] = (Uint8)SDL_strtoul(pair, NULL, 16);
    }
    return n;
}

/* A decimal or 0x number of size bytes, little end first; 0 if it is not
 * one. */
static int number_bytes(const char *s, int size, Uint8 *out)
{
    const char *digits = s + (*s == '-');
    int hex = !SDL_strncasecmp(digits, "0x", 2), i;
    char *end;
    long long v = SDL_strtoll(s, &end, hex ? 16 : 10), top = 1LL << (8 * size);
    if (end == s || *end || v < -top / 2 || v >= top) {
        return 0;
    }
    for (i = 0; i < size; i++) {
        out[i] = (Uint8)((Uint64)v >> (8 * i));
    }
    return size;
}

static void write_value(GuiApp *a)
{
    static const char *const want[] = {
        "Give bytes in hexadecimal, such as 1E FF 2F E1",
        "Give a 16-bit number, decimal or 0x...",
        "Give a 32-bit number, decimal or 0x...",
        "Give the text to write",
    };
    GuiMemory *m = &a->mem;
    Uint8 data[sizeof m->value];
    int n;
    switch (m->format) {
    case FORMAT_BYTES:
        n = hex_bytes(m->value, data);
        break;
    case FORMAT_HALF:
        n = number_bytes(m->value, 2, data);
        break;
    case FORMAT_WORD:
        n = number_bytes(m->value, 4, data);
        break;
    default:
        n = (int)SDL_strlen(m->value);
        SDL_memcpy(data, m->value, (size_t)n);
        break;
    }
    if (!n) {
        SDL_strlcpy(m->result, want[m->format], sizeof m->result);
    } else if (gui_client_poke(&a->client, m->virt, m->at, data, n)) {
        m->writing = n;
        m->result[0] = 0;
        a->next_poll = 0;
    }
}

/* ---- the view ---- */

static void draw_text(struct nk_command_buffer *out, const struct nk_user_font *f, float x, float y,
                      const char *s, int len, struct nk_color color)
{
    nk_draw_text(out, nk_rect(x, y, (float)len * f->height, f->height), s, len, f, nk_rgba(0, 0, 0, 0), color);
}

/* What so many bytes in a row take, with the box around them. */
static float hex_width(const GuiApp *a, int cols)
{
    const struct nk_user_font *f = &a->mono_font->handle;
    return f->width(f->userdata, f->height, "0", 1) * (float)(10 + cols * 4 + cols / 8) + 26.0f;
}

static void hex_view(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    GuiMemory *m = &a->mem;
    struct nk_command_buffer *out;
    const struct nk_user_font *f = &a->mono_font->handle;
    const struct nk_input *in = &ctx->input;
    const float line = f->height + 4.0f, cw = f->width(f->userdata, f->height, "0", 1);
    const struct nk_color marked = gui_color(GUI_MARKED);
    struct nk_rect box;
    Uint64 now = SDL_GetTicks();
    const int cols = m->cols;
    int row, col, over;
    nk_layout_row_dynamic(ctx, height, 1);
    if (!nk_widget(&box, ctx)) {
        return;
    }
    out = nk_window_get_canvas(ctx);
    over = nk_window_is_hovered(ctx) && nk_input_is_mouse_hovering_rect(in, box);
    nk_fill_rect(out, box, 4.0f, gui_color(GUI_FIELD));
    m->rows = SDL_clamp((int)((box.h - 8.0f) / line), 1, (int)NG_MON_MAX_MEM / cols);
    if (over && in->mouse.scroll_delta.y != 0.0f) {
        m->addr -= (Uint32)((Sint32)(in->mouse.scroll_delta.y * 3.0f) * cols);
        a->next_poll = 0;
    }
    for (row = 0; row < m->rows; row++) {
        Uint32 base = m->addr + (Uint32)(row * cols);
        float y = box.y + 4.0f + (float)row * line, x = box.x + 8.0f;
        char s[12];
        SDL_snprintf(s, sizeof s, "%08X", (unsigned)base);
        draw_text(out, f, x, y, s, 8, gui_color(GUI_ADDRESS));
        for (col = 0; col < cols; col++) {
            Uint32 at = base + (Uint32)col;
            int v = byte_at(m, at);
            float hx = x + cw * (float)(10 + col * 3 + col / 8), ax = x + cw * (float)(10 + cols * 3 + cols / 8 + col);
            struct nk_rect hex = nk_rect(hx - cw * 0.5f, y - 2.0f, cw * 3.0f, line);
            struct nk_rect text = nk_rect(ax, y - 2.0f, cw, line);
            struct nk_color color = gui_color(GUI_TEXT);
            char ch = v >= 0x20 && v < 0x7F ? (char)v : '.';
            if (m->selected && at == m->at) {
                nk_fill_rect(out, hex, 2.0f, marked);
                nk_fill_rect(out, text, 0.0f, marked);
            }
            if (v < 0) {
                color = gui_color(GUI_UNREADABLE);
                ch = ' ';
                SDL_strlcpy(s, "--", sizeof s);
            } else {
                Uint64 when = m->changed[at - m->shown_addr];
                if (when && now - when < CHANGE_MS) {
                    color = gui_color(GUI_CHANGED);
                }
                SDL_snprintf(s, sizeof s, "%02X", (unsigned)v);
            }
            draw_text(out, f, hx, y, s, 2, color);
            draw_text(out, f, ax, y, &ch, 1, color);
            if (over && (nk_input_is_mouse_click_in_rect(in, NK_BUTTON_LEFT, hex) ||
                         nk_input_is_mouse_click_in_rect(in, NK_BUTTON_LEFT, text))) {
                m->selected = 1;
                m->at = at;
                m->result[0] = 0;
            }
        }
    }
}

/* The numbers at the selected byte, as far as they are known. */
static void describe(const GuiMemory *m, char *s, size_t cap)
{
    int b, n;
    Uint32 v = 0;
    for (n = 0; n < 4 && (b = byte_at(m, m->at + (Uint32)n)) >= 0; n++) {
        v |= (Uint32)b << (8 * n);
    }
    if (n == 4) {
        SDL_snprintf(s, cap, "%08X:  byte %u   16-bit %u   32-bit 0x%08X = %u = %d", (unsigned)m->at,
                     (unsigned)(v & 0xFFu), (unsigned)(v & 0xFFFFu), (unsigned)v, (unsigned)v, (int)(Sint32)v);
    } else if (n) {
        SDL_snprintf(s, cap, "%08X:  byte %u", (unsigned)m->at, (unsigned)(v & 0xFFu));
    } else {
        SDL_snprintf(s, cap, "%08X:  not shown, or not RAM or flash", (unsigned)m->at);
    }
}

#define REGISTERS  18
#define REGISTER_W 126.0f

static int register_columns(float width) { return SDL_clamp((int)(width / REGISTER_W), 1, 6); }

static void registers(GuiApp *a)
{
    static const char *const names[REGISTERS] = { "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "SP", "LR", "PC", "CPSR", "SPSR" };
    struct nk_context *ctx = a->ctx;
    int i;
    nk_layout_row_dynamic(ctx, 20, register_columns(gui_width(ctx)));
    for (i = 0; i < REGISTERS; i++) {
        char s[24];
        Uint32 v = a->client.reg[i];
        struct nk_rect where = nk_widget_bounds(ctx);
        int pressed = 0;
        if (a->client.have_regs) {
            SDL_snprintf(s, sizeof s, "%-4s %08X", names[i], (unsigned)v);
        } else {
            SDL_snprintf(s, sizeof s, "%-4s --------", names[i]);
        }
        nk_style_push_font(ctx, &a->mono_font->handle);
        if (i < 16) {
            pressed = nk_button_label(ctx, s) && a->client.have_regs;
        } else {
            nk_label(ctx, s, NK_TEXT_CENTERED);
        }
        nk_style_pop_font(ctx);
        if (pressed) {
            go_select(a, 1, v);
        }
        if (i < 16) {
            gui_hint(ctx, where, "Show the memory at this address.");
        }
    }
}

/* As many bytes in a row as there is room for, the registers next to them or,
 * in a narrow window, below. */
static void memory_and_registers(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    const struct nk_vec2 gap = ctx->style.window.spacing, pad = ctx->style.window.group_padding;
    const float width = gui_width(ctx), side = REGISTER_W + 2.0f * pad.x;
    float below = 0.0f;
    GuiCell cells[2];
    int cols = 32, beside, short_of_room = 0;
    while (cols > 8 && hex_width(a, cols) + gap.x + side > width) {
        cols /= 2;
    }
    a->mem.cols = cols;
    cells[0].min = cells[0].max = SDL_min(hex_width(a, cols), width);
    beside = cells[0].min + gap.x + side <= width;
    if (beside) {
        /* The registers in as many columns as they need to be seen at once. */
        const int fit = SDL_max((int)((height - 2.0f * pad.y) / (20.0f + gap.y)), 1);
        cells[1].min = side;
        cells[1].max = (REGISTER_W + gap.x) * (float)((REGISTERS + fit - 1) / fit) + 2.0f * pad.x;
        short_of_room = cells[0].min + gap.x + cells[1].max > width;
        gui_flow(ctx, height, cells, 2);
    } else {
        const int k = register_columns(width - 2.0f * pad.x);
        below = (20.0f + gap.y) * (float)((REGISTERS + k - 1) / k) + 2.0f * pad.y;
        cells[0].max = GUI_GROW;
        height = SDL_max(height - below - gap.y, 80.0f);
        gui_flow(ctx, height, cells, 1);
    }
    gui_cell(ctx);
    if (nk_group_begin(ctx, "hex", NK_WINDOW_NO_SCROLLBAR)) {
        hex_view(a, height - 2.0f * pad.y - gap.y);
        nk_group_end(ctx);
    }
    if (beside) {
        gui_cell(ctx);
    } else {
        nk_layout_row_dynamic(ctx, below, 1);
    }
    if (nk_group_begin(ctx, "registers", short_of_room ? 0 : NK_WINDOW_NO_SCROLLBAR)) {
        registers(a);
        nk_group_end(ctx);
    }
}

void gui_memory_tab(GuiApp *a)
{
    static const GuiCell top[] = { { 74, 0 }, { 84, 0 }, { 60, 0 }, { 90, 0 }, { 40, 0 }, { 30, 0 }, { 30, 0 }, { 180, 280 } };
    static const GuiCell value[] = { { 130, 0 }, { 170, 420 }, { 70, 0 }, { 170, GUI_GROW } };
    static const char *const formats[] = { "Bytes (hex)", "16-bit number", "32-bit number", "Text" };
    struct nk_context *ctx = a->ctx;
    GuiMemory *m = &a->mem;
    const int live = gui_live(a);
    int i, virt = m->virt, can_write;
    nk_flags typed;
    struct nk_rect where;
    char s[160];

    gui_flow(ctx, GUI_ROW_H, top, (int)SDL_arraysize(top));
    where = gui_cell(ctx);
    if (nk_option_label(ctx, "Virtual", virt != 0)) {
        virt = 1;
    }
    gui_hint(ctx, where, "Addresses as the program that runs at that moment sees them.");
    where = gui_cell(ctx);
    if (nk_option_label(ctx, "Physical", !virt)) {
        virt = 0;
    }
    gui_hint(ctx, where, "Addresses on the phone's memory bus, the same for every program.");
    if (virt != m->virt) {
        m->virt = virt;
        m->selected = 0;
        a->next_poll = 0;
    }
    gui_cell(ctx);
    nk_label(ctx, "Address", NK_TEXT_RIGHT);
    gui_cell(ctx);
    typed = nk_edit_string_zero_terminated(ctx, (nk_flags)NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, m->addr_text,
                                           (int)sizeof m->addr_text, nk_filter_hex);
    gui_cell(ctx);
    if (nk_button_label(ctx, "Go") || (typed & NK_EDIT_COMMITED)) {
        go_select(a, m->virt, (Uint32)SDL_strtoul(m->addr_text, NULL, 16));
    }
    gui_cell(ctx);
    if (nk_button_symbol(ctx, NK_SYMBOL_TRIANGLE_UP)) {
        go(a, m->virt, m->addr - (Uint32)(m->rows * m->cols));
    }
    gui_cell(ctx);
    if (nk_button_symbol(ctx, NK_SYMBOL_TRIANGLE_DOWN)) {
        go(a, m->virt, m->addr + (Uint32)(m->rows * m->cols));
    }
    gui_cell(ctx);
    if (nk_combo_begin_label(ctx, "Go to a known place", nk_vec2(300, 330))) {
        nk_layout_row_dynamic(ctx, 24, 1);
        for (i = 0; i < (int)SDL_arraysize(places); i++) {
            if ((places[i].models >> gui_client_model(&a->client)->id & 1) && nk_combo_item_label(ctx, places[i].name, NK_TEXT_LEFT)) {
                go(a, places[i].virt, places[i].addr);
                m->selected = 0;
            }
        }
        nk_combo_end(ctx);
    }

    memory_and_registers(a, gui_left(a, gui_flow_height(ctx, GUI_ROW_H, value, (int)SDL_arraysize(value), 0) + 22.0f + ctx->style.window.spacing.y));
    nk_layout_row_dynamic(ctx, 22, 1);
    if (!live) {
        nk_label(ctx, "Start the phone, or connect to a running one, to see its memory", NK_TEXT_LEFT);
    } else if (m->selected) {
        describe(m, s, sizeof s);
        nk_label(ctx, s, NK_TEXT_LEFT);
    } else {
        nk_label(ctx, "Click a byte to select it. Orange: just changed; --: neither RAM nor flash", NK_TEXT_LEFT);
    }
    gui_flow(ctx, GUI_ROW_H, value, (int)SDL_arraysize(value));
    can_write = live && m->selected && !m->writing;
    gui_cell(ctx);
    m->format = nk_combo(ctx, formats, (int)SDL_arraysize(formats), m->format, 24, nk_vec2(160, 140));
    gui_cell(ctx);
    typed = nk_edit_string_zero_terminated(ctx, (nk_flags)NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, m->value, (int)sizeof m->value,
                                           nk_filter_default);
    gui_cell(ctx);
    if (gui_button(ctx, "Write", can_write) || ((typed & NK_EDIT_COMMITED) && can_write)) {
        write_value(a);
    }
    gui_cell(ctx);
    nk_label(ctx, m->result, NK_TEXT_LEFT);
}
