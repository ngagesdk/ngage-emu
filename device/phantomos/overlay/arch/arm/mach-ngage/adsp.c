// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/adsp: the NEM-4's second DSP, which plays MP3 and AAC files from the
 * memory card with its own program, its own codec and no help from here. While
 * it is open the DSP runs; what is read and written are the bytes of its serial
 * port, frames as Symbian's adspserver.exe has them. See docs/LINUX.md in
 * ngage-emu.
 *
 * The card has one bus for both of them, so only one can have it at a time. The
 * ADSP_CARD ioctl lends it to the DSP (1) and takes it back (0). When Linux wants
 * it in the meantime poll() says EPOLLPRI, and what wants it waits until it is
 * back, which mmc.c sees to itself if it takes too long.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/kfifo.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "notes.h"

#define ADSP_CARD  _IO('A', 1)
#define ADSP_CODEC _IO('A', 2) /* its supply */

#define PORTS 0x0c150000

/* Interrupt group 1 */
#define DISABLE   0x0c /* write ones */
#define ENABLE    0x0e /* write ones */
#define PENDING   0xba /* write ones to clear */
#define RECEIVED  (BIT(3) | BIT(5))
#define SENT      BIT(4)
#define WAKE_OFF  0x4a /* the port's wake-up */
#define WAKE_PORT BIT(3)

/* The second channel of the FBUS port */
#define TX          0x554 /* bits 8-15 */
#define RX          0x556
#define TX_COUNT    0x55a /* less one */
#define RATE        0x560
#define RX_POSITION 0x562 /* written in bits 4-7, read in 0-3 */
#define SET         0x56a
#define CLEAR       0x56c
#define CHANNEL_OFF 0x53a
#define CHANNEL_ON  0x53c
#define CHANNEL     BIT(1)
#define ROOM        16

/* Of both channels */
#define CONTROL  0x510
#define MODE     0x512
#define STATUS   0x514
#define SENT_ALL BIT(2)
#define PARITY   0x516
#define DIVIDER  0x518
#define FRACTION 0x52c

/* The function of the pins */
#define PINS         0x0c14f008
#define PINS_RECEIVE BIT(4) /* off while something is sent */

/* GENIO 16 to 31 */
#define PINS_SET   0x206
#define PINS_CLEAR 0x208
#define PINS_OUT   0x210
#define PINS_MODE  0x214
#define SUPPLY     BIT(0) /* 16: the DSP's pins and its flash */
#define CODEC      BIT(9) /* 25 */

static void __iomem *ports, *pins;
static DEFINE_MUTEX(one); /* who writes, or changes who has the card */
static DECLARE_WAIT_QUEUE_HEAD(changed);
static DEFINE_KFIFO(got, u8, 2048);
static atomic_t users = ATOMIC_INIT(0);
static bool on, sent, wanted, lost;

bool ngage_adsp_on(void)
{
	return READ_ONCE(on);
}

/* From mmc.c: Linux waits for the card. */
void ngage_adsp_wants_card(bool yes)
{
	WRITE_ONCE(wanted, yes);
	wake_up(&changed);
}

/*
 * Before ENOS, which has the other events of this source and does not know
 * these; true if there is something for it, too.
 */
bool ngage_adsp_irq(void)
{
	u16 events, all;
	int n = 0;

	if (!on)
		return true;
	all = readw(ports + PENDING) & readw(ports + ENABLE);
	events = all & (RECEIVED | SENT);
	if (!events)
		return true;
	writew(events, ports + PENDING);
	if (events & SENT) {
		writew(SENT, ports + DISABLE);
		sent = true;
	}
	if (events & RECEIVED) {
		for (; n < 64; n++) {
			u16 at = readw(ports + RX_POSITION);

			if ((at >> 4 & 15) == (at & 15))
				break;
			if (!kfifo_put(&got, readw(ports + RX) >> 8))
				lost = true;
		}
	}
	wake_up(&changed);
	return all & ~events;
}

static void adsp_reset_port(u16 which)
{
	writew(which, ports + SET);
	writew(which, ports + CLEAR);
}

static void adsp_sends(bool yes)
{
	u16 v = readw(pins) & ~PINS_RECEIVE;

	writew(yes ? v : v | PINS_RECEIVE, pins);
}

/*
 * As Symbian's euart1.pdd: its set-up, its opening and 115200 bit/s. Nothing of this
 * is there after a start without Symbian, and the port receives nothing then [DEV].
 */
static void adsp_port(void)
{
	writew(0x18, ports + SET);
	writew(0x1e, ports + CLEAR);
	writew(3, ports + CONTROL);
	writew(0, ports + TX);
	writew(0x410, ports + MODE);
	writew(8, ports + CONTROL);
	writew(0, ports + PARITY);
	adsp_sends(false);
	writew(7, ports + RATE);
	writew(WAKE_PORT, ports + WAKE_OFF);
	adsp_reset_port(0x10);
	adsp_reset_port(0x08);
	writew(0, ports + RATE);
	writew(CHANNEL, ports + CHANNEL_ON);
	writew(27, ports + FRACTION);
	writew(4, ports + CONTROL);
	writew(7, ports + DIVIDER);
	writew(0, ports + PARITY);
}

static void adsp_off(void)
{
	writew(RECEIVED | SENT, ports + DISABLE);
	writew(CHANNEL, ports + CHANNEL_OFF);
	on = false;
	ngage_uem_adsp(false, false);
	writew(CODEC, ports + PINS_CLEAR);
}

/*
 * The supply of the DSP's pins stays on, as Symbian leaves it: some of them are on
 * the memory card's lines, and without a supply they probably hold those down: two
 * phones lost their card after the DSP was used and this went off.
 */
static void adsp_supply(void)
{
	writew(CODEC, ports + PINS_CLEAR);
	writew(SUPPLY, ports + PINS_SET);
	writew(readw(ports + PINS_OUT) | SUPPLY | CODEC, ports + PINS_OUT);
}

static int adsp_open(struct inode *i, struct file *f)
{
	if (atomic_cmpxchg(&users, 0, 1))
		return -EBUSY;
	adsp_supply(); /* ENOS may have changed it */
	usleep_range(1000, 2000);
	adsp_port();
	while ((readw(ports + RX_POSITION) >> 4 & 15) != (readw(ports + RX_POSITION) & 15))
		readw(ports + RX);
	kfifo_reset(&got);
	wanted = lost = false;
	writew(RECEIVED | SENT, ports + PENDING);
	on = true;
	writew(RECEIVED, ports + ENABLE);
	ngage_uem_adsp(true, false); /* it starts */
	return nonseekable_open(i, f);
}

static int adsp_release(struct inode *i, struct file *f)
{
	mutex_lock(&one);
	ngage_card_lend(false);
	adsp_off();
	mutex_unlock(&one);
	atomic_set(&users, 0);
	return 0;
}

static ssize_t adsp_read(struct file *f, char __user *to, size_t n, loff_t *at)
{
	unsigned int copied;
	int r;

	while (kfifo_is_empty(&got)) {
		if (f->f_flags & O_NONBLOCK)
			return -EAGAIN;
		if (wait_event_interruptible(changed, !kfifo_is_empty(&got)))
			return -ERESTARTSYS;
	}
	r = kfifo_to_user(&got, to, n, &copied);
	return r ? r : copied;
}

static ssize_t adsp_write(struct file *f, const char __user *from, size_t n, loff_t *at)
{
	u8 part[ROOM];
	size_t done, k, i;
	ssize_t r = n;

	mutex_lock(&one);
	adsp_sends(true);
	for (done = 0; done < n; done += k) {
		k = min_t(size_t, n - done, ROOM);
		if (copy_from_user(part, from + done, k)) {
			r = -EFAULT;
			break;
		}
		sent = false;
		writew(SENT, ports + PENDING);
		writew(k - 1, ports + TX_COUNT);
		for (i = 0; i < k; i++)
			writew(part[i] << 8, ports + TX);
		writew(SENT, ports + ENABLE);
		if (!wait_event_timeout(changed, sent, HZ / 10)) {
			writew(SENT, ports + DISABLE);
			r = -ETIMEDOUT;
			break;
		}
	}
	for (i = 0; i < 20 && !(readw(ports + STATUS) & SENT_ALL); i++)
		usleep_range(100, 200);
	adsp_sends(false);
	mutex_unlock(&one);
	return r;
}

static __poll_t adsp_poll(struct file *f, poll_table *wait)
{
	poll_wait(f, &changed, wait);
	return (kfifo_is_empty(&got) ? 0 : EPOLLIN) | (READ_ONCE(wanted) ? EPOLLPRI : 0);
}

static long adsp_ioctl(struct file *f, unsigned int what, unsigned long value)
{
	int r = 0;

	mutex_lock(&one);
	switch (what) {
	case ADSP_CARD:
		r = ngage_card_lend(value);
		break;
	case ADSP_CODEC:
		writew(CODEC, ports + (value ? PINS_SET : PINS_CLEAR));
		break;
	default:
		r = -ENOTTY;
	}
	mutex_unlock(&one);
	return r;
}

static const struct file_operations adsp_ops = {
	.owner = THIS_MODULE,
	.open = adsp_open,
	.release = adsp_release,
	.read = adsp_read,
	.write = adsp_write,
	.poll = adsp_poll,
	.unlocked_ioctl = adsp_ioctl,
};

static struct miscdevice adsp_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "adsp",
	.fops = &adsp_ops,
	.mode = 0600,
};

static int __init adsp_init(void)
{
	if (ngage_qd()) /* it has none */
		return 0;
	ports = ioremap(PORTS, 0x1000);
	pins = ioremap(PINS, 2);
	if (!ports || !pins)
		return -ENOMEM;
	adsp_supply();
	ngage_uem_adsp(false, false);
	return misc_register(&adsp_dev);
}
late_initcall(adsp_init);
