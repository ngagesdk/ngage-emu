/* ngage-emu-gui: where things go. Clay (https://www.nicbarker.com/clay)
 * works out the places from the room there is, Nuklear draws the widgets
 * there. */
#ifndef GUI_LAYOUT_H
#define GUI_LAYOUT_H

#include "nk.h"

#define GUI_ROW_H   26.0f
#define GUI_LABEL_W 140.0f /* the labels before the fields */
#define GUI_GROW    100000.0f
#define GUI_CELLS   16
#define GUI_PANELS  16

/* A widget's place in a row: at least min wide, at most max; max 0: min. */
typedef struct GuiCell
{
    float min, max;
} GuiCell;

/* A tab's panels, side by side as far as there is room. */
typedef struct GuiPage
{
    float height[GUI_PANELS]; /* what each needed last time; 0: not known */
    struct nk_rect at[GUI_PANELS];
    int n;
} GuiPage;

/* Clay's memory; 0 if there is none. */
int gui_layout_init(void);
void gui_layout_quit(void);

float gui_text_w(struct nk_context *ctx, const char *text);
/* A cell for a button, and for a label or a checkbox. */
GuiCell gui_fit(struct nk_context *ctx, const char *text);
GuiCell gui_fit_check(struct nk_context *ctx, const char *text);
/* What a row of the window or the panel being drawn can take. */
float gui_width(struct nk_context *ctx);

/* A row of n widgets; those that no longer fit go to the next line.
 * gui_cell comes before each of them and returns its place. */
void gui_flow(struct nk_context *ctx, float height, const GuiCell *cells, int n);
/* The same where the first cell is a label: the next lines start after it. */
void gui_flow_labelled(struct nk_context *ctx, float height, const GuiCell *cells, int n);
struct nk_rect gui_cell(struct nk_context *ctx);
/* The height such rows will have, with the space after them. */
float gui_flow_height(struct nk_context *ctx, float height, const GuiCell *cells, int n, int labelled);

/* Text that takes as many lines as it needs. */
void gui_note(struct nk_context *ctx, const char *text, struct nk_color color);

/* n panels in columns at least min_w wide, in a box that scrolls. weight:
 * about how high each is, by which they share the columns; it stays the
 * same, so a panel does not jump to another column. 0: nothing to draw. */
int gui_page_begin(struct nk_context *ctx, GuiPage *p, const char *name, float height, const float *weight, int n, float min_w);
void gui_page_end(struct nk_context *ctx);
/* The i-th panel, in order; gui_panel_end only if not 0. */
int gui_panel_begin(struct nk_context *ctx, const GuiPage *p, int i);
void gui_panel_end(struct nk_context *ctx, GuiPage *p, int i);

#endif
