/* ngage-emu-gui: the emulator's process, its output, and what is asked of
 * it over the monitor while it runs. */
#include "app.h"

#define PORTS_TRIED 32

/* ---- its output ---- */

void gui_log_clear(GuiLog *l)
{
    l->first = l->n = l->open = 0;
    l->serial++;
}

const char *gui_log_line(const GuiLog *l, int i) { return l->line[(l->first + i) % GUI_LOG_LINES]; }

void gui_log_add(GuiLog *l, const char *data, size_t len)
{
    size_t i, n;
    for (i = 0; i < len; i++) {
        char *line;
        if (data[i] == '\r') {
            continue;
        }
        if (!l->open) {
            if (l->n == GUI_LOG_LINES) {
                l->first = (l->first + 1) % GUI_LOG_LINES;
            } else {
                l->n++;
            }
            l->line[(l->first + l->n - 1) % GUI_LOG_LINES][0] = 0;
            l->open = 1;
            l->serial++;
        }
        if (data[i] == '\n') {
            l->open = 0;
            continue;
        }
        line = l->line[(l->first + l->n - 1) % GUI_LOG_LINES];
        n = SDL_strlen(line);
        if (n + 1 == GUI_LOG_LINE) {
            i--; /* goes on in a new line */
            l->open = 0;
            continue;
        }
        line[n] = data[i] == '\t' ? ' ' : data[i];
        line[n + 1] = 0;
    }
}

static void log_text(GuiApp *a, const char *s)
{
    if (a->log.open) {
        gui_log_add(&a->log, "\n", 1);
    }
    gui_log_add(&a->log, s, SDL_strlen(s));
    gui_log_add(&a->log, "\n", 1);
}

/* What the emulator has written, for some milliseconds a frame: a trace
 * comes faster than it can be shown, and the emulator waits meanwhile. */
static void read_output(GuiApp *a)
{
    SDL_IOStream *out = a->process ? SDL_GetProcessOutput(a->process) : NULL;
    static char buf[65536];
    Uint64 until = SDL_GetTicks() + 20;
    size_t n;
    while (out && SDL_GetTicks() < until && (n = SDL_ReadIO(out, buf, sizeof buf)) > 0) {
        gui_log_add(&a->log, buf, n);
    }
}

/* ---- start and end ---- */

int gui_live(const GuiApp *a) { return a->client.state == GUI_CLIENT_ON && a->client.have_status; }

static void fresh_view(GuiApp *a)
{
    a->history_first = a->history_n = 0;
    a->speed_at = 0;
    a->speed_mhz = a->speed_percent = -1.0;
    a->next_poll = 0;
    a->stopping = 0;
    a->client.msgs = &a->msgs;
    a->client.msg_next = 0;
    gui_msgs_clear(&a->msgs);
    a->mem.shown_len = 0;
    a->mem.writing = 0;
    a->mem.result[0] = 0;
    a->mem.serial = a->client.mem_serial;
}

/* The error the output ends with, if any. */
static const char *last_error(const GuiApp *a)
{
    int i;
    for (i = a->log.n - 1; i >= 0 && i > a->log.n - 40; i--) {
        const char *s = gui_log_line(&a->log, i);
        if (!SDL_strncmp(s, "[error] ", 8)) {
            return s + 8;
        }
    }
    return NULL;
}

SDL_Process *gui_spawn(const GuiApp *a, char **args, int talk)
{
    SDL_Environment *env = SDL_CreateEnvironment(true);
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_Process *p;
    if (env && a->opt.data_dir[0]) {
        SDL_SetEnvironmentVariable(env, "NGAGE_EMU_DATA", a->opt.data_dir, true);
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    if (talk) {
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    }
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
#ifdef SDL_PLATFORM_WINDOWS
    /* No console window next to the phone's. */
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
    p = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(env);
    return p;
}

void gui_start(GuiApp *a)
{
    static char shown[8192];
    char err[256], **args;
    int port = a->opt.mon_port, i;
    if (a->process || a->client.state != GUI_CLIENT_OFF) {
        return;
    }
    if (a->opt.emulator[0] && !SDL_GetPathInfo(a->opt.emulator, NULL)) {
        gui_say(a, 1, "There is no program %s", a->opt.emulator);
        return;
    }
    if (a->opt.run_linux) {
        char path[GUI_PATH + 16];
        gui_linux_path(&a->opt, path, sizeof path);
        if (!SDL_GetPathInfo(path, NULL)) {
            gui_say(a, 1, "There is no Linux image %s", path);
            return;
        }
    }
    for (i = 0; i < PORTS_TRIED && port <= 65535 && !gui_port_free(port); i++) {
        port++;
    }
    if (i == PORTS_TRIED || port > 65535) {
        gui_say(a, 1, "No free port for the monitor from %d on", a->opt.mon_port);
        return;
    }
    args = gui_args(&a->opt, port, err, (int)sizeof err);
    if (!args) {
        gui_say(a, 1, "%s", err);
        return;
    }
    if (a->modem.tool && SDL_strcasecmp(a->opt.modem, "off") != 0) {
        gui_modem_close(a); /* only one program can have the serial port */
        log_text(a, "The modem console was disconnected: the emulator needs the modem for the phone's calls");
    }
    gui_args_show(args, shown, sizeof shown);
    log_text(a, shown);
    a->process = gui_spawn(a, args, 0);
    if (!a->process) {
        gui_say(a, 1, "Cannot start the emulator: %s", SDL_GetError());
    }
    gui_args_free(args);
    if (!a->process) {
        return;
    }
    a->port = port;
    gui_client_open(&a->client, port);
    fresh_view(a);
    for (i = 0; i < (int)NG_ADC_CHANNELS && a->opt.adc[i] < 0; i++) {
    }
    gui_say(a, 0, i < (int)NG_ADC_CHANNELS ? "Started, with the changed readings of the Voltages tab" : "Started");
}

void gui_attach(GuiApp *a)
{
    if (a->process || a->client.state != GUI_CLIENT_OFF) {
        return;
    }
    a->port = a->opt.mon_port;
    gui_client_open(&a->client, a->port);
    fresh_view(a);
    gui_say(a, 0, "Waiting for an emulator started with --monitor %d", a->port);
}

void gui_stop(GuiApp *a)
{
    if (!a->stopping && gui_client_quit(&a->client)) {
        a->stopping = 1;
        gui_say(a, 0, "Stopping: the emulator saves the phone's state");
    }
}

void gui_kill(GuiApp *a)
{
    if (a->process) {
        a->stopping = 1;
        SDL_KillProcess(a->process, true);
    }
}

static void ended(GuiApp *a)
{
    const char *why;
    read_output(a);
    SDL_DestroyProcess(a->process);
    a->process = NULL;
    gui_firmware_changed(a); /* it may have saved something, or installed the first one */
    gui_client_close(&a->client);
    why = a->stopping ? NULL : last_error(a);
    if (why) {
        gui_say(a, 1, "The emulator has ended: %s", why);
    } else if (a->stopping || !a->log.n) {
        gui_say(a, 0, "The emulator has ended");
    } else {
        gui_say(a, 0, "The emulator has ended: %s", gui_log_line(&a->log, a->log.n - 1));
    }
    a->stopping = 0;
}

/* ---- while it runs ---- */

static void measure_speed(GuiApp *a, Uint64 now)
{
    const GuiClient *c = &a->client;
    if (a->speed_at && now - a->speed_at < 1000) {
        return;
    }
    if (a->speed_at && c->cycles >= a->speed_cycles && c->ticks >= a->speed_ticks) {
        double s = (double)(now - a->speed_at) / 1000.0;
        a->speed_mhz = (double)(c->cycles - a->speed_cycles) / 1e6 / s;
        a->speed_percent = (double)(c->ticks - a->speed_ticks) / 32768.0 / s * 100.0;
    }
    a->speed_at = now;
    a->speed_cycles = c->cycles;
    a->speed_ticks = c->ticks;
}

static void keep_history(GuiApp *a)
{
    int at = (a->history_first + a->history_n) % GUI_HISTORY;
    if (a->history_n == GUI_HISTORY) {
        a->history_first = (a->history_first + 1) % GUI_HISTORY;
    } else {
        a->history_n++;
    }
    SDL_memcpy(a->history[at], a->client.sense.adc, sizeof a->history[at]);
}

void gui_run_poll(GuiApp *a)
{
    GuiClient *c = &a->client;
    Uint64 now = SDL_GetTicks();
    gui_conn_poll(a);
    gui_modem_poll(a);
    gui_firmware_poll(a);
    read_output(a);
    if (a->process && SDL_WaitProcess(a->process, false, NULL)) {
        ended(a);
        return;
    }
    if (!gui_client_poll(c)) {
        if (!a->process) {
            gui_say(a, 0, "The connection has ended");
            a->stopping = 0;
        } else if (!a->stopping) {
            gui_client_open(c, a->port); /* cut off, but it runs on */
        }
        return;
    }
    if (c->state != GUI_CLIENT_ON) {
        return;
    }
    if (c->error[0]) {
        gui_say(a, 1, "The emulator says: %s", c->error);
        c->error[0] = 0;
    }
    gui_memory_poll(a);
    /* The next round once the last has been answered. */
    if (now >= a->next_poll && !c->asked_n) {
        if (c->have_status) {
            measure_speed(a, now);
        }
        if (c->have_sense) {
            keep_history(a);
        }
        gui_client_status(c);
        gui_client_sense(c);
        gui_client_msgs(c); /* on every tab: the emulator keeps only the last ones */
        if (a->tab == GUI_TAB_MESSAGES) {
            gui_client_ask_level(c);
        }
        if (a->tab == GUI_TAB_VOLTAGES) {
            gui_client_ask_battery(c);
        }
        if (a->tab == GUI_TAB_POINTS) {
            gui_client_points(c);
        }
        if (a->tab == GUI_TAB_TASKS) {
            gui_client_tasks(c);
        }
        if (a->tab == GUI_TAB_FAULTS) {
            gui_client_faults(c);
        }
        if (a->tab == GUI_TAB_MEMORY) {
            gui_client_regs(c);
            if (a->mem.rows > 0) {
                a->mem.asked_virt = a->mem.virt;
                gui_client_mem(c, a->mem.virt, a->mem.addr, a->mem.rows * a->mem.cols);
            }
        }
        a->next_poll = now + GUI_SAMPLE_MS;
    }
}
