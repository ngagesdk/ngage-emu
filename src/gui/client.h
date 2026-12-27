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
#define GUI_MSGS         4096 /* messages kept */

/* The messages between the phone and its radio side, the oldest first. */
typedef struct GuiMsgs
{
    NgPnMsg msg[GUI_MSGS];
    int first, n;
    unsigned serial; /* moves on with each new one, and with gui_msgs_clear */
    unsigned lost;   /* they came faster than they were asked for */
    int routine;     /* keep the routine ones, too (msgname.h) */
} GuiMsgs;

/* A test point's state (testpoint.h). */
typedef struct GuiPoint
{
    int known;
    Uint64 value;
    double rate;                   /* what a count grew by in a second of the phone's time */
    Uint64 rate_value, rate_ticks; /* the count, and when the rate was last worked out */
} GuiPoint;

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
    const NgModel *model; /* of the phone, the last one's when none runs; NULL: never known */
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
    int level;        /* the signal's, dBm */
    int have_level, setting_level;
    Uint32 msg_next; /* the message to ask for; 0 for another emulator */
    int msg_more;    /* there may be more than fitted in the last answer */
    GuiMsgs *msgs;   /* where they go, or NULL */
    GuiPoint point[NG_TESTPOINTS];
    int have_points;
    NgTasks tasks;              /* the processes, each with its threads after it */
    int have_tasks, tasks_more; /* more: they did not all fit */
    /* The share of the CPU each of tasks.task had in the last second or so
     * of the phone's time, in percent; below 0: not known (yet). */
    float task_cpu[NG_TASKS_MAX];
    struct
    {
        Uint32 id;
        Uint64 cycles;
        float cpu;
    } task_base[NG_TASKS_MAX]; /* the threads when that second began, and their shares before it */
    int task_base_n, have_task_base;
    Uint64 task_base_cycles;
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
/* The phone's model, the NEM-4 when none has been heard of. */
const NgModel *gui_client_model(const GuiClient *c);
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
/* The messages that have come since, for msgs. */
int gui_client_msgs(GuiClient *c);
void gui_msgs_clear(GuiMsgs *m);
const NgPnMsg *gui_msgs_get(const GuiMsgs *m, int i);
/* Puts a message in the phone's mailbox; the length in it is made right. */
int gui_client_send(GuiClient *c, const Uint8 *data, int n);
int gui_client_ask_level(GuiClient *c);
int gui_client_level(GuiClient *c, int dbm);
/* The test points' states. */
int gui_client_points(GuiClient *c);
/* The processes and threads. */
int gui_client_tasks(GuiClient *c);
int gui_client_pause(GuiClient *c, int pause);
int gui_client_quit(GuiClient *c);

/* May the monitor listen on this port? */
int gui_port_free(int port);

#endif
