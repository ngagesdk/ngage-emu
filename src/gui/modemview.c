/* ngage-emu-gui: the modem tab, a console for a real GSM modem. It runs
 * "ngage-emu modem console", which has the serial port. */
#include "app.h"
#include "atcmd.h"

void gui_modem_close(GuiApp *a)
{
    GuiModem *m = &a->modem;
    if (m->tool) {
        SDL_KillProcess(m->tool, true);
        SDL_WaitProcess(m->tool, true, NULL); /* the port is free once it is gone */
        SDL_DestroyProcess(m->tool);
        m->tool = NULL;
    }
    m->ask[0] = 0;
}

void gui_modem_poll(GuiApp *a)
{
    GuiModem *m = &a->modem;
    char buf[1024];
    SDL_IOStream *out = m->tool ? SDL_GetProcessOutput(m->tool) : NULL;
    size_t n;
    bool over;
    if (!m->tool) {
        return;
    }
    over = SDL_WaitProcess(m->tool, false, NULL); /* first: what it wrote last is read, too */
    while (out && (n = SDL_ReadIO(out, buf, sizeof buf)) > 0) {
        gui_log_add(&m->log, buf, n);
    }
    if (over) {
        gui_modem_close(a);
        gui_say(a, 0, "The modem console has ended");
    }
}

static void start(GuiApp *a)
{
    GuiModem *m = &a->modem;
    char *args[5], verb[] = "modem", console[] = "console";
    if (!a->opt.emulator[0] || !SDL_GetPathInfo(a->opt.emulator, NULL)) {
        gui_say(a, 1, "Choose the ngage-emu program under Launch, Files");
        return;
    }
    args[0] = a->opt.emulator;
    args[1] = verb;
    args[2] = console;
    args[3] = m->port[0] ? m->port : NULL;
    args[4] = NULL;
    m->tool = gui_spawn(a, args, 1);
    if (!m->tool) {
        gui_say(a, 1, "Cannot start ngage-emu: %s", SDL_GetError());
    }
}

/* force: what it does is known and wanted. */
static void send(GuiApp *a, const char *cmd, int force)
{
    GuiModem *m = &a->modem;
    SDL_IOStream *in = m->tool ? SDL_GetProcessInput(m->tool) : NULL;
    if (!in) {
        return;
    }
    if (!force && !ng_at_harmless(cmd)) {
        SDL_strlcpy(m->ask, cmd, sizeof m->ask);
        return;
    }
    if ((force && SDL_WriteIO(in, "!", 1) != 1) || SDL_WriteIO(in, cmd, SDL_strlen(cmd)) != SDL_strlen(cmd) ||
        SDL_WriteIO(in, "\n", 1) != 1 || !SDL_FlushIO(in)) {
        gui_say(a, 1, "The modem console does not take the command: %s", SDL_GetError());
    }
}

#define READY_MADE 6
static const char *const names[READY_MADE] = { "Who is it", "SIM card", "Signal", "Registered", "Operator", "Supply" };

static void ready_cells(struct nk_context *ctx, GuiCell *cells)
{
    int i;
    for (i = 0; i < READY_MADE; i++) {
        cells[i] = gui_fit(ctx, names[i]);
        cells[i].max = 130;
    }
}

static void ready_made(GuiApp *a, int ready)
{
    static const char *const cmds[READY_MADE] = { "ATI", "AT+CPIN?", "AT+CSQ", "AT+CREG?", "AT+COPS?", "AT+CBC" };
    struct nk_context *ctx = a->ctx;
    GuiCell cells[READY_MADE];
    int i;
    ready_cells(ctx, cells);
    gui_flow(ctx, GUI_ROW_H, cells, READY_MADE);
    for (i = 0; i < READY_MADE; i++) {
        struct nk_rect where = gui_cell(ctx);
        if (gui_button(ctx, names[i], ready)) {
            send(a, cmds[i], 0);
        }
        gui_hint(ctx, where, cmds[i]);
    }
}

static struct nk_color line_color(const char *s)
{
    if (!SDL_strncmp(s, "[error]", 7) || !SDL_strcmp(s, "< ERROR") || !SDL_strncmp(s, "< +CM", 5)) {
        return gui_color(SDL_strstr(s, "ERROR") || s[0] == '[' ? GUI_BAD : GUI_TEXT);
    }
    return gui_color(s[0] == '>' ? GUI_GOOD : s[0] == '<' ? GUI_TEXT
                                                          : GUI_MUTED);
}

void gui_modem_tab(GuiApp *a)
{
    static const GuiCell port[] = { { 100, 220 }, { 90, 0 }, { 76, 0 }, { 60, 0 } };
    static const GuiCell command[] = { { 170, 600 }, { 70, 0 } };
    static const GuiCell question[] = { { 100, GUI_GROW }, { 76, 0 }, { 76, 0 } };
    GuiCell cells[READY_MADE];
    struct nk_context *ctx = a->ctx;
    GuiModem *m = &a->modem;
    const int on = m->tool != NULL, ready = on && !m->ask[0];
    nk_flags typed;
    struct nk_rect where;
    gui_fields(ctx, "Serial port", "Such as COM5 or /dev/ttyUSB0. Empty: where the Connections tab says to look.", port, 4);
    gui_cell(ctx);
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, m->port, (int)sizeof m->port, nk_filter_default);
    where = gui_cell(ctx);
    if (gui_button(ctx, on ? "Disconnect" : "Connect", 1)) {
        if (on) {
            gui_modem_close(a);
        } else {
            start(a);
        }
    }
    gui_hint(ctx, where, on ? "Lets go of the serial port." : "Asks the modem who it is, then takes commands.");
    gui_cell(ctx);
    if (gui_button(ctx, "Copy all", m->log.n > 0)) {
        gui_log_copy(&m->log);
    }
    gui_cell(ctx);
    if (gui_button(ctx, "Clear", m->log.n > 0)) {
        gui_log_clear(&m->log);
    }
    ready_cells(ctx, cells);
    gui_log_view(a, "modem", &m->log, &m->shown, 1, line_color,
                 gui_left(a, gui_flow_height(ctx, GUI_ROW_H, cells, READY_MADE, 0) + GUI_ROW_H + ctx->style.window.spacing.y));
    ready_made(a, ready);
    if (m->ask[0]) {
        gui_flow(ctx, GUI_ROW_H, question, 3);
        where = gui_cell(ctx);
        nk_labelf_colored(ctx, NK_TEXT_LEFT, gui_color(GUI_WARNING), "May cost money or change something: %s", m->ask);
        gui_hint(ctx, where, "This command may cost money, or change the modem or its SIM card. Send it all the same?");
        gui_cell(ctx);
        if (nk_button_label(ctx, "Send it")) {
            send(a, m->ask, 1);
            m->ask[0] = 0;
        }
        gui_cell(ctx);
        if (nk_button_label(ctx, "Do not")) {
            m->ask[0] = 0;
        }
        return;
    }
    gui_fields(ctx, "Command",
               "Such as AT+CSQ. End a text message's text with ^Z. What may cost money or change something is asked about first.",
               command, 2);
    gui_cell(ctx);
    typed = nk_edit_string_zero_terminated(ctx, (nk_flags)NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, m->cmd, (int)sizeof m->cmd, nk_filter_default);
    gui_cell(ctx);
    if ((gui_button(ctx, "Send", ready && m->cmd[0]) || ((typed & NK_EDIT_COMMITED) && ready)) && m->cmd[0]) {
        send(a, m->cmd, 0);
        m->cmd[0] = 0;
    }
}
