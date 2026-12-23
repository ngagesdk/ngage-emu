/* ngage-emu-gui: the colors of its light and its dark theme. */
#ifndef GUI_THEME_H
#define GUI_THEME_H

#include "nk.h"

typedef enum
{
    GUI_TEXT,
    GUI_MUTED,
    GUI_WINDOW,
    GUI_FIELD, /* what one types into, the hex view, the chart */
    GUI_GOOD,
    GUI_BUSY,
    GUI_WARNING,
    GUI_BAD,
    GUI_CHANGED, /* a byte that has just changed */
    GUI_ADDRESS,
    GUI_UNREADABLE,
    GUI_MARKED, /* behind the chosen byte */
    GUI_OFF,    /* the text of a button that cannot be pressed now */
    GUI_COLORS
} GuiColor;

/* Gives ctx a theme; gui_color then has its colors. */
void gui_theme(struct nk_context *ctx, int dark);
struct nk_color gui_color(GuiColor which);

#endif
