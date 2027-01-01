// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/phonet: PhoNet messages to and from ENOS, by way of the six functions
 * it exports for Symbian's drivers. See docs/LINUX.md in ngage-emu.
 *
 * ENOS has numbered channels, each a PhoNet object of the phone's operating
 * system. A read gives one message, a write takes one: first a byte with the
 * channel's number, then the message as ENOS has it (media, receiver, sender,
 * resource, 16-bit little-endian length, then as many bytes, the first two
 * the receiver's and the sender's object). The first write to a channel opens
 * it; one of the number alone does only that. Channel 20, sound, has
 * /dev/sound.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "enos.h"
#include "sound.h"

/* Exports of firmware V4.03 */
#define ENOS_RECEIVE  ((void (*)(struct handle *, u32, void *, void *))0x514a1654)
#define ENOS_SEND     ((int (*)(struct handle *, u32, const u32 *))0x514a1554)
#define ENOS_REGISTER ((void (*)(struct client *, u32))0x514a0a50)
#define ENOS_OPEN     ((void (*)(struct handle *, u32))0x514a13cc)

#define SEND_MESSAGE 4
#define FOR_MESSAGE  0 /* what a request waits for */
#define CHANNELS     26
#define SOUND        20
#define LONGEST      1024
#define WAITING      256 /* messages, then the oldest go */

/*
 * Nobody here wants what these say, but ENOS has room for 125 messages of each
 * and stops the phone when one more comes: Symbian's SystemAgent (9), which
 * hears of the battery and the network, the self tests (13) and the audio DSP (22).
 */
static const u8 unwanted[] = { 9, 13, 22 };

struct handle {
	u8 channel;
	void *vtable;
};

struct client {  /* the parts of Symbian's object that ENOS uses */
	u32 unused[5];
	void *thread;
	u32 request[4]; /* 0: none is waiting */
};

struct channel {
	struct client client;
	struct handle handle;
	u8 number;
	bool open, again;
	u32 length; /* ENOS writes it if a message is too long */
	u16 got;
	u8 data[LONGEST];
};

struct message {
	struct list_head list;
	u16 length;
	u8 data[];
};

static struct channel *channels[CHANNELS];
static LIST_HEAD(messages);
static int waiting;
static DEFINE_MUTEX(lock);
static DECLARE_WAIT_QUEUE_HEAD(arrived);

static void enos_receive_again(struct work_struct *w)
{
	struct channel *c;
	int i;

	mutex_lock(&lock);
	for (i = 0; i < CHANNELS; i++) {
		c = channels[i];
		if (!c || !c->again)
			continue;
		c->again = false;
		c->client.request[FOR_MESSAGE] = 1;
		ENOS_RECEIVE(&c->handle, FOR_MESSAGE, c->data, &c->length);
	}
	mutex_unlock(&lock);
}
static DECLARE_WORK(again_work, enos_receive_again);

/*
 * What ENOS calls to deliver, from its DFC, which is a work item here. The
 * "thread" is our channel.
 */
int enos_thread_write(struct channel *c, void *to, const u32 *descriptor, u32 offset)
{
	u32 length = descriptor[0] & 0xfffffff;
	const u8 *text;

	switch (descriptor[0] >> 28) {
	case 1:
		text = (const u8 *)descriptor[1];
		break;
	case 2:
		text = (const u8 *)descriptor[2];
		break;
	default:
		return -1;
	}
	if (to != c->data || offset || length > LONGEST)
		return -1;
	memcpy(c->data, text, length);
	c->got = length;
	return 0;
}

int enos_thread_max_length(struct channel *c, void *to)
{
	return LONGEST;
}

/* Lengths and flow control, which nobody here waits for */
int enos_thread_write_number(struct channel *c, void *to, const u32 *descriptor)
{
	return 0;
}

void enos_complete(struct client *client, u32 what, int error)
{
	struct channel *c = container_of(client, struct channel, client);
	struct message *m;

	client->request[what] = 0;
	if (what != FOR_MESSAGE)
		return;
	if (!error && c->number == SOUND) {
		sound_message(c->data, c->got);
	} else if (error) {
		pr_warn("phonet: channel %u: error %d\n", c->number, error);
	} else if (!memchr(unwanted, c->number, sizeof(unwanted))) {
		if (c->number == ENOS_AUDIO)
			enos_sound_path(c->data, c->got);
		m = kmalloc(sizeof(*m) + 1 + c->got, GFP_ATOMIC); /* ENOS is in the middle of something */
		if (m) {
			m->length = 1 + c->got;
			m->data[0] = c->number;
			memcpy(m->data + 1, c->data, c->got);
			local_irq_disable();
			list_add_tail(&m->list, &messages);
			if (++waiting > WAITING) {
				m = list_first_entry(&messages, struct message, list);
				list_del(&m->list);
				waiting--;
			} else {
				m = NULL;
			}
			local_irq_enable();
			kfree(m);
		}
		wake_up_interruptible(&arrived);
	}
	c->again = true;
	schedule_work(&again_work);
}

static struct channel *enos_channel(u32 n)
{
	struct channel *c = channels[n];

	if (c)
		return c;
	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return NULL;
	c->number = n;
	c->client.thread = c;
	ENOS_OPEN(&c->handle, n);
	ENOS_REGISTER(&c->client, n);
	c->client.request[FOR_MESSAGE] = 1;
	channels[n] = c;
	ENOS_RECEIVE(&c->handle, FOR_MESSAGE, c->data, &c->length);
	return c;
}

/* A whole message, aligned; none to open the channel alone */
int enos_send(u32 channel, const void *message, u32 n)
{
	u32 descriptor[2] = { n | 1 << 28, (u32)message };
	struct channel *c;
	int result = 0;

	mutex_lock(&lock);
	c = enos_channel(channel);
	if (!c)
		result = -ENOMEM;
	else if (n)
		result = ENOS_SEND(&c->handle, SEND_MESSAGE, descriptor) ? -EIO : 0;
	mutex_unlock(&lock);
	return result;
}

static ssize_t phonet_write(struct file *f, const char __user *from, size_t n, loff_t *at)
{
	int result;
	u32 channel;
	u8 *data;

	if (!n || n > 1 + LONGEST)
		return -EINVAL;
	data = memdup_user(from, n);
	if (IS_ERR(data))
		return PTR_ERR(data);
	/* The number, then a whole message */
	channel = data[0];
	if (channel >= CHANNELS || channel == SOUND || (n > 1 && (n < 9 || n != 7 + (data[5] | data[6] << 8)))) {
		kfree(data);
		return -EINVAL;
	}
	memmove(data, data + 1, n - 1); /* ENOS wants it aligned */
	result = enos_send(channel, data, n - 1);
	kfree(data);
	return result ? result : n;
}

static ssize_t phonet_read(struct file *f, char __user *to, size_t n, loff_t *at)
{
	struct message *m;
	ssize_t result;

	do {
		if (list_empty(&messages)) {
			if (f->f_flags & O_NONBLOCK)
				return -EAGAIN;
			if (wait_event_interruptible(arrived, !list_empty(&messages)))
				return -ERESTARTSYS;
		}
		local_irq_disable();
		m = list_first_entry_or_null(&messages, struct message, list);
		if (m) {
			list_del(&m->list);
			waiting--;
		}
		local_irq_enable();
	} while (!m);
	result = min_t(size_t, n, m->length);
	if (copy_to_user(to, m->data, result))
		result = -EFAULT;
	kfree(m);
	return result;
}

static __poll_t phonet_poll(struct file *f, poll_table *wait)
{
	poll_wait(f, &arrived, wait);
	return EPOLLOUT | (list_empty(&messages) ? 0 : EPOLLIN);
}

static const struct file_operations phonet_ops = {
	.read = phonet_read,
	.write = phonet_write,
	.poll = phonet_poll,
};

static struct miscdevice phonet_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "phonet",
	.fops = &phonet_ops,
	.mode = 0600,
};

int __init enos_phonet_init(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(unwanted); i++)
		enos_send(unwanted[i], NULL, 0);
	return misc_register(&phonet_dev);
}
