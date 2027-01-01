// SPDX-License-Identifier: GPL-2.0
/*
 * Charging on the N-Gage QD, whose ENOS does not run here. On the first N-Gage that is
 * ENOS's. The charger only has a switch to the battery, in the UEM: no part of the
 * phone is known to open it in time, so this has to. Everything here is on the side of
 * too little: see "Charging" in docs/LINUX.md of ngage-emu.
 *
 * Every second the switch is opened, and the battery's voltage measured without the
 * charger's current. Below the limit the switch is closed again, else it stays open. So
 * near the end there are ever fewer seconds with a current, and once there has been
 * none for a while the battery counts as full.
 */
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/printk.h>
#include <linux/workqueue.h>

#include "notes.h"

#define TEMPERATURE 1 /* channels of the UEM's converter */
#define VOLTAGE     9
#define CURRENT     10

/* ENOS's factors, and what it takes for a charger */
#define MV(sum)  ((sum) * 15640 / 8000)
#define MA(sum)  ((sum) * 1417 / 8000)
#define LEAST_MV 5250
#define MOST_MV  9550
#define LEAST_MA 170
#define MOST_MA  930
#define TRIES    3

/*
 * The battery. Nokia's limit is 4100 to 4195 mV, with factors that were measured for
 * each phone. Those used here are the defaults, by which one phone's voltage reads up
 * to 90 mV too low.
 */
#define LIMIT_MV   4050
#define AGAIN_MV   3950 /* a full one is charged again from here on */
#define DEFECT_MV  2900 /* the phone would not run with that */
#define FULL_AFTER 60   /* seconds */
#define LONGEST    (6 * 3600)

/* About 45 and 0 degrees Celsius; the lower the warmer */
#define WARM 177
#define COLD 622

#define LATE (5 * HZ)

static struct delayed_work look;
static bool closed, refused, full;
static unsigned long closed_at;
static unsigned int state, tries, gone, resting, seconds, battery;

static void charge_switch(bool on)
{
	closed_at = jiffies;
	WRITE_ONCE(closed, on);
	ngage_charge_switch(on);
}

static void refuse(const char *why, unsigned int value)
{
	if (++tries < TRIES)
		return;
	refused = true;
	pr_info("charge: %s, %u\n", why, value);
}

/* Is it to be closed for the next second? The switch is open. */
static bool wanted(void)
{
	unsigned int mv = MV(ngage_adc(VOLTAGE)), warm = ngage_adc(TEMPERATURE) / 8;

	battery = ngage_battery_mv();
	if (refused)
		return false;
	if (mv < LEAST_MV || mv > MOST_MV) {
		refuse("not a charger of this phone, mV", mv);
		return false;
	}
	if (battery < DEFECT_MV || warm < WARM || warm > COLD) {
		state = CHARGE_NOT;
		return false;
	}
	if (full && battery > AGAIN_MV)
		return false;
	full = false;
	state = CHARGE_RUNS;
	if (battery >= LIMIT_MV) {
		if (++resting >= FULL_AFTER) {
			full = true;
			seconds = 0;
			state = CHARGE_FULL;
		}
		return false;
	}
	resting = 0;
	if (++seconds > LONGEST) {
		tries = TRIES;
		refuse("the battery does not get full, mV", battery);
		return false;
	}
	return true;
}

static void charge_look(struct work_struct *w)
{
	unsigned int ma;

	charge_switch(false);
	if (!ngage_charger_there()) {
		if (++gone > 1) { /* not only a bad contact */
			refused = full = false;
			tries = resting = seconds = 0;
			state = CHARGE_NONE;
		}
	} else {
		if (gone > 1)
			state = CHARGE_NOT; /* until it has been measured */
		gone = 0;
		msleep(20);
		if (wanted()) {
			charge_switch(true);
			msleep(150);
			ma = MA(ngage_adc(CURRENT));
			if (ma < LEAST_MA || ma > MOST_MA) {
				charge_switch(false);
				if (ngage_charger_there())
					refuse("not a charger of this phone, mA", ma);
			} else {
				tries = 0;
			}
		}
		if (refused)
			state = CHARGE_NOT;
	}
	schedule_delayed_work(&look, HZ);
}

/* From a timer: nothing may keep the switch closed when the work above does not come. */
void ngage_charge_watch(void)
{
	if (READ_ONCE(closed) && time_after(jiffies, closed_at + LATE)) {
		charge_switch(false);
		pr_warn("charge: late\n");
	}
}

unsigned int ngage_charge_state(void)
{
	return READ_ONCE(state);
}

/* The battery's voltage without the charger's current, in mV; 0: it has none */
unsigned int ngage_charge_mv(void)
{
	return READ_ONCE(state) == CHARGE_RUNS ? READ_ONCE(battery) : 0;
}

static int __init charge_init(void)
{
	if (!ngage_qd())
		return 0;
	gone = 2;
	INIT_DELAYED_WORK(&look, charge_look);
	schedule_delayed_work(&look, HZ);
	return 0;
}
late_initcall(charge_init);
