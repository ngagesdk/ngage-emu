/* ngage-emu-gui: the front-end's state, shared by its files. */
#ifndef GUI_APP_H
#define GUI_APP_H

#include "client.h"
#include "nk.h"
#include "options.h"
#include "theme.h"

#define GUI_LOG_LINES 4000
#define GUI_LOG_LINE  256
#define GUI_HISTORY   300  /* readings kept for the chart */
#define GUI_SAMPLE_MS 200u /* between two of them */

enum
{
    GUI_TAB_LAUNCH,
    GUI_TAB_CONN,
    GUI_TAB_MEMORY,
    GUI_TAB_VOLTAGES,
    GUI_TAB_POINTS,
    GUI_TAB_FAULTS,
    GUI_TAB_MESSAGES,
    GUI_TAB_MODEM,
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

/* The fields of the faults tab. */
typedef struct GuiFaults
{
    char at[24];
    int chip, level;
    int load_bit, load_rate;
    char pc[12];
    int count, glitch, glitch_bit;
    int flash, sector_how, flash_bit, flash_value;
    char sector[12], word[12];
    char ram[12];
    int ram_bit, ram_how;
    int card, key, key_how;
} GuiFaults;

/* The connections tab. */
typedef struct GuiConn
{
    int loaded; /* the fields are what is kept in */
    char loaded_dir[GUI_PATH];
    int modem, bt, bt_random, network;
    char modem_port[64], bt_where[96], bt_file[GUI_PATH], bt_addr[24];
    char imei[32], cid[48];
    SDL_Process *tool; /* an ngage-emu command that runs, or NULL */
    char doing[256];   /* the last one */
    int saving;        /* it changes a setting */
    char out[8192];
} GuiConn;

/* The messages tab. */
typedef struct GuiMsgView
{
    int follow;
    char filter[48];
    char send[3 * NG_PN_BYTES + 4]; /* bytes to put in, as typed */
    int index[GUI_MSGS], n;         /* the messages shown, as picked for */
    int picked, picked_all;         /* these settings */
    char picked_filter[48];
    unsigned serial;
    int scroll; /* to the end, once */
} GuiMsgView;

/* The modem tab. */
typedef struct GuiModem
{
    SDL_Process *tool; /* the console, or NULL */
    char port[64], cmd[240];
    char ask[240]; /* a command that waits for a yes */
    GuiLog log;
    unsigned shown;
} GuiModem;

typedef struct GuiApp
{
    SDL_Window *window;
    SDL_Renderer *renderer;
    struct nk_context *ctx;
    struct nk_font *text_font, *mono_font;
    int tab;
    int dark; /* the theme in use */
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
    GuiFaults faults;
    GuiConn conn;
    GuiMsgs msgs;
    GuiMsgView msg_view;
    GuiModem modem;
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
/* Starts args in the background, its output to be read, on the data folder
 * chosen; NULL and SDL's error if it cannot. talk: it takes input. */
SDL_Process *gui_spawn(const GuiApp *a, char *const *args, int talk);
void gui_start(GuiApp *a);
/* Connects to an emulator started elsewhere. */
void gui_attach(GuiApp *a);
/* Has the emulator end and keep the phone's state. */
void gui_stop(GuiApp *a);
/* Ends it at once: what the phone saved in this run is lost. */
void gui_kill(GuiApp *a);
/* Output, connection and readings; call each frame. */
void gui_run_poll(GuiApp *a);
void gui_log_clear(GuiLog *l);
void gui_log_add(GuiLog *l, const char *data, size_t len);
const char *gui_log_line(const GuiLog *l, int i);
/* Is there a phone to look at? */
int gui_live(const GuiApp *a);

/* ui.c */
void gui_ui(GuiApp *a, int w, int h);
/* Shows text while the mouse is on a widget. */
void gui_hint(struct nk_context *ctx, struct nk_rect where, const char *text);

int gui_button(struct nk_context *ctx, const char *label, int enabled);
/* A label with its hint; the widget it belongs to comes next. */
void gui_row(struct nk_context *ctx, const char *label, const char *hint);
/* Ends with nk_tree_pop, if not 0. */
int gui_section(struct nk_context *ctx, const char *title, enum nk_collapse_states state);

void gui_log_copy(const GuiLog *l);
/* Has the list "name" show its end; content: all its lines' height. */
void gui_scroll_end(struct nk_context *ctx, const char *name, int content, float height);
/* The lines, in a box; shown is the serial last scrolled to. */
void gui_log_view(GuiApp *a, const char *name, const GuiLog *l, unsigned *shown, int follow, struct nk_color (*color)(const char *line),
                  float height);

/* msgview.c */
void gui_messages_tab(GuiApp *a, float height);

/* modemview.c */
void gui_modem_tab(GuiApp *a, float height);
void gui_modem_poll(GuiApp *a);
void gui_modem_close(GuiApp *a);

/* connview.c */
void gui_conn_tab(GuiApp *a, float height);
void gui_conn_poll(GuiApp *a);
void gui_conn_close(GuiApp *a);

/* pointview.c */
void gui_points_tab(GuiApp *a, float height);

/* faultview.c */
void gui_faults_tab(GuiApp *a, float height);

/* memview.c */
void gui_memory_tab(GuiApp *a, float height);
void gui_memory_poll(GuiApp *a);

/* ---- battview.c ---- */

/* The battery model's controls. */
void gui_battery_view(GuiApp *a);
/* Is it on, at the running phone or for the next start? */
int gui_battery_on(const GuiApp *a);
/* The next start gets the battery as it is now. */
void gui_battery_keep(GuiApp *a);

#endif
