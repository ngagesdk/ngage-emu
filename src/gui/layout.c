#include "layout.h"

#include <clay.h>

#define ELEMENTS   256 /* the most in one layout */
#define COLUMNS    4
#define COLUMN_MAX 680.0f /* wider ones are harder to read, not better */

static void *memory;

static struct
{
    struct nk_rect at[GUI_CELLS];
    int n, next;
} flow;

/* ---- Clay ---- */

static void clay_error(Clay_ErrorData e) { SDL_Log("Clay: %.*s", (int)e.errorText.length, e.errorText.chars); }

int gui_layout_init(void)
{
    const Clay_ErrorHandler on_error = { clay_error, NULL };
    const Clay_Dimensions none = { 0, 0 };
    uint32_t size;
    /* The usual limits, thousands of elements, take megabytes. */
    Clay_SetMaxElementCount(ELEMENTS);
    Clay_SetMaxMeasureTextCacheWordCount(ELEMENTS);
    size = Clay_MinMemorySize();
    memory = SDL_malloc(size);
    return memory && Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(size, memory), none, on_error);
}

void gui_layout_quit(void)
{
    Clay_SetCurrentContext(NULL);
    SDL_free(memory);
    memory = NULL;
}

static struct nk_rect place(Clay_ElementId id)
{
    const Clay_BoundingBox b = Clay_GetElementData(id).boundingBox;
    const float x = SDL_floorf(b.x), y = SDL_floorf(b.y);
    return nk_rect(x, y, SDL_floorf(b.x + b.width) - x, SDL_floorf(b.y + b.height) - y);
}

/* ---- rows ---- */

float gui_text_w(struct nk_context *ctx, const char *text)
{
    const struct nk_user_font *f = ctx->style.font;
    return f->width(f->userdata, f->height, text, (int)SDL_strlen(text));
}

static GuiCell fixed(float w)
{
    GuiCell c;
    c.min = SDL_ceilf(w);
    c.max = 0.0f;
    return c;
}

GuiCell gui_fit(struct nk_context *ctx, const char *text) { return fixed(gui_text_w(ctx, text) + 26.0f); }

GuiCell gui_fit_check(struct nk_context *ctx, const char *text) { return fixed(gui_text_w(ctx, text) + 38.0f); }

float gui_width(struct nk_context *ctx) { return ctx->current->layout->bounds.w; }

/* How many cells from the first one on go into a line. */
static int fitting(const GuiCell *cells, int n, float width, float gap)
{
    float used = cells[0].min;
    int i;
    for (i = 1; i < n && used + gap + cells[i].min <= width; i++) {
        used += gap + cells[i].min;
    }
    return i;
}

static int lines(const GuiCell *cells, int n, float width, float gap, float indent)
{
    int k = 0;
    while (n > 0) {
        const int m = fitting(cells, n, k ? width - indent : width, gap);
        cells += m;
        n -= m;
        k++;
    }
    return k;
}

/* Fields go on below the first one, not below the label. */
static float indent_for(struct nk_context *ctx, const GuiCell *cells, int n, int labelled)
{
    const float gap = ctx->style.window.spacing.x, indent = cells[0].min + gap;
    float most = 0.0f;
    int i;
    for (i = 1; i < n; i++) {
        most = SDL_max(most, cells[i].min);
    }
    return labelled && indent + most <= gui_width(ctx) ? indent : 0.0f;
}

float gui_flow_height(struct nk_context *ctx, float height, const GuiCell *cells, int n, int labelled)
{
    const struct nk_vec2 gap = ctx->style.window.spacing;
    return (float)lines(cells, n, gui_width(ctx), gap.x, indent_for(ctx, cells, n, labelled)) * (height + gap.y);
}

static void place_flow(struct nk_context *ctx, float height, const GuiCell *cells, int n, int labelled)
{
    const struct nk_vec2 gap = ctx->style.window.spacing;
    const float width = gui_width(ctx), indent = indent_for(ctx, cells, n, labelled);
    const Clay_Dimensions room = { width, gui_flow_height(ctx, height, cells, n, labelled) };
    int first, i, line = 0;
    SDL_assert(n <= GUI_CELLS);
    Clay_SetLayoutDimensions(room);
    Clay_BeginLayout();
    CLAY({ .id = CLAY_ID("lines"),
           .layout = { .sizing = { CLAY_SIZING_FIXED(width), CLAY_SIZING_GROW(0) },
                       .childGap = (uint16_t)gap.y,
                       .layoutDirection = CLAY_TOP_TO_BOTTOM } })
    {
        for (first = 0; first < n; line++) {
            const float before = line ? indent : 0.0f;
            const int end = first + fitting(cells + first, n - first, width - before, gap.x);
            CLAY({ .id = CLAY_IDI("line", (uint32_t)line),
                   .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height) },
                               .padding = { .left = (uint16_t)before },
                               .childGap = (uint16_t)gap.x } })
            {
                for (i = first; i < end; i++) {
                    /* Alone in a line that is too short for it, it is cut. */
                    const float min = SDL_min(cells[i].min, width), max = SDL_max(cells[i].max, min);
                    CLAY({ .id = CLAY_IDI("cell", (uint32_t)i),
                           .layout = { .sizing = { CLAY_SIZING_GROW(min, max), CLAY_SIZING_FIXED(height) } } }) {}
                }
            }
            first = end;
        }
    }
    Clay_EndLayout();
    for (i = 0; i < n; i++) {
        flow.at[i] = place(CLAY_IDI("cell", (uint32_t)i));
    }
    flow.n = n;
    flow.next = 0;
    nk_layout_space_begin(ctx, NK_STATIC, room.height - gap.y, n);
}

void gui_flow(struct nk_context *ctx, float height, const GuiCell *cells, int n) { place_flow(ctx, height, cells, n, 0); }

void gui_flow_labelled(struct nk_context *ctx, float height, const GuiCell *cells, int n) { place_flow(ctx, height, cells, n, 1); }

struct nk_rect gui_cell(struct nk_context *ctx)
{
    SDL_assert(flow.next < flow.n);
    nk_layout_space_push(ctx, flow.at[flow.next++]);
    return nk_widget_bounds(ctx);
}

void gui_note(struct nk_context *ctx, const char *text, struct nk_color color)
{
    const float width = gui_width(ctx) - 2.0f * ctx->style.text.padding.x, w = gui_text_w(ctx, text);
    /* Lines end at words, so they are not quite full. */
    const int rows = w > width ? (int)(w * 1.12f / SDL_max(width, 50.0f)) + 1 : 1;
    if (rows > 1) {
        nk_layout_row_dynamic(ctx, (float)rows * (ctx->style.font->height + 4.0f), 1);
        nk_label_colored_wrap(ctx, text, color);
    } else {
        nk_layout_row_dynamic(ctx, 22, 1);
        nk_label_colored(ctx, text, NK_TEXT_LEFT, color);
    }
}

/* ---- panels ---- */

/* Each panel to the column that is the shortest so far. */
static void share(const float *weight, int n, int columns, int *column)
{
    float used[COLUMNS] = { 0 };
    int i, k;
    for (i = 0; i < n; i++) {
        int best = 0;
        for (k = 1; k < columns; k++) {
            if (used[k] < used[best]) {
                best = k;
            }
        }
        column[i] = best;
        used[best] += weight[i];
    }
}

int gui_page_begin(struct nk_context *ctx, GuiPage *p, const char *name, float height, const float *weight, int n, float min_w)
{
    const float gap = 10.0f;
    float width, high = 0.0f;
    int column[GUI_PANELS], columns, i, k;
    SDL_assert(n <= GUI_PANELS);
    nk_layout_row_dynamic(ctx, SDL_max(height, 60.0f), 1);
    if (!nk_group_begin(ctx, name, 0)) {
        return 0;
    }
    width = gui_width(ctx);
    columns = SDL_clamp((int)((width + gap) / (min_w + gap)), 1, SDL_min(n, COLUMNS));
    share(weight, n, columns, column);
    Clay_SetLayoutDimensions((Clay_Dimensions){ width, height });
    Clay_BeginLayout();
    CLAY({ .id = CLAY_ID("columns"), .layout = { .sizing = { CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0) }, .childGap = (uint16_t)gap } })
    {
        for (k = 0; k < columns; k++) {
            CLAY({ .id = CLAY_IDI("column", (uint32_t)k),
                   .layout = { .sizing = { CLAY_SIZING_GROW(0, columns > 1 ? SDL_max(COLUMN_MAX, min_w * 1.3f) : width), CLAY_SIZING_FIT(0) },
                               .childGap = (uint16_t)gap,
                               .layoutDirection = CLAY_TOP_TO_BOTTOM } })
            {
                for (i = 0; i < n; i++) {
                    if (column[i] == k) {
                        const float h = p->height[i] > 0.0f ? p->height[i] : weight[i];
                        CLAY({ .id = CLAY_IDI("panel", (uint32_t)i),
                               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h) } } }) {}
                    }
                }
            }
        }
    }
    Clay_EndLayout();
    for (i = 0; i < n; i++) {
        p->at[i] = place(CLAY_IDI("panel", (uint32_t)i));
        high = SDL_max(high, p->at[i].y + p->at[i].h);
    }
    p->n = n;
    nk_layout_space_begin(ctx, NK_STATIC, high, n);
    return 1;
}

void gui_page_end(struct nk_context *ctx) { nk_group_end(ctx); }

int gui_panel_begin(struct nk_context *ctx, const GuiPage *p, int i)
{
    char name[16];
    SDL_snprintf(name, sizeof name, "panel %d", i);
    nk_layout_space_push(ctx, p->at[i]);
    return nk_group_begin(ctx, name, NK_WINDOW_NO_SCROLLBAR) != 0;
}

void gui_panel_end(struct nk_context *ctx, GuiPage *p, int i)
{
    const struct nk_panel *l = ctx->current->layout;
    p->height[i] = SDL_ceilf(l->at_y + l->row.height - l->bounds.y);
    nk_group_end(ctx);
}
