// SPDX-License-Identifier: GPL-2.0
/*
 * The keys. On the NEM-4 most sit in a matrix: columns on port D 0-4 and GPIO
 * 19, rows on port E 0-5. The rocker has five GENIO lines of its own, the music key
 * a sixth. On the QD, which has no keys for music and the radio, the matrix has the
 * rocker, too, and does without the GPIO column. While
 * nothing is pressed all columns are low and a key raises an interrupt; from
 * then on the lines are polled until all keys are up. The power key is the
 * UEM's, which raises an interrupt when it goes down.
 */
#include <linux/delay.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#include "notes.h"

/* Ports D and E. The mode registers set what is in the low byte and clear
 * what is in the high byte. */
#define PORT_D  0x00
#define PORT_E  0x0c
#define P_DATA  0x00
#define P_DRIVE 0x02
#define P_IRQ   0x04
#define SET(b)  (b)
#define CLR(b)  ((b) << 8)

#define GENIO_IN 0x0a /* 0 to 15, and 16 to 31 */

#define GPIO_CLEAR  0x10
#define GPIO_INPUT  0x14
#define GPIO_COLUMN BIT(19)

/* Interrupt groups 2 to 6 all lead to this interrupt, Bluetooth's (bt.c) too. */
#define FIRST_GROUP   2
#define GROUPS        5
#define G_DISABLE(g)  (((g) - FIRST_GROUP) * 4)
#define G_ENABLE(g)   (((g) - FIRST_GROUP) * 4 + 2)
#define G_PENDING(g)  (((g) - FIRST_GROUP) * 2)
#define MATRIX_EVENT  0x04 /* group 2 */
#define ROCKER_EVENTS 0xee /* group 3; 0x40 is the music key's */

/* The power key, as Symbian's driver takes it (docs/HARDWARE.md) */
#define UEM_EVENT    0x8000 /* group 2 */
#define UEM_PENDING  0x35 /* writing a 1 clears */
#define UEM_MASK     0x36 /* a 1 keeps quiet */
#define UEM_MASK_A   0x26 /* the same for the UEM's other events */
#define UEM_POWER    BIT(9)
#define UEM_KEYS     0x3f
#define UEM_KEY_DOWN BIT(1)

#define COLS     6 /* the last one is the GPIO */
#define ROWS     6
#define COL_PINS 0x1f
#define ROW_PINS 0x3f
#define ROCKERS  6 /* with the music key */
#define KEYS     (COLS * ROWS + ROCKERS)
#define QD_COLS  5
#define QD_KEYS  (QD_COLS * ROWS)
#define POLL     msecs_to_jiffies(20)

/* clang-format off */
static const u16 nem4_codes[KEYS] = {
	/* rows E0 to E5 of a column */
	KEY_F1, KEY_BACKSPACE, 0, 0, 0, 0,		/* left softkey, C */
	KEY_MENU, KEY_RADIO, 0, 0, 0, 0,
	0, 0, KEY_F2, KEY_1, KEY_4, KEY_7,		/* right softkey */
	0, 0, KEY_NUMERIC_STAR, KEY_2, KEY_5, KEY_8,
	0, 0, KEY_NUMERIC_POUND, KEY_3, KEY_6, KEY_9,
	0, 0, KEY_LEFTSHIFT, KEY_0, KEY_SEND, KEY_END,	/* pencil */
	KEY_UP, KEY_RIGHT, KEY_DOWN, KEY_ENTER, KEY_LEFT, KEY_MP3,
};
static const u16 qd_codes[QD_KEYS] = {
	KEY_UP, KEY_DOWN, KEY_F1, KEY_SEND, 0, 0,
	KEY_LEFT, KEY_RIGHT, 0, 0, 0, 0,
	KEY_F2, KEY_END, KEY_1, KEY_5, KEY_9, KEY_NUMERIC_STAR,
	KEY_BACKSPACE, KEY_LEFTSHIFT, KEY_6, KEY_7, KEY_0, KEY_2,
	KEY_MENU, KEY_ENTER, KEY_8, KEY_NUMERIC_POUND, KEY_3, KEY_4,
};
/* clang-format on */
static const u8 rocker_pins[ROCKERS] = { 1, 2, 10, 11, 13, 28 };

/* The key that turns the light on, alone; 0: any of them. For the keypad lock. */
static unsigned int light_key;
module_param(light_key, uint, 0644);

struct keypad {
	void __iomem *ports, *genio, *gpio, *enables, *pending;
	const u16 *codes;
	int cols, rockers, keys;
	u16 rocker_events;
	struct input_dev *input;
	struct delayed_work power;
	struct timer_list poll;
	u64 last, reported;
	bool waiting; /* for the interrupt */
	int enos_starts;
};

/* Pulls the given columns low and lets the others go. */
static void keypad_columns(struct keypad *k, unsigned int cols)
{
	unsigned long flags;
	u32 input;

	writew(SET(cols & COL_PINS) | CLR(~cols & COL_PINS), k->ports + PORT_D + P_DRIVE);
	if (k->cols < COLS)
		return;
	local_irq_save(flags); /* it has other pins, too */
	input = readl(k->gpio + GPIO_INPUT);
	writel(cols >> 5 ? input & ~GPIO_COLUMN : input | GPIO_COLUMN, k->gpio + GPIO_INPUT);
	local_irq_restore(flags);
}

/* The lines that are low, which are the keys that are pressed */
static u32 keypad_genio(struct keypad *k)
{
	return ~(readw(k->genio + GENIO_IN) | (u32)readw(k->genio + GENIO_IN + 2) << 16);
}

static u64 keypad_scan(struct keypad *k)
{
	u64 keys = 0;
	u32 in;
	int i;

	for (i = 0; i < k->cols; i++) {
		keypad_columns(k, BIT(i));
		udelay(5);
		in = ~readw(k->ports + PORT_E + P_DATA) & ROW_PINS;
		keys |= (u64)in << (i * ROWS);
	}
	keypad_columns(k, 0);
	in = keypad_genio(k);
	for (i = 0; i < k->rockers; i++)
		if (in & BIT(rocker_pins[i]))
			keys |= BIT_ULL(COLS * ROWS + i);
	return keys;
}

static void keypad_wait(struct keypad *k)
{
	keypad_columns(k, BIT(COLS) - 1);
	udelay(5);
	k->waiting = true;
	writew(MATRIX_EVENT, k->pending + G_PENDING(2));
	writew(k->rocker_events, k->pending + G_PENDING(3));
	writew(MATRIX_EVENT, k->enables + G_ENABLE(2));
	writew(k->rocker_events, k->enables + G_ENABLE(3));
}

static void keypad_quiet(struct keypad *k)
{
	k->waiting = false;
	writew(MATRIX_EVENT, k->enables + G_DISABLE(2));
	writew(k->rocker_events, k->enables + G_DISABLE(3));
}

/* A timer and not a work: while a key is held it comes 50 times a second, and a
 * change to another task and back costs a game its caches. */
static void keypad_poll(struct timer_list *t)
{
	struct keypad *k = container_of(t, struct keypad, poll);
	u64 keys = keypad_scan(k), changed = keys ^ k->reported;
	bool light = !light_key;
	int i;

	if (keys == k->last && changed && !light_key && !ngage_panel_on()) {
		k->reported = keys;  /* nobody sees what it would do: it only wakes the display */
		ngage_light();
	} else if (keys == k->last && changed) { /* the same twice: no bouncing */
		for (i = 0; i < k->keys; i++)
			if (k->codes[i] && changed >> i & 1) {
				input_report_key(k->input, k->codes[i], keys >> i & 1);
				light |= k->codes[i] == light_key;
			}
		input_sync(k->input);
		k->reported = keys;
		if (light)
			ngage_light();
	}
	k->last = keys;
	if (!keys && !k->reported) {
		keypad_wait(k);
		keys = ~readw(k->ports + PORT_E + P_DATA) & ROW_PINS;
		for (i = 0; i < k->rockers; i++)
			keys |= keypad_genio(k) & BIT(rocker_pins[i]);
		if (!keys)
			return;
		keypad_quiet(k); /* pressed before the interrupt was on */
	}
	mod_timer(&k->poll, jiffies + POLL);
}

/*
 * ENOS changes its own bits of the mask by the driver it uses for the bus, which
 * goes by a copy of what it wrote last (table 0x50383574, register 0x16: number
 * 0x12).
 */
#define MASK_COPY ((void __iomem *)0x58004744)

static void power_quiet(bool quiet)
{
	unsigned long flags;
	u16 v;

	local_irq_save(flags);
	v = ngage_bus_read(UEM_MASK);
	v = quiet ? v | UEM_POWER : v & ~UEM_POWER;
	if (IS_ENABLED(CONFIG_NGAGE_ENOS))
		writew(v, MASK_COPY);
	ngage_bus_write(UEM_MASK, v);
	local_irq_restore(flags);
}

static void power_poll(struct work_struct *work)
{
	struct keypad *k = container_of(work, struct keypad, power.work);
	bool down = ngage_bus_read(UEM_KEYS) & UEM_KEY_DOWN;

	input_report_key(k->input, KEY_POWER, down);
	input_sync(k->input);
	if (down)
		schedule_delayed_work(&k->power, POLL);
	else
		power_quiet(false);
	/* ENOS sets the mask to its own events while it starts, some 3 s from here. */
	if (!down && k->enos_starts) {
		k->enos_starts--;
		schedule_delayed_work(&k->power, HZ);
	}
}

/*
 * Nokia's phone software takes the UEM's other events, if it runs. It would
 * take this one, too, so irq.c calls this first.
 */
static struct keypad *power_key;

bool ngage_power_irq(void)
{
	struct keypad *k = power_key;

	if (!k || !(readw(k->pending + G_PENDING(2)) & UEM_EVENT) ||
	    !(ngage_bus_read(UEM_PENDING) & UEM_POWER))
		return false;
	power_quiet(true);
	ngage_bus_write(UEM_PENDING, UEM_POWER);
	writew(UEM_EVENT, k->pending + G_PENDING(2));
	if (!light_key)
		ngage_light();
	input_report_key(k->input, KEY_POWER, 1);
	input_sync(k->input);
	schedule_delayed_work(&k->power, POLL);
	return true;
}

static irqreturn_t keypad_irq(int irq, void *data)
{
	struct keypad *k = data;

	if (ngage_power_irq())
		return IRQ_HANDLED; /* and again, if there is more */

	/* The events are pending while they are off, too. */
	if (!k->waiting ||
	    (!(readw(k->pending + G_PENDING(2)) & MATRIX_EVENT) &&
	     !(readw(k->pending + G_PENDING(3)) & k->rocker_events)))
		return IRQ_NONE;
	keypad_quiet(k);
	mod_timer(&k->poll, jiffies);
	return IRQ_HANDLED;
}

static int keypad_probe(struct platform_device *pdev)
{
	void __iomem *r[5];
	struct keypad *k;
	int i, irq, err;

	k = devm_kzalloc(&pdev->dev, sizeof(*k), GFP_KERNEL);
	if (!k)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(r); i++) {
		r[i] = devm_platform_ioremap_resource(pdev, i);
		if (IS_ERR(r[i]))
			return PTR_ERR(r[i]);
	}
	k->ports = r[0];
	k->genio = r[1];
	k->gpio = r[2];
	k->enables = r[3];
	k->pending = r[4];
	if (of_device_is_compatible(pdev->dev.of_node, "nokia,ngage-rh29-keypad")) {
		k->codes = qd_codes;
		k->cols = QD_COLS;
		k->keys = QD_KEYS;
	} else {
		k->codes = nem4_codes;
		k->cols = COLS;
		k->rockers = ROCKERS;
		k->keys = KEYS;
		k->rocker_events = ROCKER_EVENTS;
	}
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	k->input = devm_input_allocate_device(&pdev->dev);
	if (!k->input)
		return -ENOMEM;
	k->input->name = "N-Gage keys";
	k->input->id.bustype = BUS_HOST;
	__set_bit(EV_REP, k->input->evbit);
	for (i = 0; i < k->keys; i++)
		if (k->codes[i])
			input_set_capability(k->input, EV_KEY, k->codes[i]);
	input_set_capability(k->input, EV_KEY, KEY_POWER);
	timer_setup(&k->poll, keypad_poll, 0);
	INIT_DELAYED_WORK(&k->power, power_poll);

	/* Symbian left the groups on for its own drivers. */
	for (i = FIRST_GROUP; i < FIRST_GROUP + GROUPS; i++)
		writew(0xffff, k->enables + G_DISABLE(i));
	writew(CLR(ROW_PINS), k->ports + PORT_E + P_DRIVE);
	writew(SET(ROW_PINS), k->ports + PORT_E + P_IRQ);
	writew(readw(k->ports + PORT_D + P_DATA) & ~COL_PINS, k->ports + PORT_D + P_DATA);
	if (k->cols == COLS)
		writel(GPIO_COLUMN, k->gpio + GPIO_CLEAR);

	err = devm_request_irq(&pdev->dev, irq, keypad_irq, IRQF_SHARED, "keypad", k);
	if (err)
		return err;
	err = input_register_device(k->input);
	if (err)
		return err;
	mod_timer(&k->poll, jiffies);

	/*
	 * Symbian leaves its events on, and one can be there already, such as the
	 * charger's. Nobody clears those before ENOS runs, which sets both masks.
	 */
	ngage_bus_write(UEM_MASK_A, 0xffff);
	ngage_bus_write(UEM_PENDING, UEM_POWER);
	ngage_bus_write(UEM_MASK, (u16)~UEM_POWER);
	writew(UEM_EVENT, k->pending + G_PENDING(2));
	writew(UEM_EVENT, k->enables + G_ENABLE(2));
	power_key = k;
	if (IS_ENABLED(CONFIG_NGAGE_ENOS)) {
		k->enos_starts = 10; /* seconds */
		schedule_delayed_work(&k->power, HZ);
	}
	return 0;
}

static const struct of_device_id keypad_match[] = {
	{ .compatible = "nokia,ngage-keypad" },
	{ .compatible = "nokia,ngage-rh29-keypad" },
	{}
};

static struct platform_driver keypad_driver = {
	.driver = {
		.name = "ngage-keypad",
		.of_match_table = keypad_match,
		.suppress_bind_attrs = true,
	},
	.probe = keypad_probe,
};
builtin_platform_driver(keypad_driver);
