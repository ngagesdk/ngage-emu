// SPDX-License-Identifier: GPL-2.0
/*
 * The NEM-4's keys. Most sit in a matrix: columns on port D 0-4 and GPIO 19,
 * rows on port E 0-5. The rocker has five GENIO lines of its own. While
 * nothing is pressed all columns are low and a key raises an interrupt; from
 * then on the lines are polled until all keys are up. The power key is the
 * UEM's and not here.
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
#define PORT_D		0x00
#define PORT_E		0x0c
#define P_DATA		0x00
#define P_DRIVE		0x02
#define P_IRQ		0x04
#define SET(b)		(b)
#define CLR(b)		((b) << 8)

#define GENIO_IN	0x0a

#define GPIO_CLEAR	0x10
#define GPIO_INPUT	0x14
#define GPIO_COLUMN	BIT(19)

/* Interrupt groups 2 to 6 all lead to this interrupt, Bluetooth's (bt.c) too. */
#define FIRST_GROUP	2
#define GROUPS		5
#define G_DISABLE(g)	(((g) - FIRST_GROUP) * 4)
#define G_ENABLE(g)	(((g) - FIRST_GROUP) * 4 + 2)
#define G_PENDING(g)	(((g) - FIRST_GROUP) * 2)
#define MATRIX_EVENT	0x04	/* group 2 */
#define ROCKER_EVENTS	0xae	/* group 3 */

#define COLS		6	/* the last one is the GPIO */
#define ROWS		6
#define COL_PINS	0x1f
#define ROW_PINS	0x3f
#define ROCKERS		5
#define KEYS		(COLS * ROWS + ROCKERS)
#define POLL		msecs_to_jiffies(20)

static const u16 codes[KEYS] = {
	/* rows E0 to E5 of a column */
	KEY_F1, KEY_BACKSPACE, 0, 0, 0, 0,			/* left softkey, C */
	KEY_MENU, 0, 0, 0, 0, 0,
	0, 0, KEY_F2, KEY_1, KEY_4, KEY_7,			/* right softkey */
	0, 0, KEY_NUMERIC_STAR, KEY_2, KEY_5, KEY_8,
	0, 0, KEY_NUMERIC_POUND, KEY_3, KEY_6, KEY_9,
	0, 0, KEY_LEFTSHIFT, KEY_0, KEY_SEND, KEY_END,		/* pencil */
	KEY_UP, KEY_RIGHT, KEY_DOWN, KEY_ENTER, KEY_LEFT,
};
static const u8 rocker_pins[ROCKERS] = { 1, 2, 10, 11, 13 };

struct keypad {
	void __iomem *ports, *genio, *gpio, *enables, *pending;
	struct input_dev *input;
	struct delayed_work work;
	u64 last, reported;
	bool waiting;	/* for the interrupt */
};

/* Pulls the given columns low and lets the others go. */
static void keypad_columns(struct keypad *k, unsigned int cols)
{
	u32 input = readl(k->gpio + GPIO_INPUT);

	writew(SET(cols & COL_PINS) | CLR(~cols & COL_PINS), k->ports + PORT_D + P_DRIVE);
	writel(cols >> 5 ? input & ~GPIO_COLUMN : input | GPIO_COLUMN, k->gpio + GPIO_INPUT);
}

static u64 keypad_scan(struct keypad *k)
{
	u64 keys = 0;
	u16 in;
	int i;

	for (i = 0; i < COLS; i++) {
		keypad_columns(k, BIT(i));
		udelay(5);
		in = ~readw(k->ports + PORT_E + P_DATA) & ROW_PINS;
		keys |= (u64)in << (i * ROWS);
	}
	keypad_columns(k, 0);
	in = ~readw(k->genio + GENIO_IN);
	for (i = 0; i < ROCKERS; i++)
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
	writew(ROCKER_EVENTS, k->pending + G_PENDING(3));
	writew(MATRIX_EVENT, k->enables + G_ENABLE(2));
	writew(ROCKER_EVENTS, k->enables + G_ENABLE(3));
}

static void keypad_quiet(struct keypad *k)
{
	k->waiting = false;
	writew(MATRIX_EVENT, k->enables + G_DISABLE(2));
	writew(ROCKER_EVENTS, k->enables + G_DISABLE(3));
}

static void keypad_poll(struct work_struct *work)
{
	struct keypad *k = container_of(work, struct keypad, work.work);
	u64 keys = keypad_scan(k), changed = keys ^ k->reported;
	int i;

	if (keys == k->last && changed) {	/* the same twice: no bouncing */
		for (i = 0; i < KEYS; i++)
			if (codes[i] && changed >> i & 1)
				input_report_key(k->input, codes[i], keys >> i & 1);
		input_sync(k->input);
		k->reported = keys;
		ngage_light();
	}
	k->last = keys;
	if (!keys && !k->reported) {
		keypad_wait(k);
		keys = ~readw(k->ports + PORT_E + P_DATA) & ROW_PINS;
		for (i = 0; i < ROCKERS; i++)
			keys |= ~readw(k->genio + GENIO_IN) & BIT(rocker_pins[i]);
		if (!keys)
			return;
		keypad_quiet(k);	/* pressed before the interrupt was on */
	}
	schedule_delayed_work(&k->work, POLL);
}

static irqreturn_t keypad_irq(int irq, void *data)
{
	struct keypad *k = data;

	/* The events are pending while they are off, too. */
	if (!k->waiting ||
	    (!(readw(k->pending + G_PENDING(2)) & MATRIX_EVENT) &&
	     !(readw(k->pending + G_PENDING(3)) & ROCKER_EVENTS)))
		return IRQ_NONE;
	keypad_quiet(k);
	schedule_delayed_work(&k->work, 0);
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
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	k->input = devm_input_allocate_device(&pdev->dev);
	if (!k->input)
		return -ENOMEM;
	k->input->name = "N-Gage keys";
	k->input->id.bustype = BUS_HOST;
	__set_bit(EV_REP, k->input->evbit);
	for (i = 0; i < KEYS; i++)
		if (codes[i])
			input_set_capability(k->input, EV_KEY, codes[i]);
	INIT_DELAYED_WORK(&k->work, keypad_poll);

	/* Symbian left the groups on for its own drivers. */
	for (i = FIRST_GROUP; i < FIRST_GROUP + GROUPS; i++)
		writew(0xffff, k->enables + G_DISABLE(i));
	writew(CLR(ROW_PINS), k->ports + PORT_E + P_DRIVE);
	writew(SET(ROW_PINS), k->ports + PORT_E + P_IRQ);
	writew(readw(k->ports + PORT_D + P_DATA) & ~COL_PINS, k->ports + PORT_D + P_DATA);
	writel(GPIO_COLUMN, k->gpio + GPIO_CLEAR);

	err = devm_request_irq(&pdev->dev, irq, keypad_irq, IRQF_SHARED, "keypad", k);
	if (err)
		return err;
	err = input_register_device(k->input);
	if (err)
		return err;
	schedule_delayed_work(&k->work, 0);
	return 0;
}

static const struct of_device_id keypad_match[] = {
	{ .compatible = "nokia,ngage-keypad" },
	{ }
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
