#include "theme.h"

/* The colors Nuklear draws its widgets with. */
typedef struct Base
{
    struct nk_color header, border, button, hover, press, select, accent, bright, highlight, bar, thumb, grip;
} Base;

/* Light, then dark. */
static const struct nk_color colors[2][GUI_COLORS] = {
    {
        { 32, 36, 42, 255 },    /* text */
        { 95, 101, 110, 255 },  /* muted */
        { 245, 246, 248, 255 }, /* window */
        { 255, 255, 255, 255 }, /* field */
        { 20, 120, 50, 255 },   /* good */
        { 150, 90, 0, 255 },    /* busy */
        { 150, 90, 0, 255 },    /* warning */
        { 185, 40, 25, 255 },   /* bad */
        { 200, 80, 0, 255 },    /* changed */
        { 60, 90, 135, 255 },   /* address */
        { 165, 170, 178, 255 }, /* unreadable */
        { 185, 212, 245, 255 }, /* marked */
        { 160, 165, 173, 255 }, /* off */
    },
    {
        { 215, 218, 222, 255 },
        { 150, 155, 162, 255 },
        { 36, 39, 44, 255 },
        { 24, 26, 30, 255 },
        { 120, 210, 120, 255 },
        { 235, 190, 90, 255 },
        { 255, 190, 90, 255 },
        { 240, 130, 110, 255 },
        { 255, 170, 60, 255 },
        { 120, 140, 165, 255 },
        { 90, 94, 100, 255 },
        { 40, 90, 150, 255 },
        { 105, 110, 118, 255 },
    },
};

static const Base bases[2] = {
    {
        { 232, 235, 239, 255 }, /* header */
        { 200, 205, 212, 255 }, /* border */
        { 225, 229, 234, 255 }, /* button */
        { 210, 218, 228, 255 }, /* hover */
        { 192, 203, 217, 255 }, /* press */
        { 185, 212, 245, 255 }, /* select */
        { 45, 110, 190, 255 },  /* accent */
        { 30, 90, 165, 255 },   /* bright */
        { 215, 95, 0, 255 },    /* highlight */
        { 236, 238, 241, 255 }, /* bar */
        { 190, 196, 204, 255 }, /* thumb */
        { 160, 168, 178, 255 }, /* grip */
    },
    {
        { 44, 48, 54, 255 },
        { 62, 67, 75, 255 },
        { 56, 61, 69, 255 },
        { 70, 76, 86, 255 },
        { 48, 52, 59, 255 },
        { 40, 90, 150, 255 },
        { 60, 125, 200, 255 },
        { 85, 150, 225, 255 },
        { 255, 170, 60, 255 },
        { 30, 33, 37, 255 },
        { 70, 76, 86, 255 },
        { 85, 92, 104, 255 },
    },
};

static int theme;

struct nk_color gui_color(GuiColor which) { return colors[theme][which]; }

void gui_theme(struct nk_context *ctx, int dark)
{
    const Base *b = &bases[dark != 0];
    const struct nk_color *c = colors[dark != 0];
    /* White on almost white would not show, so in the light theme the empty
     * part of a slider or a checkbox is gray. */
    const struct nk_color hole = dark ? c[GUI_FIELD] : b->press;
    struct nk_color t[NK_COLOR_COUNT];
    theme = dark != 0;
    t[NK_COLOR_TEXT] = c[GUI_TEXT];
    t[NK_COLOR_WINDOW] = c[GUI_WINDOW];
    t[NK_COLOR_HEADER] = b->header;
    t[NK_COLOR_BORDER] = b->border;
    t[NK_COLOR_BUTTON] = b->button;
    t[NK_COLOR_BUTTON_HOVER] = b->hover;
    t[NK_COLOR_BUTTON_ACTIVE] = b->press;
    t[NK_COLOR_TOGGLE] = hole;
    t[NK_COLOR_TOGGLE_HOVER] = b->hover;
    t[NK_COLOR_TOGGLE_CURSOR] = b->accent;
    t[NK_COLOR_SELECT] = c[GUI_WINDOW];
    t[NK_COLOR_SELECT_ACTIVE] = b->select;
    t[NK_COLOR_SLIDER] = hole;
    t[NK_COLOR_SLIDER_CURSOR] = b->accent;
    t[NK_COLOR_SLIDER_CURSOR_HOVER] = b->bright;
    t[NK_COLOR_SLIDER_CURSOR_ACTIVE] = b->bright;
    t[NK_COLOR_PROPERTY] = c[GUI_FIELD];
    t[NK_COLOR_EDIT] = c[GUI_FIELD];
    t[NK_COLOR_EDIT_CURSOR] = c[GUI_TEXT];
    t[NK_COLOR_COMBO] = c[GUI_FIELD];
    t[NK_COLOR_CHART] = c[GUI_FIELD];
    t[NK_COLOR_CHART_COLOR] = b->accent;
    t[NK_COLOR_CHART_COLOR_HIGHLIGHT] = b->highlight;
    t[NK_COLOR_SCROLLBAR] = b->bar;
    t[NK_COLOR_SCROLLBAR_CURSOR] = b->thumb;
    t[NK_COLOR_SCROLLBAR_CURSOR_HOVER] = b->grip;
    t[NK_COLOR_SCROLLBAR_CURSOR_ACTIVE] = b->grip;
    t[NK_COLOR_TAB_HEADER] = b->header;
    t[NK_COLOR_KNOB] = hole;
    t[NK_COLOR_KNOB_CURSOR] = b->accent;
    t[NK_COLOR_KNOB_CURSOR_HOVER] = b->bright;
    t[NK_COLOR_KNOB_CURSOR_ACTIVE] = b->bright;
    nk_style_from_table(ctx, t);
    ctx->style.chart.show_markers = false;
}
