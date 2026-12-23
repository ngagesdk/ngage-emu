/* ngage-emu-gui: the modem tab, a console for a real GSM modem. It runs
 * "ngage-emu modem console", which has the serial port. */
#include "app.h"
#include "atcmd.h"

#define ROW_H 26.0f

void gui_modem_close(GuiApp *a)
{
    GuiModem *m = &a->modem;
    if (m->tool) {
        SDL_KillProcess(m->tool, true);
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
    char *args[5];
    if (!a->opt.emulator[0] || !SDL_GetPathInfo(a->opt.emulator, NULL)) {
        gui_say(a, 1, "Choose the ngage-emu program under Launch, Files");
        return;
    }
    args[0] = a->opt.emulator;
    args[1] = "modem";
    args[2] = "console";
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

static void ready_made(GuiApp *a, int ready)
{
    static const char *const names[] = { "Who is it", "SIM card", "Signal", "Registered", "Operator", "Supply" };
    static const char *const cmds[] = { "ATI", "AT+CPIN?", "AT+CSQ", "AT+CREG?", "AT+COPS?", "AT+CBC" };
    struct nk_context *ctx = a->ctx;
    int i;
    nk_layout_row_dynamic(ctx, ROW_H, (int)SDL_arraysize(names));
    for (i = 0; i < (int)SDL_arraysize(names); i++) {
        struct nk_rect where = nk_widget_bounds(ctx);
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

void gui_modem_tab(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    GuiModem *m = &a->modem;
    const float gap = ctx->style.window.spacing.y;
    const int on = m->tool != NULL, ready = on && !m->ask[0];
    nk_flags typed;
    struct nk_rect where;
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 170);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 110);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, "Serial port", NK_TEXT_LEFT);
    gui_hint(ctx, where, "Such as COM5 or /dev/ttyUSB0. Empty: where the Connections tab says to look.");
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, m->port, (int)sizeof m->port, nk_filter_default);
    where = nk_widget_bounds(ctx);
    if (gui_button(ctx, on ? "Disconnect" : "Connect", 1)) {
        if (on) {
            gui_modem_close(a);
        } else {
            start(a);
        }
    }
    gui_hint(ctx, where, on ? "Lets go of the serial port." : "Asks the modem who it is, then takes commands.");
    if (gui_button(ctx, "Copy all", m->log.n > 0)) {
        gui_log_copy(&m->log);
    }
    if (gui_button(ctx, "Clear", m->log.n > 0)) {
        gui_log_clear(&m->log);
    }
    gui_log_view(a, "modem", &m->log, &m->shown, 1, line_color, height - 3.0f * ROW_H - 3.0f * gap);
    ready_made(a, ready);
    nk_layout_row_template_begin(ctx, ROW_H);
    if (m->ask[0]) {
        nk_layout_row_template_push_dynamic(ctx);
        nk_layout_row_template_push_static(ctx, 100);
        nk_layout_row_template_push_static(ctx, 100);
        nk_layout_row_template_end(ctx);
        nk_labelf_colored(ctx, NK_TEXT_LEFT, gui_color(GUI_WARNING), "This may cost money or change the modem or its SIM card: %s", m->ask);
        if (nk_button_label(ctx, "Send it")) {
            send(a, m->ask, 1);
            m->ask[0] = 0;
        }
        if (nk_button_label(ctx, "Do not")) {
            m->ask[0] = 0;
        }
        return;
    }
    nk_layout_row_template_push_static(ctx, 170);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, "Command", NK_TEXT_LEFT);
    gui_hint(ctx, where,
             "Such as AT+CSQ. End a text message's text with ^Z. What may cost money or change something is asked about first.");
    typed = nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, m->cmd, (int)sizeof m->cmd, nk_filter_default);
    if ((gui_button(ctx, "Send", ready && m->cmd[0]) || ((typed & NK_EDIT_COMMITED) && ready)) && m->cmd[0]) {
        send(a, m->cmd, 0);
        m->cmd[0] = 0;
    }
}
