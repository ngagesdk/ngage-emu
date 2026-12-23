/* ngage-emu-gui: the client of the emulator's monitor (monitor.h). It
 * never waits: requests go out, gui_client_poll takes in what has come,
 * and the last known state is in the struct. */
#ifndef GUI_CLIENT_H
#define GUI_CLIENT_H

#include "fault.h"
#include "monitor.h"

#include <SDL3/SDL.h>
#include <SDL3_net/SDL_net.h>

#define GUI_CLIENT_QUEUE 64

typedef enum
{
    GUI_CLIENT_OFF,
    GUI_CLIENT_CONNECTING,
    GUI_CLIENT_ON
} GuiClientState;

typedef struct GuiClient
{
    GuiClientState state;
    NET_Address *addr;
    NET_StreamSocket *sock;
    Uint16 port;
    Uint64 retry_at;               /* SDL_GetTicks() of the next try */
    Uint8 asked[GUI_CLIENT_QUEUE]; /* the requests not yet answered, oldest first */
    int asked_first, asked_n;
    int setting;         /* reading changes among them */
    int setting_battery; /* and changes of the battery model */
    char line[NG_MON_LINE];
    size_t len;
    /* What the emulator said last. */
    char run[16]; /* "running" and so on, monitor.h */
    Uint64 cycles, ticks;
    unsigned long hz;
    Uint32 reg[18];
    NgSense sense;
    NgBattery battery;
    int have_status, have_regs, have_sense, have_battery;
    Uint32 mem_addr;
    int mem_len;                /* bytes, 0: none */
    Sint16 mem[NG_MON_MAX_MEM]; /* a byte, or -1 for one that cannot be read */
    unsigned mem_serial;        /* moves on with each answer */
    int poked, poke_want;       /* the last write: bytes changed and asked for; -1: none yet */
    char error[128];            /* the last "err" answer */
    char fault[NG_FAULT_MAX][96];
    int fault_n;
    Uint64 lost_bits; /* by an underfed core */
} GuiClient;

/* Starts connecting to 127.0.0.1:port, again and again until it works or
 * gui_client_close. NET_Init has been called. */
void gui_client_open(GuiClient *c, int port);
void gui_client_close(GuiClient *c);
/* Returns 0 once an established connection has ended. */
int gui_client_poll(GuiClient *c);

/* Requests; 0 when not connected or too many are waiting for an answer. */
int gui_client_status(GuiClient *c);
int gui_client_regs(GuiClient *c);
int gui_client_sense(GuiClient *c);
int gui_client_mem(GuiClient *c, int virt, Uint32 addr, int len);
int gui_client_poke(GuiClient *c, int virt, Uint32 addr, const Uint8 *data, int len);
int gui_client_set_adc(GuiClient *c, int channel, int value);
int gui_client_set_zocus(GuiClient *c, int ref, int sample);
int gui_client_sense_default(GuiClient *c);
int gui_client_ask_battery(GuiClient *c);
/* what: the battery model's text, battery.h. */
int gui_client_battery(GuiClient *c, const char *what);
int gui_client_faults(GuiClient *c);
/* what: a fault (fault.h), "remove N" or "clear". */
int gui_client_fault(GuiClient *c, const char *what);
int gui_client_pause(GuiClient *c, int pause);
int gui_client_quit(GuiClient *c);

/* May the monitor listen on this port? */
int gui_port_free(int port);

#endif
