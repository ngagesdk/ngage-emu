/* ngage-emu-gui: the front-end's state, shared by its files. */
#ifndef GUI_APP_H
#define GUI_APP_H

#include "client.h"
#include "nk.h"
#include "options.h"

#define GUI_LOG_LINES 4000
#define GUI_LOG_LINE  256
#define GUI_HISTORY   300  /* readings kept for the chart */
#define GUI_SAMPLE_MS 200u /* between two of them */

enum
{
    GUI_TAB_LAUNCH,
    GUI_TAB_MEMORY,
    GUI_TAB_VOLTAGES,
    GUI_TAB_LOG
};

/* The emulator's output; the oldest lines go first. */
typedef struct GuiLog
{
    char line[GUI_LOG_LINES][GUI_LOG_LINE];
    int first, n;
    int open; /* the last line has not ended yet */
    unsigned serial;
} GuiLog;

typedef struct GuiMemory
{
    int virt;
    Uint32 addr; /* of the first row */
    char addr_text[12];
    int rows;                       /* as many as fit */
    Uint32 shown_addr;              /* the last answer, */
    int shown_virt, shown_len;      /* kept to see what changes */
    Sint16 byte[NG_MON_MAX_MEM];    /* -1: cannot be read */
    Uint64 changed[NG_MON_MAX_MEM]; /* SDL_GetTicks(), 0: not */
    unsigned serial;                /* of the last answer taken in */
    int asked_virt;                 /* what the request on its way asks for */
    int selected;                   /* is a byte? */
    Uint32 at;                      /* which one */
    int format;                     /* of the value to write */
    char value[256];
    char result[128];
    int writing; /* bytes of the write on its way */
} GuiMemory;

typedef struct GuiApp
{
    SDL_Window *window;
    SDL_Renderer *renderer;
    struct nk_context *ctx;
    struct nk_font *text_font, *mono_font;
    int tab;
    GuiOptions opt;

    SDL_Process *process; /* the emulator started here, or NULL */
    GuiClient client;
    int port;          /* the one in use */
    int stopping;      /* "quit" was sent */
    int closing;       /* leave once the emulator has ended */
    char message[256]; /* what went wrong, or what happened last */
    int message_bad;

    Uint64 next_poll, speed_at, speed_cycles, speed_ticks;
    double speed_mhz, speed_percent; /* below 0: not known yet */

    int channel; /* the chart shows this one */
    Uint16 history[GUI_HISTORY][NG_ADC_CHANNELS];
    int history_first, history_n;

    GuiMemory mem;
    GuiLog log;
    int log_follow;
    unsigned log_shown; /* the serial scrolled to */
} GuiApp;

/* main.c */
void gui_say(GuiApp *a, int bad, SDL_PRINTF_FORMAT_STRING const char *fmt, ...) SDL_PRINTF_VARARG_FUNC(3);
enum
{
    GUI_BROWSE_OPEN,
    GUI_BROWSE_SAVE,
    GUI_BROWSE_FOLDER
};
/* Asks for a path; it arrives in field, of GUI_PATH bytes, later. */
void gui_browse(GuiApp *a, char *field, int kind);

/* run.c */
void gui_start(GuiApp *a);
/* Connects to an emulator started elsewhere. */
void gui_attach(GuiApp *a);
/* Has the emulator end and keep the phone's state. */
void gui_stop(GuiApp *a);
/* Ends it at once: what the phone saved in this run is lost. */
void gui_kill(GuiApp *a);
/* Output, connection and readings; call each frame. */
void gui_run_poll(GuiApp *a);
void gui_log_clear(GuiApp *a);
const char *gui_log_line(const GuiApp *a, int i);
/* Is there a phone to look at? */
int gui_live(const GuiApp *a);

/* ui.c */
void gui_ui(GuiApp *a, int w, int h);
/* Shows text while the mouse is on a widget. */
void gui_hint(struct nk_context *ctx, struct nk_rect where, const char *text);

/* memview.c */
void gui_memory_tab(GuiApp *a, float height);
void gui_memory_poll(GuiApp *a);

#endif
