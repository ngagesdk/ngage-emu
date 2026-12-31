#include "battery.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TICK_HZ    32768.0
#define STEP_TICKS 8192u /* a quarter of a second */

/* The measured cell: Chen and Rincon-Mora, "Accurate Electrical Battery
 * Model Capable of Predicting Runtime and I-V Performance", IEEE Trans.
 * Energy Conversion 21 (2006), equations 2 to 7: TCL PL-383562, 850 mAh, at
 * room temperature, charged to 4.1 V. x below is that cell's charge, 1 at
 * 4.1 V. A BL-5C is charged to 4.2 V, which its curve reaches when followed
 * on to x = 1.095 [HYP]. */
#define CELL_MAH    850.0
#define CELL_FULL_X 1.095

/* The part that follows the current at once: Nokia gives 130 to 150 mOhm
 * for a BL-5C; [HYP] a BL-6C is the same. The two slow parts are the cell's, and smaller in the same
 * measure as the capacity is larger [HYP]. */
#define PACK_OHM   0.140
#define SLOW_S_OHM 0.04669
#define SLOW_L_OHM 0.04984
#define SLOW_S_SEC 32.85 /* 0.04669 Ohm x 703.6 F */
#define SLOW_L_SEC 223.0 /* 0.04984 Ohm x 4475 F */

/* ENOS's conversion of the reading and of the current sensor's, turned
 * round (docs/HARDWARE.md). */
#define ADC_MV_AT_0    2562.0
#define ADC_MV_STEP    2.6278
#define ZOCUS_RANGE_MA 2200.0
#define VCHAR_MV_STEP  15.6396
#define ICHAR_MA_STEP  1.41736

/* [HYP] What is between charger and battery with the switch closed: its
 * cable, the switch and the sense resistor. It decides only what a charger
 * whose voltage is close to the battery's can still give. */
#define CHARGE_OHM 0.4

/* [HYP] Past full the cell takes this much more; its protection circuit,
 * not modelled, would cut it off about there. */
#define OVERFULL 1.05

/* e^-x for x >= 0: no libm in the core, and the same on every host. */
static double decay(double x)
{
    double term = 1.0, sum = 1.0;
    int k;
    if (x > 700.0) {
        return 0.0;
    }
    x /= 1024.0;
    for (k = 1; k < 10; k++) {
        term *= -x / k;
        sum += term;
    }
    for (k = 0; k < 10; k++) {
        sum *= sum;
    }
    return sum;
}

static double open_volts(double charge)
{
    double x = charge * CELL_FULL_X;
    return -1.031 * decay(35.0 * x) + 3.685 + 0.2156 * x - 0.1178 * x * x + 0.3201 * x * x * x;
}

static u16 raw_of(double value, double step)
{
    double raw = value / step + 0.5;
    if (raw < 0.0) {
        return 0;
    }
    return raw > (double)NG_ADC_MAX ? (u16)NG_ADC_MAX : (u16)raw;
}

u16 ng_battery_raw(double mv) { return raw_of(mv - ADC_MV_AT_0, ADC_MV_STEP); }

int ng_battery_channel(unsigned channel)
{
    return channel == NG_ADC_VBAT || channel == NG_ADC_VCHAR || channel == NG_ADC_ICHAR;
}

/* The terminals now, and what the phone reads of them. */
static void settle(NgBattery *b, NgSense *sense)
{
    double x = b->charge * CELL_FULL_X;
    double ohm = PACK_OHM + 0.1562 * decay(24.37 * x) * CELL_MAH / b->capacity_mah;
    double v = open_volts(b->charge), rest = (v - b->slow_s - b->slow_l) * 1000.0;
    double part = b->charger ? (double)b->closed / NG_CHARGE_ON : 0.0, full = 0.0, at_charger, sample;
    NgSense fixed;
    if (part > 0.0) {
        /* mV and Ohm give mA: what the voltages allow, up to its limit */
        full = (b->charger_mv - rest + b->load_ma * ohm) / (CHARGE_OHM + ohm);
        full = full < 0.0 ? 0.0 : full > b->charger_ma ? b->charger_ma
                                                       : full;
    }
    b->charging_ma = full * part;
    b->open_mv = v * 1000.0;
    b->mv = rest - (b->load_ma - b->charging_ma) * ohm;
    if (b->mv < 0.0) {
        b->mv = 0.0;
    }
    sense->charger = b->charger;
    sense->adc[NG_ADC_VBAT] = ng_battery_raw(b->mv);
    ng_asic_sense_defaults(&fixed, sense->model);
    sense->adc[NG_ADC_VCHAR] = fixed.adc[NG_ADC_VCHAR];
    sense->adc[NG_ADC_ICHAR] = fixed.adc[NG_ADC_ICHAR];
    if (b->charger) {
        u16 current = raw_of(b->charging_ma, ICHAR_MA_STEP);
        at_charger = full < b->charger_ma ? b->charger_mv : b->mv + full * CHARGE_OHM;
        sense->adc[NG_ADC_VCHAR] = raw_of(at_charger * part + b->charger_mv * (1.0 - part), VCHAR_MV_STEP);
        if (current > fixed.adc[NG_ADC_ICHAR]) { /* [HYP] what it reads without one is its least */
            sense->adc[NG_ADC_ICHAR] = current;
        }
    }
    /* the sensor's sample is signed; 0 would be an error to ENOS */
    sample = ((b->load_ma - b->charging_ma) / ZOCUS_RANGE_MA + 0.5) * sense->zocus_ref + 0.5;
    sense->zocus_sample = (u16)(sample < 1.0 ? 1.0 : sample);
}

void ng_battery_init(NgBattery *b, const NgModel *model)
{
    memset(b, 0, sizeof *b);
    b->charge = 1.0;
    b->capacity_mah = model->battery_mah;
    b->load_auto = 1;
    b->load_ma = NG_BATTERY_WAIT_MA;
    b->speed = 1;
    b->charger_mv = NG_CHARGER_MV;
    b->charger_ma = NG_CHARGER_MA;
}

/* [DEV] What the light adds: 196, 174, 164 and 144 mA in all at the levels 15,
 * 12, 10 and 8, against 48 without it. [HYP] In between and below in proportion. */
static double light_ma(unsigned level)
{
    static const struct
    {
        unsigned level;
        double ma;
    } at[] = { { 0, 0.0 }, { 8, 96.0 }, { 10, 116.0 }, { 12, 126.0 }, { 15, 148.0 } };
    unsigned i = 1;
    level = level > 15u ? 15u : level;
    while (level > at[i].level) {
        i++;
    }
    return at[i - 1].ma + (at[i].ma - at[i - 1].ma) * (level - at[i - 1].level) / (at[i].level - at[i - 1].level);
}

static double load_estimate(const NgPowerUse *was, const NgPowerUse *use)
{
    double deep = (double)(use->deep - was->deep) / (double)(use->ticks - was->ticks);
    double idle = (double)(use->idle - was->idle) / (double)(use->cycles - was->cycles);
    idle = idle > 1.0 ? 1.0 : idle;
    deep = deep > idle ? idle : deep;
    return NG_BATTERY_DEEP_MA * deep + NG_BATTERY_WAIT_MA * (idle - deep) + NG_BATTERY_BUSY_MA * (1.0 - idle) +
           light_ma(use->light);
}

void ng_battery_advance(NgBattery *b, NgSense *sense, const NgPowerUse *use)
{
    double x, sec, ma, amps, ohm_s, ohm_l;
    if (!b->on) {
        return;
    }
    if (use->ticks < b->seen.ticks || use->cycles < b->seen.cycles || use->idle < b->seen.idle ||
        use->deep < b->seen.deep) { /* the phone has started again */
        b->seen = *use;
    }
    /* the switch's pulses are seen as they come */
    if (use->ticks - b->seen.ticks < STEP_TICKS && sense->charge_switch == b->closed) {
        return;
    }
    sec = (double)(use->ticks - b->seen.ticks) / TICK_HZ * b->speed;
    if (b->load_auto && use->cycles > b->seen.cycles && use->ticks > b->seen.ticks) {
        b->load_ma = load_estimate(&b->seen, use);
    }
    b->seen = *use;
    ma = b->load_ma - b->charging_ma;
    amps = ma / 1000.0;
    b->charge -= ma * sec / 3600.0 / b->capacity_mah;
    if (b->charge < 0.0) {
        b->charge = 0.0;
    } else if (b->charge > OVERFULL) {
        b->charge = OVERFULL;
    }
    x = b->charge * CELL_FULL_X;
    ohm_s = (SLOW_S_OHM + 0.3208 * decay(29.14 * x)) * CELL_MAH / b->capacity_mah;
    ohm_l = (SLOW_L_OHM + 6.603 * decay(155.2 * x)) * CELL_MAH / b->capacity_mah;
    b->slow_s += (amps * ohm_s - b->slow_s) * (1.0 - decay(sec / SLOW_S_SEC));
    b->slow_l += (amps * ohm_l - b->slow_l) * (1.0 - decay(sec / SLOW_L_SEC));
    b->closed = sense->charge_switch;
    settle(b, sense);
}

/* ---- the text ---- */

/* Digits, for a charge also a point and more digits. */
static int number(const char *s, int whole, double low, double most, double *out)
{
    size_t len = strlen(s), digits = strspn(s, "0123456789"), more = 0;
    double v = 0.0, unit = 1.0;
    size_t i;
    if (!whole && s[digits] == '.') {
        more = strspn(s + digits + 1, "0123456789");
    }
    if (!digits || len > 9 || len != digits + (more ? more + 1u : 0u)) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        if (s[i] == '.') {
            continue;
        }
        if (i < digits) {
            v = v * 10.0 + (s[i] - '0');
        } else {
            unit /= 10.0;
            v += unit * (s[i] - '0');
        }
    }
    if (v < low || v > most) {
        return 0;
    }
    *out = v;
    return 1;
}

static const char *set_pair(NgBattery *b, const char *name, const char *value)
{
    double v;
    if (!strcmp(name, "charge")) {
        if (!number(value, 0, 0.0, 100.0, &v)) {
            return "charge: give 0-100 %";
        }
        b->charge = v / 100.0;
        b->slow_s = b->slow_l = 0.0; /* another battery, one that has rested */
    } else if (!strcmp(name, "capacity")) {
        if (!number(value, 1, 100.0, 5000.0, &v)) {
            return "capacity: give 100-5000 mAh";
        }
        b->capacity_mah = v;
    } else if (!strcmp(name, "load")) {
        b->load_auto = !strcmp(value, "auto");
        if (!b->load_auto) {
            if (!number(value, 1, 0.0, 2000.0, &v)) {
                return "load: give 0-2000 mA, or auto";
            }
            b->load_ma = v;
        }
    } else if (!strcmp(name, "speed")) {
        if (!number(value, 1, 1.0, 1000.0, &v)) {
            return "speed: give 1-1000";
        }
        b->speed = (int)v;
    } else if (!strcmp(name, "charger")) {
        if (strcmp(value, "on") && strcmp(value, "off")) {
            return "charger: give on or off";
        }
        b->charger = !strcmp(value, "on");
    } else if (!strcmp(name, "volts")) {
        if (!number(value, 0, 0.0, 20.0, &v)) {
            return "volts: give 0-20 V, the charger's";
        }
        b->charger_mv = v * 1000.0;
    } else if (!strcmp(name, "limit")) {
        if (!number(value, 1, 0.0, 2000.0, &v)) {
            return "limit: give 0-2000 mA, the charger's";
        }
        b->charger_ma = v;
    } else {
        return "give charge, capacity, load, speed, charger, volts or limit with a value, or off";
    }
    return NULL;
}

int ng_battery_set(NgBattery *b, NgSense *sense, const char *text, char *err, int errlen)
{
    NgBattery next = *b;
    char buf[NG_BATTERY_TEXT], *word[2];
    const char *why = NULL;
    char *p = buf;
    int n = 0, pairs = 0, off = 0;
    if (strlen(text) >= sizeof buf) {
        why = "the text is too long";
    } else {
        memcpy(buf, text, strlen(text) + 1u);
    }
    while (!why) {
        p += strspn(p, " ");
        if (!*p) {
            break;
        }
        word[n++] = p;
        p += strcspn(p, " ");
        if (*p) {
            *p++ = 0;
        }
        if (n == 1 && !strcmp(word[0], "off")) {
            off++;
            n = 0;
        } else if (n == 2) {
            why = set_pair(&next, word[0], word[1]);
            pairs++;
            n = 0;
        }
    }
    if (!why && (n || off + (pairs > 0) != 1)) {
        why = "give charge, capacity, load, speed, charger, volts or limit with a value, or off";
    }
    if (why) {
        snprintf(err, (size_t)errlen, "battery: %s", why);
        return 0;
    }
    if (off) {
        if (b->on) {
            NgSense fixed;
            ng_asic_sense_defaults(&fixed, sense->model);
            sense->adc[NG_ADC_VBAT] = fixed.adc[NG_ADC_VBAT];
            sense->adc[NG_ADC_VCHAR] = fixed.adc[NG_ADC_VCHAR];
            sense->adc[NG_ADC_ICHAR] = fixed.adc[NG_ADC_ICHAR];
            sense->charger = 0;
            sense->zocus_sample = fixed.zocus_sample;
        }
        ng_battery_init(b, sense->model);
        return 1;
    }
    next.on = 1;
    *b = next;
    settle(b, sense);
    return 1;
}

int ng_battery_check(const char *text, char *err, int errlen)
{
    NgBattery b;
    NgSense sense;
    ng_battery_init(&b, ng_model(NG_MODEL_NEM4));
    ng_asic_sense_defaults(&sense, ng_model(NG_MODEL_NEM4));
    return ng_battery_set(&b, &sense, text, err, errlen);
}
