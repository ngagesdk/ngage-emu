/* ngage-emu: a model of the phone's battery, a Nokia BL-5C or, for the N-Gage
 * QD, a BL-6C: how much charge is left, the voltage that gives under the phone's current, and what the
 * battery voltage input and the current sensor read then. Off unless asked
 * for; the readings are fixed ones then (NgSense).
 *
 * The capacity, the 4.2 V of a full battery and the resistance are Nokia's.
 * No discharge curve of either is published: its shape is one measured on
 * another lithium-ion cell. docs/HARDWARE.md, "Battery model", says what
 * rests on what. Not modelled: temperature, age.
 *
 * A charger can be plugged in: it gives its voltage without a load and at
 * most its rated current. The current reaches the battery while the UEM's
 * charge switch is closed (asic.c), so how it charges is the firmware's
 * doing. At first the phone's original charger: 5.7 V, 800 mA.
 *
 * It is set by text, words in pairs, from the command line, the monitor and
 * the front-end alike:
 *
 *   charge P       charge left, 0-100 %
 *   capacity MAH   100-5000; a BL-5C has 1020, the one sold with the first
 *                  N-Gage 850, and a BL-6C 1070
 *   load MA        the current drawn, 0-2000
 *   load auto      estimated from how busy the main processor is
 *   speed N        the battery lives N times as fast as the phone, 1-1000
 *   charger on|off plugs a charger in or out
 *   volts V        the charger's voltage, 0-20
 *   limit MA       the most it gives, 0-2000
 *   off            back to fixed readings
 *
 * Any of the others switches the model on, with what is not given as it was
 * (at first: full, the phone's own, auto, 1). */
#ifndef NG_BATTERY_H
#define NG_BATTERY_H

#include "asic.h"

#define NG_BATTERY_IDLE_MA 5   /* [DOC: NEM-4 service manual] */
#define NG_BATTERY_BUSY_MA 120 /* [DEV] with ngbench running */
#define NG_BATTERY_TEXT    160

#define NG_CHARGER_MV 5700 /* the N-Gage's own, from its label */
#define NG_CHARGER_MA 800

typedef struct NgBattery
{
    int on;
    double charge; /* left, 1: full, 0: empty */
    double capacity_mah;
    int load_auto;
    double load_ma; /* drawn now */
    int speed;
    double slow_s, slow_l; /* V, what the current has worn off for now */
    double open_mv, mv;    /* without a load, and at the terminals */
    int charger;           /* one is plugged in */
    double charger_mv;     /* without a load */
    double charger_ma;     /* at most */
    double charging_ma;    /* what flows from it now */
    /* What the last step saw. */
    u64 ticks, cycles, idle;
    int closed; /* the charge switch, NgSense's charge_switch */
} NgBattery;

/* Full, of the kind the phone was sold with. */
void ng_battery_init(NgBattery *b, const NgModel *model);
/* Text as above. Returns 0 with the reason in err, and changes nothing.
 * sense gets the readings that follow, or the fixed ones back. */
int ng_battery_set(NgBattery *b, NgSense *sense, const char *text, char *err, int errlen);
/* Is it such a text? */
int ng_battery_check(const char *text, char *err, int errlen);
/* Brings the battery up to the phone's time: ticks of its 32768 Hz clock,
 * CPU cycles, and those of them the CPU only waited. */
void ng_battery_advance(NgBattery *b, NgSense *sense, u64 ticks, u64 cycles, u64 idle);
/* Is it one of the ADC channels whose readings the model sets when it is on:
 * the voltages of battery and charger, the charging current? */
int ng_battery_channel(unsigned channel);
/* The raw reading of the battery voltage input for a voltage. */
u16 ng_battery_raw(double mv);

#endif
