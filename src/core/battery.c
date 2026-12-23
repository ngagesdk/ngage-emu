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
 * for a BL-5C. The two slow parts are the cell's, and smaller in the same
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

u16 ng_battery_raw(double mv)
{
    double raw = (mv - ADC_MV_AT_0) / ADC_MV_STEP + 0.5;
    return (u16)(raw<0.0 ? 0.0 : raw>(double) NG_ADC_MAX ? (double)NG_ADC_MAX
                                                         : raw);
}

/* The terminals now, and what the phone reads of them. */
static void settle(NgBattery *b, NgSense *sense)
{
    double x = b->charge * CELL_FULL_X, amps = b->load_ma / 1000.0;
    double ohm = PACK_OHM + 0.1562 * decay(24.37 * x) * CELL_MAH / b->capacity_mah;
    double v = open_volts(b->charge);
    b->open_mv = v * 1000.0;
    b->mv = (v - amps * ohm - b->slow_s - b->slow_l) * 1000.0;
    if (b->mv < 0.0) {
        b->mv = 0.0;
    }
    sense->adc[NG_ADC_VBAT] = ng_battery_raw(b->mv);
    sense->zocus_sample = (u16)((b->load_ma / ZOCUS_RANGE_MA + 0.5) * sense->zocus_ref + 0.5);
}

void ng_battery_init(NgBattery *b)
{
    memset(b, 0, sizeof *b);
    b->charge = 1.0;
    b->capacity_mah = NG_BATTERY_MAH;
    b->load_auto = 1;
    b->load_ma = NG_BATTERY_IDLE_MA;
    b->speed = 1;
}

void ng_battery_advance(NgBattery *b, NgSense *sense, u64 ticks, u64 cycles, u64 idle)
{
    double x, sec, amps, share, ohm_s, ohm_l;
    u64 waited;
    if (!b->on) {
        return;
    }
    if (ticks < b->ticks || cycles < b->cycles || idle < b->idle) { /* the phone has started again */
        b->ticks = ticks;
        b->cycles = cycles;
        b->idle = idle;
    }
    if (ticks - b->ticks < STEP_TICKS) {
        return;
    }
    sec = (double)(ticks - b->ticks) / TICK_HZ * b->speed;
    waited = idle - b->idle;
    if (b->load_auto && cycles > b->cycles) {
        share = 1.0 - (double)waited / (double)(cycles - b->cycles);
        share = share < 0.0 ? 0.0 : share;
        b->load_ma = NG_BATTERY_IDLE_MA + share * (NG_BATTERY_BUSY_MA - NG_BATTERY_IDLE_MA);
    }
    b->ticks = ticks;
    b->cycles = cycles;
    b->idle = idle;
    amps = b->load_ma / 1000.0;
    b->charge -= b->load_ma * sec / 3600.0 / b->capacity_mah;
    if (b->charge < 0.0) {
        b->charge = 0.0;
    }
    x = b->charge * CELL_FULL_X;
    ohm_s = (SLOW_S_OHM + 0.3208 * decay(29.14 * x)) * CELL_MAH / b->capacity_mah;
    ohm_l = (SLOW_L_OHM + 6.603 * decay(155.2 * x)) * CELL_MAH / b->capacity_mah;
    b->slow_s += (amps * ohm_s - b->slow_s) * (1.0 - decay(sec / SLOW_S_SEC));
    b->slow_l += (amps * ohm_l - b->slow_l) * (1.0 - decay(sec / SLOW_L_SEC));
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
    } else {
        return "give charge, capacity, load or speed with a value, or off";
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
        why = "give charge, capacity, load or speed with a value, or off";
    }
    if (why) {
        snprintf(err, (size_t)errlen, "battery: %s", why);
        return 0;
    }
    if (off) {
        if (b->on) {
            NgSense fixed;
            ng_asic_sense_defaults(&fixed);
            sense->adc[NG_ADC_VBAT] = fixed.adc[NG_ADC_VBAT];
            sense->zocus_sample = fixed.zocus_sample;
        }
        ng_battery_init(b);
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
    ng_battery_init(&b);
    ng_asic_sense_defaults(&sense);
    return ng_battery_set(&b, &sense, text, err, errlen);
}
