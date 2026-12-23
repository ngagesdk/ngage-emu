/* ngage-emu-gui: the connections tab. What it shows are the settings
 * ngage-emu keeps in its data directory; it changes them, and looks for
 * modems and controllers, with ngage-emu's own commands (ngage-emu modem
 * and so on), so that both know the same values. */
#include "app.h"

#define ROW_H 26.0f

enum
{
    MODEM_AUTO,
    MODEM_OFF,
    MODEM_PORT
};

enum
{
    BT_OFF,
    BT_WSL,
    BT_USB,
    BT_OTHER,
    BT_MODULE
};

/* ---- the kept settings ---- */

/* The first line of a file in the data directory; empty if there is none. */
static void kept(const GuiApp *a, const char *file, char *out, size_t cap)
{
    const char *env = SDL_getenv("NGAGE_EMU_DATA");
    char *dir = a->opt.data_dir[0] ? SDL_strdup(a->opt.data_dir) : env && *env ? SDL_strdup(env)
                                                                               : SDL_GetPrefPath("", "ngage-emu");
    char *path = NULL, *text = NULL;
    size_t i;
    if (dir) {
        SDL_asprintf(&path, "%s/%s", dir, file);
    }
    if (path) {
        text = (char *)SDL_LoadFile(path, NULL);
    }
    SDL_strlcpy(out, text ? text : "", cap);
    for (i = 0; out[i] && out[i] != '\r' && out[i] != '\n'; i++) {
    }
    out[i] = 0;
    SDL_free(text);
    SDL_free(path);
    SDL_free(dir);
}

static void load(GuiApp *a)
{
    GuiConn *c = &a->conn;
    char s[128], *random;
    kept(a, "MODEM.txt", s, sizeof s);
    c->modem = !s[0] || !SDL_strcasecmp(s, "auto") ? MODEM_AUTO : SDL_strcasecmp(s, "off") ? MODEM_PORT
                                                                                           : MODEM_OFF;
    if (c->modem == MODEM_PORT) {
        SDL_strlcpy(c->modem_port, s, sizeof c->modem_port);
    }
    kept(a, "BLUETOOTH.txt", s, sizeof s);
    if (!s[0] || !SDL_strcasecmp(s, "off")) {
        c->bt = BT_OFF;
    } else if (!SDL_strcasecmp(s, "module")) {
        c->bt = BT_MODULE;
    } else if (!SDL_strcasecmp(s, "wsl")) {
        c->bt = BT_WSL;
    } else if (!SDL_strcasecmp(s, "usb")) {
        c->bt = BT_USB;
    } else {
        c->bt = BT_OTHER;
        SDL_strlcpy(c->bt_where, s, sizeof c->bt_where);
    }
    kept(a, "NETWORK.txt", s, sizeof s);
    c->network = !SDL_strcasecmp(s, "on");
    kept(a, "BTADDR.txt", s, sizeof s);
    random = SDL_strchr(s, ' ');
    c->bt_random = random != NULL;
    if (random) {
        *random = 0;
    }
    SDL_strlcpy(c->bt_addr, s, sizeof c->bt_addr);
    kept(a, "IMEI.txt", c->imei, sizeof c->imei);
    kept(a, "CID.txt", c->cid, sizeof c->cid);
    SDL_strlcpy(c->loaded_dir, a->opt.data_dir, sizeof c->loaded_dir);
    c->loaded = 1;
}

/* ---- ngage-emu's commands ---- */

/* Runs "ngage-emu command [value]"; its output comes to the tab. */
static void command(GuiApp *a, const char *name, const char *value)
{
    GuiConn *c = &a->conn;
    char *args[4];
    if (c->tool) {
        return;
    }
    if (!a->opt.emulator[0] || !SDL_GetPathInfo(a->opt.emulator, NULL)) {
        gui_say(a, 1, "Choose the ngage-emu program under Launch, Files");
        return;
    }
    args[0] = a->opt.emulator;
    args[1] = (char *)name;
    args[2] = value && value[0] ? (char *)value : NULL;
    args[3] = NULL;
    c->out[0] = 0;
    c->tool = gui_spawn(a, args, 0);
    if (!c->tool) {
        gui_say(a, 1, "Cannot start ngage-emu: %s", SDL_GetError());
        return;
    }
    SDL_snprintf(c->doing, sizeof c->doing, "ngage-emu %s%s%s", name, args[2] ? " " : "", args[2] ? args[2] : "");
    c->saving = args[2] != NULL;
    gui_say(a, 0, "Running %s", c->doing);
}

static void take_output(GuiConn *c)
{
    char buf[1024];
    size_t n, i, len = SDL_strlen(c->out);
    SDL_IOStream *out = SDL_GetProcessOutput(c->tool);
    while (out && (n = SDL_ReadIO(out, buf, sizeof buf)) > 0) {
        for (i = 0; i < n && len + 1 < sizeof c->out; i++) {
            if (buf[i] != '\r' && buf[i]) {
                c->out[len++] = buf[i];
            }
        }
        c->out[len] = 0;
    }
}

void gui_conn_poll(GuiApp *a)
{
    GuiConn *c = &a->conn;
    int code = 0;
    if (!c->tool) {
        return;
    }
    take_output(c);
    if (!SDL_WaitProcess(c->tool, false, &code)) {
        return;
    }
    take_output(c);
    SDL_DestroyProcess(c->tool);
    c->tool = NULL;
    /* "none found" is an exit code of 1 too: the text says which. */
    if (c->saving) {
        gui_say(a, code != 0, code ? "%s: see its answer" : "Kept, for every start from now on (%s)", c->doing);
        load(a);
    } else {
        gui_say(a, 0, "%s has ended", c->doing);
    }
}

void gui_conn_close(GuiApp *a)
{
    if (a->conn.tool) {
        SDL_KillProcess(a->conn.tool, true);
        SDL_DestroyProcess(a->conn.tool);
        a->conn.tool = NULL;
    }
}

/* ---- the tab ---- */

/* A label, a field, and one or two buttons' room. */
static void row(struct nk_context *ctx, const char *label, const char *hint, int buttons)
{
    struct nk_rect where;
    int i;
    nk_layout_row_template_begin(ctx, ROW_H);
    nk_layout_row_template_push_static(ctx, 170);
    nk_layout_row_template_push_dynamic(ctx);
    for (i = 0; i < buttons; i++) {
        nk_layout_row_template_push_static(ctx, 110);
    }
    nk_layout_row_template_end(ctx);
    where = nk_widget_bounds(ctx);
    nk_label(ctx, label, NK_TEXT_LEFT);
    gui_hint(ctx, where, hint);
}

static void edit(struct nk_context *ctx, char *text, size_t cap)
{
    nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, text, (int)cap, nk_filter_default);
}

static void choice(struct nk_context *ctx, const char *const *items, int n, int *chosen)
{
    *chosen = nk_combo(ctx, items, n, *chosen, 24, nk_vec2(nk_widget_width(ctx), 200));
}

static void modem(GuiApp *a, int ready)
{
    static const char *const where[] = { "Look on USB serial ports at each start", "Never look", "On this port" };
    struct nk_context *ctx = a->ctx;
    GuiConn *c = &a->conn;
    row(ctx, "GSM modem",
        "A modem, such as a SIM800C board, gives the phone its IMEI. It is not used for anything else yet: the phone's "
        "network stays the simulated one.",
        2);
    choice(ctx, where, (int)SDL_arraysize(where), &c->modem);
    if (gui_button(ctx, "Keep", ready && (c->modem != MODEM_PORT || c->modem_port[0]))) {
        command(a, "modem", c->modem == MODEM_AUTO ? "auto" : c->modem == MODEM_OFF ? "off"
                                                                                    : c->modem_port);
    }
    if (gui_button(ctx, "Look now", ready && !a->modem.tool)) {
        command(a, "modem", NULL);
    }
    if (c->modem == MODEM_PORT) {
        gui_row(ctx, "Port", "Such as COM5 or /dev/ttyUSB0. Look now lists them.");
        edit(ctx, c->modem_port, sizeof c->modem_port);
    }
}

static void bluetooth(GuiApp *a, int ready)
{
    static const char *const kinds[] = { "Off: a stand-in without radio", "This PC's own adapter, through WSL (Windows)",
                                         "The first USB adapter bound to WinUSB (Windows)", "Another controller",
                                         "The module's own firmware, without radio" };
    static const char *const names[] = { "off", "wsl", "usb", NULL, "module" };
    static const char *const addrs[] = { "The same at each start", "A new one at each start" };
    struct nk_context *ctx = a->ctx;
    GuiConn *c = &a->conn;
    row(ctx, "Controller", "What the phone's Bluetooth uses. The PC's own adapter is lent to the phone: Windows has no Bluetooth meanwhile.", 2);
    choice(ctx, kinds, (int)SDL_arraysize(kinds), &c->bt);
    if (gui_button(ctx, "Keep", ready && (c->bt != BT_OTHER || c->bt_where[0]))) {
        if (c->bt == BT_MODULE && c->bt_file[0]) {
            char s[GUI_PATH + 8];
            SDL_snprintf(s, sizeof s, "module:%s", c->bt_file);
            command(a, "bluetooth", s);
        } else {
            command(a, "bluetooth", c->bt == BT_OTHER ? c->bt_where : names[c->bt]);
        }
    }
    if (gui_button(ctx, "List them", ready)) {
        command(a, "bluetooth", NULL);
    }
    if (c->bt == BT_OTHER) {
        gui_row(ctx, "Which", "usb:VVVV:PPPP, wsl:BUSID, hci0 (Linux) or tcp:HOST:PORT");
        edit(ctx, c->bt_where, sizeof c->bt_where);
    } else if (c->bt == BT_MODULE) {
        row(ctx, "Firmware from", "The phone's MCU file, such as nem440.3c1. Only needed once; empty: the kept one.", 1);
        edit(ctx, c->bt_file, sizeof c->bt_file);
        if (nk_button_label(ctx, "Browse")) {
            gui_browse(a, c->bt_file, GUI_BROWSE_OPEN);
        }
    }
    row(ctx, "Phone's address", "12 hex digits. Do not use a real phone's. A host controller keeps its own address.", 1);
    edit(ctx, c->bt_addr, sizeof c->bt_addr);
    if (gui_button(ctx, "Keep", ready && c->bt_addr[0])) {
        command(a, "btaddr", c->bt_addr);
    }
    row(ctx, "Address is", "The address above, or one made up at each start.", 1);
    choice(ctx, addrs, 2, &c->bt_random);
    if (gui_button(ctx, "Keep", ready)) {
        command(a, "btaddr", c->bt_random ? "random" : "fixed");
    }
}

static void network(GuiApp *a, int ready)
{
    static const char *const states[] = { "Off: the phone connects, but reaches nothing",
                                          "On: this computer's network and the Internet" };
    struct nk_context *ctx = a->ctx;
    GuiConn *c = &a->conn;
    row(ctx, "Data connection",
        "What the phone's GPRS reaches. When on, programs on the phone reach whatever this computer can, its local network too.", 1);
    choice(ctx, states, 2, &c->network);
    if (gui_button(ctx, "Keep", ready)) {
        command(a, "network", c->network ? "on" : "off");
    }
}

static void identity(GuiApp *a, int ready)
{
    struct nk_context *ctx = a->ctx;
    GuiConn *c = &a->conn;
    row(ctx, "IMEI", "15 digits; with 14, the check digit is added. Empty: none is kept, and a built-in one is used. A modem that is found comes first.", 1);
    edit(ctx, c->imei, sizeof c->imei);
    if (gui_button(ctx, "Keep", ready && c->imei[0])) {
        command(a, "imei", c->imei);
    }
    row(ctx, "Card id (CID)", "32 hex digits. Empty: none is kept, and a built-in one is used.", 1);
    edit(ctx, c->cid, sizeof c->cid);
    if (gui_button(ctx, "Keep", ready && c->cid[0])) {
        command(a, "cid", c->cid);
    }
}

/* The options for one run come before what is kept. */
static int overridden(const GuiOptions *o)
{
    return o->modem[0] || o->bluetooth[0] || o->network != GUI_NET_KEPT || o->imei[0] || o->cid[0];
}

void gui_conn_tab(GuiApp *a, float height)
{
    struct nk_context *ctx = a->ctx;
    GuiConn *c = &a->conn;
    const int ready = !c->tool && !a->process;
    if (!c->tool && (!c->loaded || SDL_strcmp(c->loaded_dir, a->opt.data_dir) != 0)) {
        load(a);
    }
    nk_layout_row_dynamic(ctx, height, 1);
    if (!nk_group_begin(ctx, "connections", 0)) {
        return;
    }
    nk_layout_row_dynamic(ctx, ROW_H, 1);
    nk_label(ctx,
             a->process ? "The phone is running: stop it to change these"
                        : "Kept for every start. Keep stores a line; it counts from the next start on",
             NK_TEXT_LEFT);
    if (overridden(&a->opt)) {
        nk_label_colored(ctx, "Launch, Phone has other values for the next run; they come first", NK_TEXT_LEFT,
                         gui_color(GUI_WARNING));
    }
    if (gui_section(ctx, "GSM modem", NK_MAXIMIZED)) {
        modem(a, ready);
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Bluetooth", NK_MAXIMIZED)) {
        bluetooth(a, ready);
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Network", NK_MAXIMIZED)) {
        network(a, ready);
        nk_tree_pop(ctx);
    }
    if (gui_section(ctx, "Phone and card identity", NK_MAXIMIZED)) {
        identity(a, ready);
        nk_tree_pop(ctx);
    }
    if (c->doing[0]) {
        nk_layout_row_dynamic(ctx, ROW_H, 1);
        nk_labelf(ctx, NK_TEXT_LEFT, "%s%s", c->doing, c->tool ? " ..." : "");
        nk_layout_row_dynamic(ctx, 170, 1);
        nk_edit_string_zero_terminated(ctx, NK_EDIT_BOX | NK_EDIT_READ_ONLY | NK_EDIT_SELECTABLE | NK_EDIT_CLIPBOARD, c->out,
                                       (int)sizeof c->out, nk_filter_default);
    }
    nk_group_end(ctx);
}
