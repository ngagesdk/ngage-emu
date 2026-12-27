/* ngage-emu-gui: what the emulator is started with. Kept in a text file,
 * one "name=value" a line, and turned into ngage-emu's command line. */
#ifndef GUI_OPTIONS_H
#define GUI_OPTIONS_H

#include "asic.h"

#define GUI_PATH     1024
#define GUI_MAX_ARGS 160

enum
{
    GUI_SCREEN_BEZEL,
    GUI_SCREEN_LCD,
    GUI_SCREEN_FIT
};

enum
{
    GUI_LOG_NORMAL,
    GUI_LOG_VERBOSE,
    GUI_LOG_TRACE
};

enum
{
    GUI_NET_KEPT,
    GUI_NET_ON,
    GUI_NET_OFF
};

enum
{
    GUI_GDB_OFF,
    GUI_GDB_ON,
    GUI_GDB_WAIT,
    GUI_GDB_APP
};

typedef struct GuiOptions
{
    char emulator[GUI_PATH];    /* the ngage-emu program */
    char data_dir[GUI_PATH];    /* NGAGE_EMU_DATA; empty: as it is */
    int run_linux;              /* Linux instead of a firmware */
    char linux_image[GUI_PATH]; /* its image; empty: the one next to the program */
    char card[GUI_PATH], app[GUI_PATH], recognizer[GUI_PATH];
    char imei[32], cid[48], modem[64], bluetooth[GUI_PATH];
    char wav[GUI_PATH], screenshot[GUI_PATH];
    char cycles[32], trace_from[32];
    char cpu_mhz[16];       /* empty: the phone's own clock */
    char presses[GUI_PATH]; /* "CYCLE KEY; CYCLE KEY; ..." */
    char faults[GUI_PATH];  /* "FAULT; FAULT; ...", fault.h */
    int keep_damage;
    int dark; /* the window's theme; 0: light */
    int headless, fullscreen, scale, screen;
    int writable, fresh, network;
    int adsp_stand_in; /* files from before may hold adsp_firmware, no longer read */
    int cdsp_firmware;
    int log, trace_mmcif, profile, lenient, no_idle_skip, interpreter;
    int gdb, gdb_port, fbus, fbus_port, mon_port;
    /* The battery model, battery.h; battery_load -1: estimated. */
    int battery, battery_charge, battery_mah, battery_load, battery_speed;
    int charger, charger_mv, charger_ma;
    int adc[NG_ADC_CHANNELS]; /* readings from the start; -1: the emulator's */
} GuiOptions;

void gui_options_default(GuiOptions *o);
/* Unknown names and values out of range are left out. */
void gui_options_parse(GuiOptions *o, const char *text);
/* The text of the options, to be freed with SDL_free; NULL on no memory. */
char *gui_options_text(const GuiOptions *o);

/* The Linux image that is started if run_linux is set. */
void gui_linux_path(const GuiOptions *o, char *out, size_t cap);

/* The battery model's settings as its text. */
const char *gui_battery_text(const GuiOptions *o, char *out, int cap);

/* The command line, NULL-terminated, the program first; to be freed with
 * gui_args_free. mon_port is the port to use this time. NULL with the
 * reason in err when the options do not go together. */
char **gui_args(const GuiOptions *o, int mon_port, char *err, int errlen);
void gui_args_free(char **args);
/* The command line as one would type it in a shell. */
void gui_args_show(char *const *args, char *out, size_t cap);

#endif
