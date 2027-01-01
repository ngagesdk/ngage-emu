// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/sound on the N-Gage QD, whose ENOS does not run here. Symbian has started the
 * cellular DSP, and it goes on with its own program from the flash. This talks to it
 * as ENOS does, over two rings of words in the memory that both have, and sets the
 * amplifier in the UEM. All of it is what Nokia's software does for a ring tone on a QD
 * in the emulator. See "Cellular DSP" in docs/HARDWARE.md of ngage-emu.
 *
 * A message is a PhoNet frame: medium, receiver, sender, resource, the length of the
 * rest in two bytes, the rest. Two bytes are a word, the first one in its high half.
 * The DSP wakes up by the write to the index.
 */
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>

#include "notes.h"
#include "sound.h"

#define RING      250   /* words */
#define TO_DSP    0x000 /* the rings */
#define FROM_DSP  0x1f4
#define TO_WRITE  0x3e8 /* the indices, in words */
#define TO_READ   0x3ea
#define OUR_WRITE 0x3ec
#define OUR_READ  0x3ee

#define EVENT       BIT(10) /* of interrupt group 2: the DSP has written */
#define EVENT_OFF   0
#define EVENT_ON    2
#define PINS_SET    0x02 /* GENIO 0 to 15, write ones */
#define PINS_CLEAR  0x04
#define LOUDSPEAKER BIT(8)
#define PHONET      0x12 /* the medium */
#define DSP         0x7c
#define HEAD        6
#define LONGEST     64 /* of what is looked at */
#define STREAM      0xe8 /* resources */
#define PATH        0xf3
#define OBJECT      0x4c
#define STARTED     0x24

/* The UEM's */
#define AMPLIFIER 0x37 /* the low 4 bits: how much softer, in 3 dB */
#define AUDIO     0x2a

static void __iomem *shared, *events, *pending, *pins;
static DEFINE_SPINLOCK(lock);
static bool on;

static int dsp_send(const u8 *m, u32 n)
{
	u32 words = (n + 1) / 2, write, read, i;
	unsigned long flags;
	int tries;

	for (tries = 0; tries < 20; tries++) {
		spin_lock_irqsave(&lock, flags);
		write = readw(shared + TO_WRITE);
		read = readw(shared + TO_READ);
		if (write >= RING || read >= RING) {
			spin_unlock_irqrestore(&lock, flags);
			return -EIO;
		}
		if ((read + RING - write - 1) % RING >= words) {
			for (i = 0; i < n; i += 2) {
				writew(m[i] << 8 | (i + 1 < n ? m[i + 1] : 0), shared + TO_DSP + write * 2);
				write = (write + 1) % RING;
			}
			writew(write, shared + TO_WRITE);
			spin_unlock_irqrestore(&lock, flags);
			return 0;
		}
		spin_unlock_irqrestore(&lock, flags);
		msleep(10);
	}
	return -EBUSY;
}

int sound_send(const u8 *text, u32 n)
{
	u8 m[32] = { PHONET, DSP, 0, STREAM, 0, n + 2, 1, OBJECT };

	memcpy(m + 8, text, n);
	return dsp_send(m, 8 + n);
}

/* The DSP's side of it: two volumes, and whether there is a sound */
static void path(u8 volume1, u8 volume2, bool sound)
{
	u8 m[32] = { PHONET, DSP, 0, PATH, 0, 26, 1, 0x29, 0, 1, 5, 0x0f, volume1, volume2, 0, 0x20, 0, 0, 0, 1, 0, 0, 0xff, 0xff };

	if (sound) {
		m[15] = 0x22;
		m[18] = 1;
		m[19] = 0x0a;
	}
	dsp_send(m, sizeof(m));
}

static void uem(const u16 (*what)[2], int n)
{
	for (; n; n--, what++)
		ngage_bus_write((*what)[0], (*what)[1]);
}

void sound_path_on(void)
{
	static const u16 up[][2] = {
		{ AMPLIFIER, 0x000f },
		{ AUDIO, 0x0004 },
		{ AMPLIFIER, 0x100f },
		{ AMPLIFIER, 0x1c0f },
		{ AMPLIFIER, 0x1e0f },
		{ AMPLIFIER, 0x1eff },
		{ AMPLIFIER, 0x1ef4 },
		{ AUDIO, 0x0084 },
		{ AUDIO, 0x0094 },
	};

	path(5, 0x0b, true);
	uem(up, ARRAY_SIZE(up));
	WRITE_ONCE(on, true);
}

void sound_path_started(void)
{
	path(7, 0x0d, true);
	ngage_bus_write(AMPLIFIER, 0x1ef2); /* the loudest that Nokia's has */
}

/* Both of them: one that stays on hisses, and takes current */
void sound_path_off(void)
{
	static const u16 softer[][2] = { { AMPLIFIER, 0x1ef4 } };
	static const u16 down[][2] = {
		{ AUDIO, 0x0094 },
		{ AMPLIFIER, 0x0ef4 },
		{ AMPLIFIER, 0x0df4 },
		{ AMPLIFIER, 0x0df8 },
		{ AUDIO, 0x0084 },
		{ AUDIO, 0x0080 },
	};
	unsigned long flags;

	path(5, 0x0b, true);
	uem(softer, ARRAY_SIZE(softer));
	spin_lock_irqsave(&lock, flags);
	on = false;
	writew(LOUDSPEAKER, pins + PINS_CLEAR);
	spin_unlock_irqrestore(&lock, flags);
	uem(down, ARRAY_SIZE(down));
	path(3, 7, false);
}

/* Everything that is there. The DSP has more to say than about sounds, and its ring
 * must not stay full. */
static irqreturn_t dsp_irq(int irq, void *data)
{
	u8 m[LONGEST];
	u32 write, read, words, n, i;
	u16 w;

	if (!(readw(pending) & readw(events + EVENT_ON) & EVENT))
		return IRQ_NONE;
	spin_lock(&lock);
	writew(EVENT, pending);
	for (;;) {
		write = readw(shared + OUR_WRITE);
		read = readw(shared + OUR_READ);
		if (write >= RING || read >= RING)
			break;
		words = (write + RING - read) % RING;
		if (words < HEAD / 2)
			break;
		n = HEAD + (u32)readw(shared + FROM_DSP + (read + 2) % RING * 2);
		if ((n + 1) / 2 > words) { /* not one of its messages */
			writew(write, shared + OUR_READ);
			break;
		}
		for (i = 0; i < n && i + 1 < LONGEST; i += 2) {
			w = readw(shared + FROM_DSP + (read + i / 2) % RING * 2);
			m[i] = w >> 8;
			m[i + 1] = w;
		}
		writew((read + (n + 1) / 2) % RING, shared + OUR_READ);
		if (n < 10 || m[3] != STREAM || m[6] != OBJECT)
			continue;
		if (m[9] == STARTED && on)
			writew(LOUDSPEAKER, pins + PINS_SET);
		sound_message(m, min(n, (u32)LONGEST));
	}
	spin_unlock(&lock);
	return IRQ_HANDLED;
}

static int dsp_probe(struct platform_device *pdev)
{
	struct kthread_worker *worker;
	void __iomem *r[4];
	struct resource *res;
	int i, irq, err;
	u16 write;

	for (i = 0; i < ARRAY_SIZE(r); i++) {
		res = platform_get_resource(pdev, IORESOURCE_MEM, i);
		r[i] = res ? devm_ioremap(&pdev->dev, res->start, resource_size(res)) : NULL;
		if (!r[i])
			return -ENOMEM;
	}
	shared = r[0];
	events = r[1];
	pending = r[2];
	pins = r[3];
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	write = readw(shared + OUR_WRITE);
	if (write >= RING || readw(shared + TO_WRITE) >= RING || readw(shared + TO_READ) >= RING)
		return dev_err_probe(&pdev->dev, -ENODEV, "the DSP has not been started\n");
	writew(write, shared + OUR_READ); /* what it told Symbian's side */
	writew(EVENT, pending);
	worker = kthread_run_worker(0, "sound");
	if (IS_ERR(worker))
		return PTR_ERR(worker);
	sched_set_fifo(worker->task); /* the DSP waits 4 ms for samples */
	err = devm_request_irq(&pdev->dev, irq, dsp_irq, IRQF_SHARED, "sound", pdev);
	if (!err)
		err = sound_init(worker);
	if (err) {
		kthread_destroy_worker(worker);
		return err;
	}
	writew(EVENT, events + EVENT_ON);
	return 0;
}

static const struct of_device_id dsp_ids[] = { { .compatible = "nokia,ngage-rh29-sound" }, {} };

static struct platform_driver dsp_driver = {
	.driver = { .name = "ngage-sound", .of_match_table = dsp_ids, .suppress_bind_attrs = true },
	.probe = dsp_probe,
};
builtin_platform_driver(dsp_driver);
