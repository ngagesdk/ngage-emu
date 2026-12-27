/* ngage-emu-gui: the battery model's part of the Voltages tab (battery.h). */
#include "app.h"

/* What draws how much: the service manuals, at 3.6 V. The call is one at
 * full power, for the RH-29 with its light off. */
typedef struct Load
{
    const char *name;
    int ma;
} Load;

static const Load loads_nem4[] = {
    { "As busy as the phone is", -1 },
    { "Idle, 5 mA", 5 },
    { "FM radio, 25 mA", 25 },
    { "MP3 playback, 80 mA", 80 },
    { "Call, 350 mA", 350 },
    { "Another current", 0 },
};

static const Load loads_rh29[] = {
    { "As busy as the phone is", -1 },
    { "Idle, 90 mA", 90 },
    { "Call, 250 mA", 250 },
    { "Another current", 0 },
};

/* The model as it is, or as the next start gets it. */
static void battery_now(const GuiApp *a, NgBattery *b)
{
    if (gui_live(a) && a->client.have_battery) {
        *b = a->client.battery;
        return;
    }
    SDL_zerop(b);
    b->on = a->opt.battery;
    b->charge = a->opt.battery_charge / 100.0;
    b->capacity_mah = a->opt.battery_mah ? a->opt.battery_mah : gui_client_model(&a->client)->battery_mah;
    b->load_auto = a->opt.battery_load < 0;
    b->load_ma = b->load_auto ? NG_BATTERY_IDLE_MA : a->opt.battery_load;
    b->speed = a->opt.battery_speed;
    b->charger = a->opt.charger;
    b->charger_mv = a->opt.charger_mv;
    b->charger_ma = a->opt.charger_ma;
}

int gui_battery_on(const GuiApp *a)
{
    NgBattery b;
    battery_now(a, &b);
    return b.on;
}

void gui_battery_keep(GuiApp *a)
{
    NgBattery b;
    battery_now(a, &b);
    a->opt.battery = b.on;
    if (b.on) {
        a->opt.battery_charge = (int)(b.charge * 100.0 + 0.5);
        a->opt.battery_mah = (int)b.capacity_mah == gui_client_model(&a->client)->battery_mah ? 0 : (int)b.capacity_mah;
        a->opt.battery_load = b.load_auto ? -1 : (int)(b.load_ma + 0.5);
        a->opt.battery_speed = b.speed;
        a->opt.charger = b.charger;
        a->opt.charger_mv = (int)(b.charger_mv + 0.5);
        a->opt.charger_ma = (int)(b.charger_ma + 0.5);
    }
}

/* One setting: to the running phone, or for the next start. */
static void set(GuiApp *a, const char *name, int *option, int value)
{
    char s[48];
    if (!gui_live(a)) {
        *option = value;
        return;
    }
    if (value < 0) {
        SDL_snprintf(s, sizeof s, "%s auto", name);
    } else {
        SDL_snprintf(s, sizeof s, "%s %d", name, value);
    }
    gui_client_battery(&a->client, s);
}

static void set_charger(GuiApp *a, int on)
{
    if (gui_live(a)) {
        gui_client_battery(&a->client, on ? "charger on" : "charger off");
    } else {
        a->opt.charger = on;
    }
}

static void set_volts(GuiApp *a, int mv)
{
    char s[32];
    if (gui_live(a)) {
        SDL_snprintf(s, sizeof s, "volts %d.%03d", mv / 1000, mv % 1000);
        gui_client_battery(&a->client, s);
    } else {
        a->opt.charger_mv = mv;
    }
}

static void switch_model(GuiApp *a, int on)
{
    char s[NG_BATTERY_TEXT];
    if (!gui_live(a)) {
        a->opt.battery = on;
    } else {
        gui_client_battery(&a->client, on ? gui_battery_text(&a->opt, s, (int)sizeof s) : "off");
    }
}

static void state(GuiApp *a, const NgBattery *b)
{
    struct nk_context *ctx = a->ctx;
    char left[48] = "", s[160];
    const double net = b->load_ma - b->charging_ma;
    if (!gui_live(a)) {
        gui_note(ctx, "The next start has this battery.", gui_color(GUI_MUTED));
        return;
    }
    if (b->charging_ma > 0.0) {
        SDL_snprintf(left, sizeof left, ", %d mA from the charger", (int)(b->charging_ma + 0.5));
    } else if (b->charger) {
        SDL_strlcpy(left, ", not charging now", sizeof left);
    } else if (net > 0.0) {
        int min = (int)(b->charge * b->capacity_mah / net * 60.0 / b->speed);
        SDL_snprintf(left, sizeof left, ", %d h %02d min left at this current", min / 60, min % 60);
    }
    /* whole numbers: Nuklear's and SDL's printing lose digits with %.0f */
    SDL_snprintf(s, sizeof s, "%d mAh, %d mV under %d mA (%d mV without a load)%s",
                 (int)(b->charge * b->capacity_mah + 0.5), (int)(b->mv + 0.5), (int)(b->load_ma + 0.5),
                 (int)(b->open_mv + 0.5), left);
    gui_note(ctx, s, gui_color(GUI_TEXT));
}

void gui_battery_view(GuiApp *a)
{
    struct nk_context *ctx = a->ctx;
    static const GuiCell charge[] = { { 100, GUI_GROW }, { 130, 0 } };
    GuiCell plug[] = { { 0, 0 }, { 116, 160 }, { 160, 200 } };
    NgBattery b;
    struct nk_rect where;
    nk_bool on;
    int was, v, i, chosen;
    const NgModel *model = gui_client_model(&a->client);
    const Load *loads = model->id == NG_MODEL_RH29 ? loads_rh29 : loads_nem4;
    const int count = model->id == NG_MODEL_RH29 ? (int)SDL_arraysize(loads_rh29) : (int)SDL_arraysize(loads_nem4);
    const char *names[SDL_arraysize(loads_nem4)];
    char label[48];
    battery_now(a, &b);
    nk_layout_row_dynamic(ctx, 26, 1);
    where = nk_widget_bounds(ctx);
    on = b.on != 0;
    SDL_snprintf(label, sizeof label, "Model a Nokia %s that runs down", model->battery);
    if (nk_checkbox_label(ctx, label, &on)) {
        switch_model(a, on);
    }
    gui_hint(ctx, where,
             "The voltage then follows from the charge and the current. Its curve is measured on another lithium-ion cell: none is published for Nokia's.");
    if (!b.on) {
        return;
    }
    gui_fields(ctx, "Charge",
               "What is left in it. Moving this changes the voltage at once. The phone's own meter follows late or not at all: its firmware does not expect a jump.",
               charge, 2);
    was = v = (int)(b.charge * 100.0 + 0.5);
    gui_cell(ctx);
    nk_slider_int(ctx, 0, &v, 100, 1);
    gui_cell(ctx);
    nk_property_int(ctx, "#Percent", 0, &v, 100, 1, 1.0f);
    if (v != was) {
        set(a, "charge", &a->opt.battery_charge, v);
    }
    if (gui_live(a)) {
        gui_row(ctx, "", NULL);
        where = nk_widget_bounds(ctx);
        if (gui_button(ctx, "Restart the phone with this charge", 1)) {
            gui_client_fault(&a->client, "power cycle");
        }
        gui_hint(ctx, where, "Takes the battery out and puts it in again, so that the meter shows this charge right after the start. As with any fault, what the phone saves in this run is then not kept, unless you chose to keep the damage.");
    }
    gui_row_short(ctx, "Capacity", "A BL-5C has 1020 mAh, the one sold with the first N-Gage had 850, and the N-Gage QD's BL-6C has 1070.");
    was = v = (int)b.capacity_mah;
    nk_property_int(ctx, "#mAh", 100, &v, 5000, 10, 2.0f);
    if (v != was) {
        set(a, "capacity", &a->opt.battery_mah, v);
    }
    gui_row(ctx, "Current drawn",
            "The service manual's figures for the phone. As busy as it is: between 5 mA idle and 120 mA (both the N-Gage's) with the processor busy; sound, radio and light are not told apart.");
    was = b.load_auto ? -1 : (int)(b.load_ma + 0.5);
    chosen = count - 1;
    for (i = 0; i < count; i++) {
        names[i] = loads[i].name;
        if (loads[i].ma == was && i < count - 1) {
            chosen = i;
        }
    }
    i = nk_combo(ctx, names, count, chosen, 24, nk_vec2(nk_widget_width(ctx), 200));
    if (i != chosen) {
        set(a, "load", &a->opt.battery_load, i == count - 1 ? 200 : loads[i].ma);
    } else if (chosen == count - 1) {
        gui_row_short(ctx, "", NULL);
        v = was;
        nk_property_int(ctx, "#mA", 0, &v, 2000, 10, 2.0f);
        if (v != was) {
            set(a, "load", &a->opt.battery_load, v);
        }
    }
    gui_row_short(ctx, "Speed", "The battery runs down and charges this many times as fast as the phone, so that an evening passes in minutes.");
    was = v = b.speed;
    nk_property_int(ctx, "#times as fast", 1, &v, 1000, 1, 1.0f);
    if (v != was) {
        set(a, "speed", &a->opt.battery_speed, v);
    }
    plug[0] = gui_fit_check(ctx, "Charger plugged in");
    gui_flow(ctx, GUI_ROW_H, plug, 3);
    where = gui_cell(ctx);
    on = b.charger != 0;
    if (nk_checkbox_label(ctx, "Charger plugged in", &on)) {
        set_charger(a, on);
    }
    gui_hint(ctx, where,
             "The phone's own firmware decides whether and how it charges. The original charger gives 5.7 V and 800 mA; the phone takes 5.3 to 9.5 V and 200 to 900 mA.");
    gui_cell(ctx);
    was = v = (int)(b.charger_mv + 0.5);
    nk_property_int(ctx, "#mV", 0, &v, 20000, 100, 10.0f);
    if (v != was) {
        set_volts(a, v);
    }
    gui_cell(ctx);
    was = v = (int)(b.charger_ma + 0.5);
    nk_property_int(ctx, "#mA, at most", 0, &v, 2000, 10, 2.0f);
    if (v != was) {
        set(a, "limit", &a->opt.charger_ma, v);
    }
    state(a, &b);
}
