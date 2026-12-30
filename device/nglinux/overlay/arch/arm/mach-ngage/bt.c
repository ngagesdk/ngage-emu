// SPDX-License-Identifier: GPL-2.0
/*
 * The N-Gage's Bluetooth module (LRB-2), chip 5 on the serial bus. HCI packets
 * go through a data register, 16 bits at a time. To send, the phone asks with
 * the length, writes when the module agrees, and says when it is done:
 *
 *	0x8000 | n ->	<- n		data ->
 *	0xc000 | n ->	<- 0x4000 | n
 *
 * After the reset the module sends a header by itself. If that says 520 or
 * more, it has agreed to all messages up to there: it does not answer the
 * phone's question, and the data follows at once. A phone's module does so.
 *
 * The module sleeps when it has nothing to do, and wakes every 1.28 s to listen.
 * It says so in the status, and goes on only once the phone has read there that
 * it is awake or asleep: a phone that looks once does not hear from it again.
 *
 * Both ways a message is packet type, 0, HCI packet; from the module there may
 * be several in one. How Symbian's btldd.ldd does it is in ngage-emu's
 * src/core/btmod.c.
 */
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>

#include "notes.h"

#define CHIP      (5 << 5)
#define R_DATA    (CHIP | 0) /* high byte first */
#define R_LENGTH  (CHIP | 1) /* of the module's message */
#define R_STATUS  (CHIP | 6) /* written: 0 holds it in reset, 1 lets it go,
					   0 and then 2 wake it */
#define S_AWAKE   BIT(2)
#define S_UP      (S_AWAKE | BIT(3))
#define S_MESSAGE BIT(4)
#define S_TIRED   BIT(5)  /* it is going to sleep */
#define S_HEADER  BIT(6)
#define S_RESET   BIT(7)  /* the reset is over */
#define S_WAKING  BIT(8)
#define EVENTS    (S_MESSAGE | S_HEADER | S_RESET)
#define R_HEADER  (CHIP | 8)
#define H_TYPE    0xc000
#define H_GO      0x0000
#define H_GOT     0x4000
#define H_ASK     0x8000
#define H_SENT    0xc000
#define R_REASON  (CHIP | 9)
#define R_WAKE    (CHIP | 10)
#define WAKE      0x8000

/* Interrupt group 3, shared with the rocker */
#define G_DISABLE 0x00
#define G_ENABLE  0x02
#define EVENT     BIT(4)

#define MAX_MESSAGE 2048
#define MAX_SEND    520
#define MAX_PACKETS 2  /* it says 4, but with 4 on their way it fell silent */

/*
 * The module can fall silent for good. So the driver looks at it now and then,
 * and soon after it sent something, before Linux gives up on a command. If
 * nothing came for a while it asks something, sooner while a packet waits.
 * Without an answer Linux calls bt_reset().
 */
#define LOOK  (4 * HZ)
#define SOON  (HZ / 2)
#define QUIET (60 * HZ)
#define STUCK (8 * HZ)

/*
 * Linux asks for the other side's features as soon as there is a connection. If
 * the other side becomes the master first, as a PC does, the module still has that
 * to do and says "not now", for which Linux hangs up: three of four calls to a
 * bridge ended so. So the driver asks again and keeps it to itself.
 */
#define AGAIN    (HZ / 10)
#define AGAINS   10 /* Linux waits for 2 s */
/*
 * After some connections that ended at once the module takes a call and never says
 * what became of it, and then refuses all others. Only a reset helps. It ends other
 * connections, too, so not while there is one. A call has 5 s by itself.
 */
#define CALL     (9 * HZ)
#define REFUSALS 2

struct bt {
	struct hci_dev *hdev;
	struct delayed_work watch;
	unsigned long heard; /* when something came last */
	bool busy;      /* the interrupt's thread is to run */
	void __iomem *enables, *pending;
	struct completion awake;
	struct sk_buff_head queue;
	struct sk_buff *sending; /* asked for, not yet confirmed */
	bool ready;
	bool at_once;   /* does not answer H_ASK */
	bool sleeps;   /* it has said that it does */
	struct delayed_work again;
	u8 ask[5];     /* the command to be sent again */
	u8 agains;     /* how often it was */
	u8 refusals;   /* of calls, in a row */
	unsigned long called; /* when a call was taken, 0: none is on its way */
	u16 seen;   /* events read outside of the interrupt */
	struct mutex lock;  /* all from here up, and the module */
	u8 message[MAX_MESSAGE];
};

static u16 bt_look(struct bt *b)
{
	u16 status = ngage_bus_read(R_STATUS);

	b->seen |= status & EVENTS;
	return status;
}

static void bt_wake(struct bt *b)
{
	int i;

	if (!b->sleeps || (bt_look(b) & S_UP))
		return;
	ngage_bus_write(R_STATUS, 0);
	ngage_bus_write(R_STATUS, 2);
	for (i = 0; i < 100; i++) {
		usleep_range(5000, 10000);
		if (bt_look(b) & S_AWAKE)
			return;
	}
	bt_dev_err(b->hdev, "the module does not wake up");
}

static void bt_data(struct bt *b)
{
	const u8 *p = b->sending->data;
	unsigned int i, n = b->sending->len;

	for (i = 0; i < n; i += 2)
		ngage_bus_write(R_DATA, p[i] << 8 | (i + 1 < n ? p[i + 1] : 0));
	ngage_bus_write(R_HEADER, H_SENT | n);
}

/* Sends the next packet, or asks to. */
static void bt_next(struct bt *b)
{
	if (!b->ready || b->sending)
		return;
	b->sending = skb_dequeue(&b->queue);
	if (!b->sending)
		return;
	bt_wake(b);
	ngage_bus_write(R_HEADER, H_ASK | b->sending->len);
	if (b->at_once)
		bt_data(b);
}

static void bt_header(struct bt *b, u16 header)
{
	if (!b->ready) {  /* the answer to the waking */
		b->ready = true;
		b->at_once = (header & H_TYPE) == H_GO && (header & ~H_TYPE) >= MAX_SEND;
		complete(&b->awake);
	} else if (b->sending && (header & H_TYPE) == H_GO) {
		if (!b->at_once)
			bt_data(b);
	} else if (b->sending && (header & H_TYPE) == H_GOT) {
		kfree_skb(b->sending);
		b->sending = NULL;
	}
}

/* Only a reset helps; not while there is another connection than the one called. */
static void bt_stuck(struct bt *b)
{
	b->called = 0;
	b->refusals = 0;
	if (b->hdev->conn_hash.acl_num > 1)
		return;
	bt_dev_warn(b->hdev, "the module takes no calls");
	hci_reset_dev(b->hdev);
}

/* An event, before Linux gets it; false if it is not to. */
static bool bt_event(struct bt *b, const u8 *e, unsigned int size)
{
	u16 command;

	if (e[0] == HCI_EV_CONN_COMPLETE)
		b->called = 0;
	if (e[0] != HCI_EV_CMD_STATUS || size < 6)
		return true;
	command = get_unaligned_le16(e + 4);
	if (command == HCI_OP_CREATE_CONN) {
		b->called = e[2] ? 0 : jiffies | 1;
		b->refusals = e[2] == HCI_ERROR_UNSPECIFIED ? b->refusals + 1 : 0;
	} else if (command == HCI_OP_READ_REMOTE_FEATURES && e[2] == HCI_ERROR_COMMAND_DISALLOWED &&
	           b->agains < AGAINS) {
		b->agains++;
		schedule_delayed_work(&b->again, AGAIN);
		return false;
	}
	return true;
}

static void bt_message(struct bt *b)
{
	unsigned int n = ngage_bus_read(R_LENGTH), i, size, at = 0;
	struct sk_buff *skb;
	u8 type;
	u16 v;

	for (i = 0; i < n; i += 2) {
		v = ngage_bus_read(R_DATA);
		if (i + 1 < MAX_MESSAGE) {
			b->message[i] = v >> 8;
			b->message[i + 1] = v;
		}
	}
	b->heard = jiffies;
	if (n > MAX_MESSAGE) {
		b->hdev->stat.err_rx++;
		return;
	}
	if (n >= 13 && b->message[2] == HCI_EV_CMD_COMPLETE &&
	    get_unaligned_le16(b->message + 5) == HCI_OP_READ_BUFFER_SIZE &&
	    b->message[11] > MAX_PACKETS)
		b->message[11] = MAX_PACKETS;
	while (at + 4 <= n) {
		type = b->message[at];
		at += 2;
		if (type == HCI_EVENT_PKT)
			size = 2 + b->message[at + 1];
		else if (type == HCI_ACLDATA_PKT && at + 4 <= n)
			size = 4 + (b->message[at + 2] | b->message[at + 3] << 8);
		else
			size = n;
		if (at + size > n) {
			b->hdev->stat.err_rx++;
			return;
		}
		if (type == HCI_EVENT_PKT && !bt_event(b, b->message + at, size)) {
			at += size;
			continue;
		}
		skb = bt_skb_alloc(size, GFP_KERNEL);
		if (!skb)
			return;
		hci_skb_pkt_type(skb) = type;
		skb_put_data(skb, b->message + at, size);
		b->hdev->stat.byte_rx += size;
		hci_recv_frame(b->hdev, skb);
		at += size;
	}
	if (b->refusals >= REFUSALS)
		bt_stuck(b);
}

/* With the lock */
static void bt_events(struct bt *b)
{
	int tries;
	u16 status;

	for (tries = 0; tries < 50; tries++) {
		writew(EVENT, b->pending);
		status = ngage_bus_read(R_STATUS);
		if (status & (S_WAKING | S_TIRED))
			b->sleeps = true;
		if (status & S_RESET) {
			ngage_bus_read(R_REASON);
			ngage_bus_write(R_WAKE, WAKE);
		}
		status |= b->seen;
		b->seen = 0;
		if (status & S_MESSAGE)
			bt_message(b);
		if (status & S_HEADER)
			bt_header(b, ngage_bus_read(R_HEADER));
		bt_next(b);
		/* Times as Symbian waits. */
		if ((status & S_WAKING) && !(status & S_AWAKE)) {
			usleep_range(9000, 12000);
		} else if (status & S_TIRED) {
			usleep_range(1000, 2000);
			bt_look(b);
			if (!b->seen)
				break;
		} else if (!(status & EVENTS)) {
			break;
		}
	}
}

static irqreturn_t bt_thread(int irq, void *data)
{
	struct bt *b = data;

	mutex_lock(&b->lock);
	bt_events(b);
	b->busy = false;
	mutex_unlock(&b->lock);
	writew(EVENT, b->enables + G_ENABLE);
	return IRQ_HANDLED;
}

static irqreturn_t bt_irq(int irq, void *data)
{
	struct bt *b = data;

	if (!(readw(b->pending) & EVENT))
		return IRQ_NONE;
	writew(EVENT, b->enables + G_DISABLE);
	b->busy = true;
	return IRQ_WAKE_THREAD;
}

static void bt_watch(struct work_struct *w)
{
	struct bt *b = container_of(to_delayed_work(w), struct bt, watch);
	bool ask = false, on;

	mutex_lock(&b->lock);
	on = b->ready;
	if (on && !b->busy) {
		bt_look(b);
		if (b->seen) {
			bt_dev_warn(b->hdev, "no interrupt for %02x", b->seen);
			bt_events(b);
		}
		if (b->called && time_after(jiffies, b->called + CALL))
			bt_stuck(b);
		ask = time_after(jiffies, b->heard + (b->sending ? STUCK : QUIET));
		if (ask)
			b->heard = jiffies;
	}
	mutex_unlock(&b->lock);
	if (ask) /* anything that has an answer */
		hci_send_cmd(b->hdev, HCI_OP_READ_BD_ADDR, 0, NULL);
	if (on)
		mod_delayed_work(system_wq, &b->watch, ask ? SOON : LOOK);
}

/* With the lock. The packet has room for the two bytes before it. */
static void bt_queue(struct bt *b, struct sk_buff *skb, u8 type)
{
	*(u8 *)skb_push(skb, 1) = 0;
	*(u8 *)skb_push(skb, 1) = type;
	b->hdev->stat.byte_tx += skb->len;
	skb_queue_tail(&b->queue, skb);
	bt_next(b);
	if (b->ready)
		mod_delayed_work(system_wq, &b->watch, SOON);
}

static void bt_again(struct work_struct *w)
{
	struct bt *b = container_of(to_delayed_work(w), struct bt, again);
	struct sk_buff *skb = bt_skb_alloc(sizeof(b->ask), GFP_KERNEL);

	if (!skb)
		return;
	mutex_lock(&b->lock);
	if (b->ready) {
		skb_put_data(skb, b->ask, sizeof(b->ask));
		bt_queue(b, skb, HCI_COMMAND_PKT);
		skb = NULL;
	}
	mutex_unlock(&b->lock);
	kfree_skb(skb);
}

/* Linux had no answer to a command. */
static void bt_reset(struct hci_dev *hdev)
{
	struct bt *b = hci_get_drvdata(hdev);

	if (test_bit(HCI_INIT, &hdev->flags))
		return; /* has its own end */
	bt_dev_err(hdev, "the module is silent: status %02x, reason %x, %s", ngage_bus_read(R_STATUS),
	           ngage_bus_read(R_REASON), b->sending ? "a packet waits" : "nothing waits");
	hci_reset_dev(hdev);
}

static int bt_open(struct hci_dev *hdev)
{
	struct bt *b = hci_get_drvdata(hdev);

	b->ready = false;
	b->sleeps = false;
	b->seen = 0;
	b->called = 0;
	b->refusals = 0;
	reinit_completion(&b->awake);
	ngage_bus_write(R_STATUS, 0);
	msleep(20);
	writew(EVENT, b->pending);
	writew(EVENT, b->enables + G_ENABLE);
	ngage_bus_write(R_STATUS, 1);
	if (wait_for_completion_timeout(&b->awake, 3 * HZ)) {
		b->heard = jiffies;
		schedule_delayed_work(&b->watch, LOOK);
		return 0;
	}
	bt_dev_err(hdev, "the module does not start, status %04x", ngage_bus_read(R_STATUS));
	writew(EVENT, b->enables + G_DISABLE);
	ngage_bus_write(R_STATUS, 0);
	return -ETIMEDOUT;
}

static int bt_flush(struct hci_dev *hdev)
{
	struct bt *b = hci_get_drvdata(hdev);

	skb_queue_purge(&b->queue);
	return 0;
}

static int bt_close(struct hci_dev *hdev)
{
	struct bt *b = hci_get_drvdata(hdev);

	mutex_lock(&b->lock);
	b->ready = false;
	writew(EVENT, b->enables + G_DISABLE);
	ngage_bus_write(R_STATUS, 0);
	skb_queue_purge(&b->queue);
	kfree_skb(b->sending);
	b->sending = NULL;
	mutex_unlock(&b->lock);
	cancel_delayed_work_sync(&b->watch);
	cancel_delayed_work_sync(&b->again);
	return 0;
}

static int bt_send(struct hci_dev *hdev, struct sk_buff *skb)
{
	struct bt *b = hci_get_drvdata(hdev);
	u8 type = hci_skb_pkt_type(skb);

	if (skb_cow_head(skb, 2))
		return -ENOMEM;
	mutex_lock(&b->lock);
	if (type == HCI_COMMAND_PKT && skb->len == sizeof(b->ask) &&
	    get_unaligned_le16(skb->data) == HCI_OP_READ_REMOTE_FEATURES) {
		memcpy(b->ask, skb->data, sizeof(b->ask));
		b->agains = 0;
	}
	bt_queue(b, skb, type);
	mutex_unlock(&b->lock);
	return 0;
}

static void __iomem *bt_map(struct platform_device *pdev, int i)
{
	struct resource *r = platform_get_resource(pdev, IORESOURCE_MEM, i);

	return r ? devm_ioremap(&pdev->dev, r->start, resource_size(r)) : NULL;
}

static int bt_probe(struct platform_device *pdev)
{
	struct hci_dev *hdev;
	struct bt *b;
	int irq, err;

	b = devm_kzalloc(&pdev->dev, sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	/* Not reserved: they are the keys' registers as well. */
	b->enables = bt_map(pdev, 0);
	b->pending = bt_map(pdev, 1);
	if (!b->enables || !b->pending)
		return -ENOMEM;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	init_completion(&b->awake);
	skb_queue_head_init(&b->queue);
	mutex_init(&b->lock);
	INIT_DELAYED_WORK(&b->watch, bt_watch);
	INIT_DELAYED_WORK(&b->again, bt_again);

	hdev = hci_alloc_dev();
	if (!hdev)
		return -ENOMEM;
	b->hdev = hdev;
	hdev->bus = HCI_VIRTUAL;
	hci_set_drvdata(hdev, b);
	SET_HCIDEV_DEV(hdev, &pdev->dev);
	hdev->open = bt_open;
	hdev->close = bt_close;
	hdev->flush = bt_flush;
	hdev->send = bt_send;
	hdev->reset = bt_reset;
	/* It is reset when opened; Symbian sends no HCI reset after that. */
	hci_set_quirk(hdev, HCI_QUIRK_RESET_ON_CLOSE);

	writew(EVENT, b->enables + G_DISABLE);
	err = devm_request_threaded_irq(&pdev->dev, irq, bt_irq, bt_thread, IRQF_SHARED,
	                                "bluetooth", b);
	if (!err)
		err = hci_register_dev(hdev);
	if (err < 0)
		hci_free_dev(hdev);
	return err < 0 ? err : 0;
}

static const struct of_device_id bt_match[] = {
	{ .compatible = "nokia,ngage-bluetooth" },
	{}
};

static struct platform_driver bt_driver = {
	.driver = {
		.name = "ngage-bluetooth",
		.of_match_table = bt_match,
		.suppress_bind_attrs = true,
	},
	.probe = bt_probe,
};
builtin_platform_driver(bt_driver);
