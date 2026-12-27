// SPDX-License-Identifier: GPL-2.0
/*
 * The N-Gage's Bluetooth module (LRB-2), chip 5 on the serial bus. HCI packets
 * go through a data register, 16 bits at a time. To send, the phone asks with
 * the length, writes when the module agrees, and says when it is done:
 *
 *	0x8000 | n ->	<- n		data ->
 *	0xc000 | n ->	<- 0x4000 | n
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

#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>

#include "notes.h"

#define CHIP		(5 << 5)
#define R_DATA		(CHIP | 0)	/* high byte first */
#define R_LENGTH	(CHIP | 1)	/* of the module's message */
#define R_STATUS	(CHIP | 6)	/* written: 0 holds it in reset, 1 lets it go */
#define S_MESSAGE	BIT(4)
#define S_HEADER	BIT(6)
#define S_RESET		BIT(7)		/* the reset is over */
#define R_HEADER	(CHIP | 8)
#define H_TYPE		0xc000
#define H_GO		0x0000
#define H_GOT		0x4000
#define H_ASK		0x8000
#define H_SENT		0xc000
#define R_REASON	(CHIP | 9)
#define R_WAKE		(CHIP | 10)
#define WAKE		0x8000

/* Interrupt group 3, shared with the rocker */
#define G_DISABLE	0x00
#define G_ENABLE	0x02
#define EVENT		BIT(4)

#define MAX_MESSAGE	2048

struct bt {
	struct hci_dev *hdev;
	void __iomem *enables, *pending;
	struct completion awake;
	struct sk_buff_head queue;
	struct sk_buff *sending;	/* asked for, not yet confirmed */
	bool ready;
	struct mutex lock;		/* the sending side */
	u8 message[MAX_MESSAGE];
};

/* Asks to send the next packet. */
static void bt_next(struct bt *b)
{
	if (!b->ready || b->sending)
		return;
	b->sending = skb_dequeue(&b->queue);
	if (b->sending)
		ngage_bus_write(R_HEADER, H_ASK | b->sending->len);
}

static void bt_header(struct bt *b, u16 header)
{
	const u8 *p;
	unsigned int i, n;

	if (!b->ready) {		/* the answer to the waking */
		b->ready = true;
		complete(&b->awake);
	} else if (b->sending && (header & H_TYPE) == H_GO) {
		p = b->sending->data;
		n = b->sending->len;
		for (i = 0; i < n; i += 2)
			ngage_bus_write(R_DATA, p[i] << 8 | (i + 1 < n ? p[i + 1] : 0));
		ngage_bus_write(R_HEADER, H_SENT | n);
	} else if (b->sending && (header & H_TYPE) == H_GOT) {
		kfree_skb(b->sending);
		b->sending = NULL;
	}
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
	if (n > MAX_MESSAGE) {
		b->hdev->stat.err_rx++;
		return;
	}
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
		skb = bt_skb_alloc(size, GFP_KERNEL);
		if (!skb)
			return;
		hci_skb_pkt_type(skb) = type;
		skb_put_data(skb, b->message + at, size);
		b->hdev->stat.byte_rx += size;
		hci_recv_frame(b->hdev, skb);
		at += size;
	}
}

static irqreturn_t bt_thread(int irq, void *data)
{
	struct bt *b = data;
	int tries;
	u16 status;

	for (tries = 0; tries < 50; tries++) {
		writew(EVENT, b->pending);
		status = ngage_bus_read(R_STATUS);
		if (!(status & (S_RESET | S_MESSAGE | S_HEADER)))
			break;
		if (status & S_RESET) {
			ngage_bus_read(R_REASON);
			ngage_bus_write(R_WAKE, WAKE);
		}
		if (status & S_MESSAGE)
			bt_message(b);
		mutex_lock(&b->lock);
		if (status & S_HEADER)
			bt_header(b, ngage_bus_read(R_HEADER));
		bt_next(b);
		mutex_unlock(&b->lock);
	}
	writew(EVENT, b->enables + G_ENABLE);
	return IRQ_HANDLED;
}

static irqreturn_t bt_irq(int irq, void *data)
{
	struct bt *b = data;

	if (!(readw(b->pending) & EVENT))
		return IRQ_NONE;
	writew(EVENT, b->enables + G_DISABLE);
	return IRQ_WAKE_THREAD;
}

static int bt_open(struct hci_dev *hdev)
{
	struct bt *b = hci_get_drvdata(hdev);

	b->ready = false;
	reinit_completion(&b->awake);
	ngage_bus_write(R_STATUS, 0);
	msleep(20);
	writew(EVENT, b->pending);
	writew(EVENT, b->enables + G_ENABLE);
	ngage_bus_write(R_STATUS, 1);
	if (wait_for_completion_timeout(&b->awake, 3 * HZ))
		return 0;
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
	return 0;
}

static int bt_send(struct hci_dev *hdev, struct sk_buff *skb)
{
	struct bt *b = hci_get_drvdata(hdev);
	u8 type = hci_skb_pkt_type(skb);

	if (skb_cow_head(skb, 2))
		return -ENOMEM;
	*(u8 *)skb_push(skb, 1) = 0;
	*(u8 *)skb_push(skb, 1) = type;
	hdev->stat.byte_tx += skb->len;
	skb_queue_tail(&b->queue, skb);
	mutex_lock(&b->lock);
	bt_next(b);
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
	{ }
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
