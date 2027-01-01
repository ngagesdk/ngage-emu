// SPDX-License-Identifier: GPL-2.0
/*
 * The UEM, Nokia's power management chip, on the UPP_WD2's serial bus. Its
 * watchdog cannot be turned off: this feeds it for as long as timers run, and
 * the UPP_WD2's own, which restarts the phone some seconds after its last feed.
 * Restart is the UPP_WD2's own, power off a watchdog time of zero.
 *
 * The UEM also has the light: a key turns it on, or a write to
 * /sys/module/uem/parameters/light, which takes the seconds it stays on. So does
 * a charger when it is plugged in. And it
 * has a clock, and it measures the battery.
 *
 * The on-chip RAM outlives a restart, so how long the system has run and how
 * it ended is noted there, to be read from Symbian (device/ngpeek).
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kallsyms.h>
#include <linux/kdebug.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/panic_notifier.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/uaccess.h>
#include <linux/sched/task_stack.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/timekeeping.h>
#include <linux/timer.h>

#include <asm/cp15.h>
#include <asm/ptrace.h>
#include <asm/sections.h>

#include "notes.h"

#define BUS_BITS    0x00 /* frame length - 1 */
#define BUS_ADDRESS 0x02
#define BUS_READ    BIT(8)
#define BUS_DONE    BIT(10)
#define BUS_DATA    0x06

#define UEM_WATCHDOG  0x32 /* 8 bits only: a longer frame switches off */
#define WATCHDOG_TIME 0x20 /* about 36 s, as Symbian writes it */
#define FEED_EVERY    (3 * HZ)

/* What Symbian writes for a key, and 15 s later: it dims first, and without
 * that a phone's light stays on. A QD's firmware writes only the level, and 0
 * at the end: with the high four bits left, its keys stay lit. */
#define UEM_LIGHT_LEVEL 0x2f /* the low four bits dim the display */
#define LIGHT_NONE      0xf0
#define LIGHT_MOST      15
#define DIM_EVERY       (HZ / 33)
#define UEM_LIGHT_MODE  0x33
#define LIGHT_MODE      0x80
#define UEM_LIGHT       0x30
#define LIGHT_ON        0xc0
#define LIGHT_OFF       0x40

/* The vibration motor: its strength in the high four bits. Reading the same address
 * gives the clock's seconds. ENOS writes this (Hw_vibra.c). */
#define UEM_VIBRA     0x31
#define VIBRA_ON      0x0a
#define VIBRA_MOST    15
#define VIBRA_LONGEST 16000 /* ms */

#define ASIC_WATCHDOG 0x06 /* after the restart register */
#define ASIC_TIME     0x28 /* as Symbian writes it, every 2.9 s */
#define ASIC_LONGEST  0xFF /* and before it switches off */

#define RESET_NOW    4
#define RESET_REASON 26 /* as Symbian; with an unknown one the phone goes off */

/*
 * Nokia's phone software counts its starts here, and at the fourth in a row,
 * or without the mark, it switches the phone off. See enos.c.
 */
#define STARTS      0x0c004200
#define START_COUNT 0x00
#define START_VALID 0x0c

#define NOTE_MARK     0x00 /* "NGLX" */
#define NOTE_SECONDS  0x04 /* at the last feeding */
#define NOTE_END      0x08 /* one of these: */
#define END_NONE      0
#define END_RESTART   1
#define END_POWER_OFF 2
#define END_PANIC     3
#define NOTE_FEEDINGS 0x0c
#define NOTE_TEXT     0x10 /* why it panicked */
#define TEXT_SIZE     0x20
#define NOTE_DEVICES  0x30 /* four words, see notes.h */
#define NOTE_FAULT    0x40 /* status and address of the first oops */
#define NOTE_REGS     0x48 /* r0 to r15, cpsr; of the program at a panic */
#define NOTE_CALLS    0x8c /* code addresses on its stack, the last first */
#define NOTE_SIZE     0x100
#define LAST_SIZE     (48 * 4) /* what ngboot saves of it */

static void __iomem *bus, *reset, *reason, *starts, *notes; /* notes: once cleared */
static DEFINE_SPINLOCK(bus_lock);

static u16 transfer(u16 address, unsigned int bits, u16 value)
{
	unsigned long flags;
	u16 v;

	spin_lock_irqsave(&bus_lock, flags);
	writew(bits - 1, bus + BUS_BITS);
	writew(address, bus + BUS_ADDRESS);
	if (!(address & BUS_READ))
		writew(value, bus + BUS_DATA);
	if (readw_poll_timeout_atomic(bus + BUS_ADDRESS, v, v & BUS_DONE, 1, 1000))
		pr_err_ratelimited("uem: transfer %03x does not end\n", address);
	if (address & BUS_READ)
		value = readw(bus + BUS_DATA);
	spin_unlock_irqrestore(&bus_lock, flags);
	return value;
}

static void uem_write8(u8 address, u8 value)
{
	transfer(address, 8, value);
}

u16 ngage_bus_read(u8 address)
{
	return transfer(address | BUS_READ, 16, 0);
}

void ngage_bus_write(u8 address, u16 value)
{
	transfer(address, 16, value);
}

/* The code addresses on a stack, the last first */
static void note_calls(const unsigned long *sp)
{
	int i;

	for (i = NOTE_CALLS; i < NOTE_SIZE && !kstack_end((void *)sp); sp++) {
		if (is_kernel_text(*sp)) {
			writel(*sp, notes + i);
			i += 4;
		}
	}
	for (; i < NOTE_SIZE; i += 4)
		writel(0, notes + i);
}

/* The same for one of ENOS's stacks, whose end is not known: what looks like its code */
#define ENOS_RAM(a)  ((a) >= 0x80000000 && (a) < 0x80100000)
#define ENOS_CODE(a) ((a) >= 0x51400000 && (a) < 0x51700000)

static void note_enos_calls(const unsigned long *sp)
{
	unsigned long a;
	int i = NOTE_CALLS, n;

	for (n = 0; n < 256 && i < NOTE_SIZE && ENOS_RAM((unsigned long)sp); n++, sp++) {
		if (copy_from_kernel_nofault(&a, sp, sizeof(a)))
			break;
		if (ENOS_CODE(a)) {
			writel(a, notes + i);
			i += 4;
		}
	}
	for (; i < NOTE_SIZE; i += 4)
		writel(0, notes + i);
}

static void feed(struct timer_list *t)
{
	static u32 feedings;

	writew(ASIC_TIME, reset + ASIC_WATCHDOG);
	uem_write8(UEM_WATCHDOG, WATCHDOG_TIME);
	writel(ktime_get_seconds(), notes + NOTE_SECONDS);
	writel(++feedings, notes + NOTE_FEEDINGS);
	mod_timer(t, jiffies + FEED_EVERY);
}
static DEFINE_TIMER(feeder, feed);

static unsigned int light_seconds = 15;

static unsigned int brightness = LIGHT_MOST;
static u8 light_level;  /* 0: off */

/*
 * Two of the light's registers are the audio DSP's, too: it runs with the high
 * four bits of the level off and bit 5 of the other on, and bit 2 is set while it
 * has the memory card. 0x0b's bit 5 is on from the start [all as Symbian writes them].
 */
#define UEM_ADSP    0x2b
#define ADSP_ON     0xa1
#define ADSP_RUNS   0x20
#define ADSP_HAS_IT 0x04

static u8 adsp; /* of these bits; 0: it does not run */

static void light_level_write(u8 level)
{
	uem_write8(UEM_LIGHT_LEVEL, adsp ? level & 0x0f : level);
}

static void light_write(u8 how)
{
	uem_write8(UEM_LIGHT, how | adsp);
}

void ngage_uem_adsp(bool run, bool card)
{
	unsigned long flags;

	local_irq_save(flags);
	adsp = run ? ADSP_RUNS | (card ? ADSP_HAS_IT : 0) : 0;
	uem_write8(UEM_ADSP, ADSP_ON);
	if (run)
		light_level_write(light_level);
	light_write(light_level ? LIGHT_ON : LIGHT_OFF);
	if (!run)
		light_level_write(light_level ? light_level : LIGHT_NONE);
	local_irq_restore(flags);
}

/* How many seconds after the light the panel goes off, too; below 0: never. */
static int screen_seconds = -1;

static void screen_off(struct timer_list *t)
{
	unsigned long flags;

	local_irq_save(flags); /* a key's interrupt turns both on */
	if (screen_seconds >= 0 && !light_level)
		ngage_panel(false);
	local_irq_restore(flags);
}
static DEFINE_TIMER(screen_timer, screen_off);

static int screen_set(const char *text, const struct kernel_param *kp)
{
	int err = param_set_int(text, kp);

	if (!err && !light_level) {
		if (screen_seconds < 0)
			ngage_panel(true);
		else
			mod_timer(&screen_timer, jiffies + min(screen_seconds, 3600) * HZ + 1);
	}
	return err;
}
static const struct kernel_param_ops screen_ops = {
	.set = screen_set,
	.get = param_get_int,
};
module_param_cb(screen, &screen_ops, &screen_seconds, 0644);

static void light_dim(struct timer_list *t)
{
	unsigned long flags;

	local_irq_save(flags); /* the power key's interrupt turns it on */
	light_level_write(--light_level);
	if (light_level > LIGHT_NONE) {
		mod_timer(t, jiffies + DIM_EVERY);
	} else {
		if (ngage_qd())
			uem_write8(UEM_LIGHT_LEVEL, 0);
		else
			light_write(LIGHT_OFF);
		light_level = 0;
		if (screen_seconds >= 0)
			mod_timer(&screen_timer, jiffies + min(screen_seconds, 3600) * HZ + 1);
	}
	local_irq_restore(flags);
}
static DEFINE_TIMER(light_timer, light_dim);

bool ngage_light_is_on(void)
{
	return READ_ONCE(light_level);
}

/* Also from the power key's interrupt, so without waiting for a timer: with interrupts
 * off none of them is in the middle of something. */
void ngage_light(void)
{
	unsigned long flags;

	if (!bus)
		return;
	local_irq_save(flags);
	timer_delete(&light_timer);
	timer_delete(&screen_timer);
	ngage_panel(true);
	if (light_level != (LIGHT_NONE | brightness)) {
		light_level = LIGHT_NONE | brightness;
		light_level_write(light_level);
		if (!ngage_qd()) {
			uem_write8(UEM_LIGHT_MODE, LIGHT_MODE);
			light_write(LIGHT_ON);
		}
	}
	mod_timer(&light_timer, jiffies + light_seconds * HZ);
	local_irq_restore(flags);
}

/* Somebody else has switched it off. */
void ngage_light_again(void)
{
	light_level = 0;
	ngage_light();
}

static int light_set(const char *text, const struct kernel_param *kp)
{
	int err = param_set_uint_minmax(text, kp, 1, 3600);

	if (!err)
		ngage_light();
	return err;
}
static const struct kernel_param_ops light_ops = {
	.set = light_set,
	.get = param_get_uint,
};
module_param_cb(light, &light_ops, &light_seconds, 0644);

/* Of the light, 1 to 15 */
static int brightness_set(const char *text, const struct kernel_param *kp)
{
	int err = param_set_uint_minmax(text, kp, 1, LIGHT_MOST);

	if (!err)
		ngage_light();
	return err;
}
static const struct kernel_param_ops brightness_ops = {
	.set = brightness_set,
	.get = param_get_uint,
};
module_param_cb(brightness, &brightness_ops, &brightness, 0644);

static void vibra_off(struct timer_list *t)
{
	uem_write8(UEM_VIBRA, 0);
}
static DEFINE_TIMER(vibra_timer, vibra_off);

/* "250 15": for how many milliseconds, how strong. "0 0" ends it. */
static int vibrate_set(const char *text, const struct kernel_param *kp)
{
	unsigned int ms, strength;

	if (sscanf(text, "%u %u", &ms, &strength) != 2 || ms > VIBRA_LONGEST || strength > VIBRA_MOST)
		return -EINVAL;
	if (!bus)
		return -ENODEV;
	timer_delete_sync(&vibra_timer);
	if (!ms || !strength) {
		vibra_off(NULL);
		return 0;
	}
	uem_write8(UEM_VIBRA, strength << 4 | VIBRA_ON);
	mod_timer(&vibra_timer, jiffies + msecs_to_jiffies(ms));
	return 0;
}
static const struct kernel_param_ops vibrate_ops = {
	.set = vibrate_set,
};
module_param_cb(vibrate, &vibrate_ops, NULL, 0200);

/*
 * The clock. ngboot writes Symbian's date and time into the device tree, in
 * seconds since 1970. Without it there is the UEM's clock, which has the time of
 * day and a count of days that Symbian adds to a date of its own: that gives a
 * day in 1970. The user interface adds what the owner set (ui/clock.h).
 */
#define UEM_DAYS      0x21
#define UEM_CLOCK_SET 0x24 /* the top two bits */
#define UEM_SECONDS   0x31
#define UEM_MINUTES   0x32
#define UEM_HOURS     0x33
#define START_MARK    0x4e475431 /* "NGT1" */

static u32 clock_start; /* when Linux started; 0: not known */
module_param_named(start, clock_start, uint, 0444);

/* What the phone takes from the battery, in mA, below 0 while it charges: by the
 * current sensor (Zocus), whose samples last 50 ms, with ENOS's own formula. */
#define ZOCUS_REFERENCE 0x8f
#define ZOCUS_SAMPLE    0x95

static bool milliamperes(int *ma)
{
	int reference = ngage_bus_read(ZOCUS_REFERENCE);

	if (!reference)
		return false;
	*ma = ngage_bus_read(ZOCUS_SAMPLE) * 2200 / reference - 1100;
	return true;
}

/*
 * The charger: 0 there is none, 1 it charges, 2 the battery is full, 3 one is
 * there and does not charge. Nokia's phone software does the charging and has
 * these bytes beside its bars; seen with chargers of 5.7 V and 800 mA, 4.5 V and
 * 1500 mA. On a QD, which runs without that software, charge.c charges, and has the same
 * numbers.
 */
#define ENOS_CHARGE   ((const u8 *)0x80022a15) /* 0 charging, 1 not, 2 full */
#define ENOS_CHARGES  ((const u8 *)0x80022a17) /* 1: the charger is taken */
#define UEM_STATES    0x3f /* the power key is in it, too */
#define CHARGER_THERE BIT(3)

/*
 * The switch between the charger and the battery. Symbian's side may have closed it
 * before ngboot stopped that, and nobody would open it again at a full battery. Closed
 * as ENOS has it: open for one part in 256 of its pulses, 32 a second.
 */
#define UEM_CHARGE   0x2d
#define CHARGE_BASE  0x1c /* bit 3 runs it; 2 and 4 as ENOS sets them */
#define CHARGE_OPEN  0x03 /* held open, and 1 pulse a second */
#define UEM_CHARGE_N 0x2e

void ngage_charge_switch(bool closed)
{
	u16 control = closed ? CHARGE_BASE : CHARGE_BASE | CHARGE_OPEN;

	ngage_bus_write(UEM_CHARGE, control);
	ngage_bus_write(UEM_CHARGE_N, closed);
	ngage_bus_write(UEM_CHARGE, control);
}

bool ngage_charger_there(void)
{
	return ngage_bus_read(UEM_STATES) & CHARGER_THERE;
}

static unsigned int charger(void)
{
	if (!ngage_charger_there())
		return CHARGE_NONE;
	if (!IS_ENABLED(CONFIG_NGAGE_ENOS))
		return ngage_charge_state() ?: CHARGE_NOT;
	if (READ_ONCE(*ENOS_CHARGES) != 1)
		return CHARGE_NOT;
	switch (READ_ONCE(*ENOS_CHARGE)) {
	case 0:
		return CHARGE_RUNS;
	case 2:
		return CHARGE_FULL;
	}
	return CHARGE_NOT;
}

/*
 * The battery, read from /sys/module/uem/parameters/battery: the bars of a
 * meter, 0 to 7, and the voltage in mV, or 0. Nokia's phone software measures
 * it itself and counts bars, so with it these are the ones, and the voltage is
 * the one it keeps beside them, 0 until it has measured. Else the voltage
 * comes from the UEM's converter, whose channel 12 has it only after the two
 * writes before. The factors are the phone software's defaults; it has better
 * ones for each phone. So has the limit of each bar, seen under Symbian: at
 * 3847 mV all 7, at 3735 3, at 3696 2, at 3629 1.
 * While it charges, Nokia's bars are only those that run in its picture, and the
 * voltage is higher by what the current makes at the battery's resistance (the
 * emulator's model has 0.14 Ohm at once and 0.1 more later). So the bars are then
 * made from the voltage less that, and do not go down again until it ends.
 */
#define BATTERY_MILLIOHM 200
#define UEM_LOADS        0x29 /* what else hangs on the converter's inputs */
#define LOADS_ON         8
#define UEM_ADC          0x39
#define ADC(channel)     ((channel) << 12 | 0xda4)
#define ADC_BATTERY      12
#define ADC_BEFORE       0xc5a4
#define ADC_AFTER        0x0da4
#define UEM_ADC_RESULT   0x3a
#define ENOS_BARS        ((const u8 *)0x80022a0e)
#define ENOS_VOLTAGE     ((const u16 *)0x80022a2c) /* mV */

static unsigned int bars_at(int mv)
{
	static const u16 limits[] = { 3450, 3670, 3720, 3750, 3780, 3810, 3840 };
	unsigned int bars = 0;

	while (bars < ARRAY_SIZE(limits) && mv >= limits[bars])
		bars++;
	return bars;
}

static unsigned int enos_bars(int mv)
{
	static unsigned int charging; /* the most while it has been charging */
	unsigned int what = bus ? charger() : 0;
	int ma = 0;

	if (what != CHARGE_RUNS)
		charging = 0;
	if (what == CHARGE_FULL)
		return 7;
	if (what != CHARGE_RUNS || !mv)
		return min(READ_ONCE(*ENOS_BARS), 7);
	if (!milliamperes(&ma) || ma > -50) /* between two pulses of the charger */
		return charging ? charging : bars_at(mv);
	charging = max(charging, bars_at(mv + ma * BATTERY_MILLIOHM / 1000));
	return charging;
}

unsigned int ngage_adc(unsigned int channel)
{
	static DEFINE_MUTEX(one);
	unsigned int sum = 0, i;

	mutex_lock(&one);
	ngage_bus_write(UEM_LOADS, 0);
	ngage_bus_write(UEM_ADC, ADC_BEFORE);
	for (i = 0; i < 9; i++) {
		ngage_bus_write(UEM_ADC, ADC(channel));
		udelay(200);
		if (i)  /* the first can be low */
			sum += ngage_bus_read(UEM_ADC_RESULT) & 0x3ff;
	}
	ngage_bus_write(UEM_LOADS, LOADS_ON);
	ngage_bus_write(UEM_ADC, ADC_AFTER);
	mutex_unlock(&one);
	return sum;
}

unsigned int ngage_battery_mv(void)
{
	return 2562 + ngage_adc(ADC_BATTERY) * 26278 / 80000;
}

static int battery_get(char *text, const struct kernel_param *kp)
{
	unsigned int mv;

	if (IS_ENABLED(CONFIG_NGAGE_ENOS)) {
		mv = READ_ONCE(*ENOS_VOLTAGE);
		return sysfs_emit(text, "%u %u\n", enos_bars(mv), mv);
	}
	if (!bus)
		return -ENODEV;
	mv = ngage_charge_mv() ?: ngage_battery_mv();
	return sysfs_emit(text, "%u %u\n", bars_at(mv), mv);
}
static const struct kernel_param_ops battery_ops = {
	.get = battery_get,
};
module_param_cb(battery, &battery_ops, NULL, 0444);

static int milliamperes_get(char *text, const struct kernel_param *kp)
{
	int ma;

	if (!bus || !milliamperes(&ma))
		return -ENODEV;
	return sysfs_emit(text, "%d\n", ma);
}
static const struct kernel_param_ops milliamperes_ops = {
	.get = milliamperes_get,
};
module_param_cb(milliamperes, &milliamperes_ops, NULL, 0444);

static int charger_get(char *text, const struct kernel_param *kp)
{
	if (!bus)
		return -ENODEV;
	return sysfs_emit(text, "%u\n", charger());
}
static const struct kernel_param_ops charger_ops = {
	.get = charger_get,
};
module_param_cb(charger, &charger_ops, NULL, 0444);

/*
 * One that is plugged in turns the light on. This looks every second, as the
 * event for it is ENOS's. Gone is only what was not there twice, so that a bad
 * contact does not keep the light on.
 */
static void charger_look(struct timer_list *t)
{
	static unsigned int gone;

	ngage_charge_watch();
	if (!ngage_charger_there()) {
		gone++;
	} else {
		if (gone > 1)
			ngage_light();
		gone = 0;
	}
	mod_timer(t, jiffies + HZ);
}
static DEFINE_TIMER(charger_timer, charger_look);

/*
 * The IMEI: 14 digits in 8 bytes, the low half of the first and the high half of
 * the last are none (docs/ACCURACY.md); the 15th follows from the others.
 */
#define UEM_IMEI 0x3b

static int imei_get(char *text, const struct kernel_param *kp)
{
	unsigned int i, digit, sum = 0;
	u16 v = 0;

	if (!bus)
		return -ENODEV;
	for (i = 0; i < 14; i++) {
		unsigned int half = i + 1, byte = half / 2;

		if (!i || (half % 4 == 0))
			v = ngage_bus_read(UEM_IMEI + byte / 2);
		digit = v >> (byte % 2 ? 0 : 8) >> (half % 2 ? 4 : 0) & 15;
		if (digit > 9)
			return sysfs_emit(text, "\n");
		text[i] = '0' + digit;
		digit *= i % 2 ? 2 : 1;
		sum += digit / 10 + digit % 10;
	}
	return i + sysfs_emit_at(text, i, "%u\n", (10 - sum % 10) % 10);
}
static const struct kernel_param_ops imei_ops = {
	.get = imei_get,
};
module_param_cb(imei, &imei_ops, NULL, 0400);

static u8 uem_read8(u8 address)
{
	return transfer(address | BUS_READ, 8, 0);
}

static void clock_init(void)
{
	struct timespec64 t = {};
	u32 given[2], up = ktime_get_seconds();
	u8 d, h, m, s, again;
	int tries = 5;

	if (!of_property_read_u32_array(of_chosen, "nokia,start-time", given, 2) &&
	    given[0] == START_MARK && given[1]) {
		clock_start = given[1];
	} else if (uem_read8(UEM_CLOCK_SET) & 0xc0) {
		again = uem_read8(UEM_SECONDS) & 0x3f;
		do {
			s = again;
			m = uem_read8(UEM_MINUTES) & 0x3f;
			h = uem_read8(UEM_HOURS) & 0x1f;
			d = uem_read8(UEM_DAYS);
			again = uem_read8(UEM_SECONDS) & 0x3f;
		} while (s != again && --tries);
		/* a day later, so that it is never 0 */
		clock_start = (d + 1) * 86400 + h * 3600 + m * 60 + s - up;
	}
	t.tv_sec = clock_start + up;
	do_settimeofday64(&t);
}

static int note_panic(struct notifier_block *nb, unsigned long event, void *text)
{
	size_t i, n = strlen(text) + 1;

	if (n > TEXT_SIZE) { /* the end says more: "... init! exitcode=0x0000000b" */
		text += n - TEXT_SIZE;
		n = TEXT_SIZE;
	}
	if (current->mm && !readl(notes + NOTE_REGS + 15 * 4))
		for (i = 0; i < 17; i++)
			writel(task_pt_regs(current)->uregs[i], notes + NOTE_REGS + i * 4);
	for (i = 0; i < n; i++)
		writeb(((const char *)text)[i], notes + NOTE_TEXT + i);
	writel(END_PANIC, notes + NOTE_END);
	writew(ASIC_LONGEST, reset + ASIC_WATCHDOG); /* time to read it */
	return NOTIFY_DONE;
}
static struct notifier_block panic_nb = { .notifier_call = note_panic };

static int note_oops(struct notifier_block *nb, unsigned long event, void *data)
{
	const struct pt_regs *regs = ((struct die_args *)data)->regs;
	u32 fault, address;
	int i;

	if (event != DIE_OOPS || !regs || readl(notes + NOTE_REGS + 15 * 4))
		return NOTIFY_DONE;
	asm("mrc p15, 0, %0, c5, c0, 0" : "=r"(fault));
	asm("mrc p15, 0, %0, c6, c0, 0" : "=r"(address));
	writel(fault, notes + NOTE_FAULT);
	writel(address, notes + NOTE_FAULT + 4);
	for (i = 0; i < 17; i++)
		writel(regs->uregs[i], notes + NOTE_REGS + i * 4);
	if (user_mode(regs))
		return NOTIFY_DONE;
	if (object_is_on_stack((void *)regs->ARM_sp))
		note_calls((const unsigned long *)(regs->ARM_sp & ~3));
	else if (ENOS_RAM(regs->ARM_sp))
		note_enos_calls((const unsigned long *)(regs->ARM_sp & ~3));
	return NOTIFY_DONE;
}
static struct notifier_block oops_nb = { .notifier_call = note_oops };

void ngage_note(unsigned int n, u32 value)
{
	if (notes)
		writel(value, notes + NOTE_DEVICES + n * 4);
}

static int uem_restart(struct sys_off_data *data)
{
	ngage_charge_switch(false);
	uem_write8(UEM_VIBRA, 0);
	if (readl(notes + NOTE_END) == END_NONE)
		writel(END_RESTART, notes + NOTE_END);
	if (starts) {
		writeb(1, starts + START_VALID);
		writeb(0, starts + START_COUNT);
	}
	writeb(RESET_REASON, reason);
	writew(RESET_NOW, reset);
	mdelay(1000);
	return NOTIFY_DONE;
}

static int uem_power_off(struct sys_off_data *data)
{
	timer_delete(&feeder);
	ngage_charge_switch(false);
	uem_write8(UEM_VIBRA, 0);
	writel(END_POWER_OFF, notes + NOTE_END);
	writew(ASIC_LONGEST, reset + ASIC_WATCHDOG);
	uem_write8(UEM_WATCHDOG, 0);
	mdelay(1000);
	return NOTIFY_DONE;
}

/*
 * Tells in the log how Linux ended last time, unless the phone was off since:
 * a phone in use has nothing else that could show it. ngboot saves the note into
 * the device tree, as its code goes over the place in the on-chip RAM.
 */
static void last_end(void)
{
	static const char *const ends[] = { "unknown, maybe a watchdog", "restart", "switched off", "panic" };
	char text[TEXT_SIZE + 1];
	u32 old[LAST_SIZE / 4], end;
	const void *saved;
	int i;

	saved = of_get_property(of_chosen, "nokia,last-end", &i);
	if (!saved || i < 4 + LAST_SIZE)
		return;
	memcpy(old, saved + 4, LAST_SIZE); /* after ngboot's mark */
	end = old[NOTE_END / 4];
	if (old[NOTE_MARK / 4] != 0x584c474e || end > END_PANIC)
		return;
	pr_notice("last end: %s after %u s\n", ends[end], old[NOTE_SECONDS / 4]);
	if (end == END_RESTART || end == END_POWER_OFF)
		return;
	memcpy(text, &old[NOTE_TEXT / 4], TEXT_SIZE);
	text[TEXT_SIZE] = 0;
	for (i = 0; text[i]; i++)
		if (text[i] < ' ' || text[i] > '~')
			text[i] = '?';
	pr_notice("last end: \"%s\" fault %x at %x\n", text, old[NOTE_FAULT / 4],
	          old[NOTE_FAULT / 4 + 1]);
	pr_notice("last end: pc %x lr %x sp %x cpsr %x\n", old[NOTE_REGS / 4 + 15],
	          old[NOTE_REGS / 4 + 14], old[NOTE_REGS / 4 + 13], old[NOTE_REGS / 4 + 16]);
	for (i = NOTE_REGS / 4; i < NOTE_REGS / 4 + 12; i += 4)
		pr_notice("last end: r%u %x %x %x %x\n", i - NOTE_REGS / 4, old[i], old[i + 1],
		          old[i + 2], old[i + 3]);
	for (i = NOTE_CALLS / 4; i < NOTE_CALLS / 4 + 12; i += 4)
		pr_notice("last end: %x %x %x %x\n", old[i], old[i + 1], old[i + 2], old[i + 3]);
}

static int uem_probe(struct platform_device *pdev)
{
	void __iomem *ram;

	bus = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(bus))
		return PTR_ERR(bus);
	reset = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(reset))
		return PTR_ERR(reset);
	reason = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(reason))
		return PTR_ERR(reason);
	ram = devm_platform_ioremap_resource(pdev, 3);
	if (IS_ERR(ram))
		return PTR_ERR(ram);
	starts = devm_ioremap(&pdev->dev, STARTS, 0x10);
	last_end();
	memset_io(ram, 0, NOTE_SIZE);
	notes = ram;
	writel(0x584c474e, notes + NOTE_MARK);
	atomic_notifier_chain_register(&panic_notifier_list, &panic_nb);
	register_die_notifier(&oops_nb);
	ngage_charge_switch(false);
	clock_init();
	feed(&feeder);
	ngage_light();
	charger_look(&charger_timer);
	devm_register_sys_off_handler(&pdev->dev, SYS_OFF_MODE_RESTART, SYS_OFF_PRIO_DEFAULT,
	                              uem_restart, NULL);
	devm_register_sys_off_handler(&pdev->dev, SYS_OFF_MODE_POWER_OFF, SYS_OFF_PRIO_DEFAULT,
	                              uem_power_off, NULL);
	return 0;
}

static const struct of_device_id uem_match[] = {
	{ .compatible = "nokia,uem" },
	{}
};

static struct platform_driver uem_driver = {
	.driver = {
		.name = "uem",
		.of_match_table = uem_match,
		.suppress_bind_attrs = true,
	},
	.probe = uem_probe,
};
builtin_platform_driver(uem_driver);
