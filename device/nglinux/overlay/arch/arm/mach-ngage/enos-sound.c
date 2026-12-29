// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/sound: 16-bit samples, one channel, 16000 a second, to the phone's
 * loudspeaker. The cellular DSP plays them; ENOS passes the messages on, on
 * channel 20 as for Symbian's ring tones. See docs/LINUX.md in ngage-emu.
 *
 * A write waits while more than half a second is queued. A close waits for
 * the end of the sound, unless the program was killed.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/kfifo.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include <asm/cacheflush.h>
#include <asm/memory.h>

#include "enos.h"

#define AUDIO  5 /* channels */
#define STREAM 20
#define BLOCK  (1024 * 2) /* bytes the DSP gets at a time, 64 ms */
#define ANSWER msecs_to_jiffies(1000)

/* The second byte of the DSP's messages; its answers are one higher */
#define OPEN   0x20
#define START  0x23
#define WANTED 0x26
#define FILLED 0x27
#define CLOSE  0x2a

/* Two buffers, as long as Symbian's. The DSP says which one it wants next; the
 * samples go to its start. The DSP sees the
 * memory from 0x0a060000, where its own ends, to 0x0a3fffff. The kernel's
 * variables are in between; Symbian has its buffer at 0x0a061000. */
#define SIZE         (5600 * 2)
#define DSP_SEES     0x0a060000
#define DSP_SEES_END 0x0a400000
static u8 buffer[2][SIZE] __aligned(32);
static DEFINE_KFIFO(queue, u8, 16384);
static DEFINE_MUTEX(lock);
static DECLARE_WAIT_QUEUE_HEAD(changed);
static unsigned long in_use;
static bool opened, wanted, closed, ending, stopped;
static u8 which;

static int sound_send(u32 channel, u8 resource, u8 object, const u8 *text, u32 n)
{
	u8 m[32] __aligned(4) = { 0, 0, 0, resource, n + 2, 0, 0, object };

	memcpy(m + 8, text, n);
	return enos_send(channel, m, 8 + n);
}

/*
 * ENOS's audio server. 0x00 opens something there and gets a number for it, 0x04
 * closes it. Symbian opens 1 at its start, whose number its wishes for a ring
 * tone's volumes have (0x14, 0x19 takes one back), and 0x0c for each sound.
 */
#define MINE 1 /* transactions: the answer has the same number */
#define ONE  2

static u8 mine, one; /* what ENOS gave, 0: nothing yet */

static void sound_path(const u8 *text, u32 n)
{
	sound_send(AUDIO, 0x0b, 0x4e, text, n);
}

/* What the audio server says, see enos-phonet.c */
void enos_sound_path(const u8 *m, u32 n)
{
	if (n < 11 || m[3] != 0x0b || m[9] != 0x01)
		return;
	if (m[8] == MINE)
		mine = m[10];
	else if (m[8] == ONE)
		one = m[10];
	wake_up(&changed);
}

static void sound_fill(struct work_struct *w)
{
	static const u8 filled[] = { 0, FILLED, 0, 2, BLOCK / 2 >> 8, BLOCK / 2 & 0xff };
	u8 *to;
	u32 n;

	mutex_lock(&lock);
	if (wanted && opened && !(ending && kfifo_is_empty(&queue))) {
		wanted = false;
		to = buffer[which];
		/* Without an answer the DSP plays what is still there, over and
		 * over: so silence, until there is enough again */
		n = 0;
		if (kfifo_len(&queue) >= BLOCK || ending)
			n = kfifo_out(&queue, to, BLOCK);
		memset(to + n, 0, BLOCK - n);
		__cpuc_flush_dcache_area(to, BLOCK);
		sound_send(STREAM, 0xe8, 0x4c, filled, sizeof(filled));
	}
	mutex_unlock(&lock);
	wake_up(&changed);
}
static DECLARE_WORK(fill_work, sound_fill);

static void sound_started(struct work_struct *w)
{
	static const u8 start[] = { 0, START, 0, 2, BLOCK / 2 >> 8, BLOCK / 2 & 0xff };
	/* 9 is all of it, as Symbian has it for games */
	u8 volume[] = { 0, 0x14, mine, 4, 0xff, 0xff, 0xff, 1, 3, 8, 2, 0, 0, 9, 0xff, 0xff };

	mutex_lock(&lock);
	if (opened) {
		sound_send(STREAM, 0xe8, 0x4c, start, sizeof(start));
		sound_path(volume, sizeof(volume));
	}
	mutex_unlock(&lock);
}
static DECLARE_WORK(start_work, sound_started);

/* A message on channel 20, while ENOS delivers it: nothing is sent from here. */
void enos_sound_message(const u8 *m, u32 n)
{
	if (n < 10)
		return;
	switch (m[9]) {
	case OPEN + 1:
		queue_work(system_highpri_wq, &start_work);
		break;
	case WANTED:
		which = n > 11 && m[11] == 1;
		wanted = true;
		queue_work(system_highpri_wq, &fill_work); /* the DSP waits 4 ms at most */
		break;
	case CLOSE + 1:
		stopped = true;
		wake_up(&changed);
		break;
	case OPEN + 2:  /* the DSP wants the stream closed */
	case START + 2:
		closed = true;
		wake_up(&changed);
		break;
	}
}

/* With the lock held */
static int sound_begin(void)
{
	static const u8 me[] = { MINE, 0, 0x01 }, kind[] = { ONE, 0, 0x0c };
	u8 volume1[] = { 0, 0x14, 0, 5, 0xff, 0xff, 0xff, 1, 3, 8, 5, 0, 0, 0x10, 0xff, 0xff };
	u8 volume2[] = { 0, 0x14, 0, 4, 0xff, 0xff, 0xff, 1, 3, 8, 0, 0, 0, 1, 0xff, 0xff };
	u32 at = __pa(buffer[0]), next = __pa(buffer[1]);
	u8 open[] = { 0, OPEN, 0x82, 2, SIZE / 2 >> 8, SIZE / 2 & 0xff,
		      at >> 24, at >> 16, at >> 8, at, next >> 24, next >> 16, next >> 8, next, 0, 0x46 };

	wanted = closed = false;
	memset(buffer, 0, sizeof(buffer)); /* the first one is played before it is asked for */
	__cpuc_flush_dcache_area(buffer, sizeof(buffer));
	if (sound_send(STREAM, 0xe8, 0x4c, open, sizeof(open)))
		return -EIO;
	opened = true;
	one = 0;
	if (!mine)
		sound_path(me, sizeof(me));
	sound_path(kind, sizeof(kind));
	wait_event_timeout(changed, mine && one, ANSWER / 4);
	volume1[2] = volume2[2] = mine;
	sound_path(volume1, sizeof(volume1));
	sound_path(volume2, sizeof(volume2));
	return 0;
}

static int sound_open(struct inode *i, struct file *f)
{
	if (test_and_set_bit(0, &in_use))
		return -EBUSY;
	kfifo_reset(&queue);
	ending = false;
	return 0;
}

static ssize_t sound_write(struct file *f, const char __user *from, size_t n, loff_t *at)
{
	unsigned int copied;
	size_t done = 0;
	int r;

	while (done < n) {
		mutex_lock(&lock);
		r = !opened ? sound_begin() : closed ? -EPIPE
		                                     : 0;
		if (!r)
			r = kfifo_from_user(&queue, from + done, n - done, &copied);
		mutex_unlock(&lock);
		if (r)
			return done ? done : r;
		done += copied;
		schedule_work(&fill_work);
		if (done == n)
			break;
		if (f->f_flags & O_NONBLOCK)
			return done ? done : -EAGAIN;
		if (wait_event_interruptible(changed, !kfifo_is_full(&queue) || closed))
			return done ? done : -ERESTARTSYS;
		if (closed)
			return done ? done : -EPIPE;
	}
	return done;
}

static __poll_t sound_poll(struct file *f, poll_table *wait)
{
	poll_wait(f, &changed, wait);
	return kfifo_is_full(&queue) ? 0 : EPOLLOUT;
}

static int sound_release(struct inode *i, struct file *f)
{
	static const u8 stop[] = { 0, CLOSE };
	/* Symbian's three messages after a sound; their length counts three
	 * bytes that do not come. Without them ENOS leaves the loudspeaker's
	 * amplifier on, which hisses. */
	static const u8 silent[3][13] = {
		{ 0, 0, 0, 0x0b, 10, 0, 0, 0x4e, 0, 0x19, 0, 4, 2 },
		{ 0, 0, 0, 0x0b, 10, 0, 0, 0x4e, 0, 0x19, 0, 4, 0 },
		{ 0, 0, 0, 0x0b, 10, 0, 0, 0x4e, 0, 0x19, 0, 5, 5 },
	};
	u8 end[] = { 0, 4, one };
	u8 m[16] __aligned(4);
	int k;

	if (opened && !(current->flags & PF_EXITING)) {
		ending = true;
		schedule_work(&fill_work);
		/* Until the DSP asks for more than there is */
		while (!closed && !(wanted && kfifo_is_empty(&queue)) &&
		       wait_event_interruptible_timeout(changed,
		                                        closed || (wanted && kfifo_is_empty(&queue)), ANSWER) > 0)
			;
	}
	cancel_work_sync(&start_work);
	cancel_work_sync(&fill_work);
	mutex_lock(&lock);
	if (opened) {
		stopped = false;
		sound_send(STREAM, 0xe8, 0x4c, stop, sizeof(stop));
		wait_event_timeout(changed, stopped, ANSWER);
		if (one)
			sound_path(end, sizeof(end));
		for (k = 0; k < 3; k++) {
			memcpy(m, silent[k], sizeof(silent[k]));
			m[10] = mine;
			enos_send(AUDIO, m, sizeof(silent[k]));
		}
	}
	opened = false;
	mutex_unlock(&lock);
	clear_bit(0, &in_use);
	return 0;
}

static const struct file_operations sound_ops = {
	.open = sound_open,
	.write = sound_write,
	.poll = sound_poll,
	.release = sound_release,
};

static struct miscdevice sound_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "sound",
	.fops = &sound_ops,
	.mode = 0600,
};

int __init enos_sound_init(void)
{
	if (__pa(buffer) < DSP_SEES || __pa(buffer) + sizeof(buffer) > DSP_SEES_END) {
		pr_err("enos: the DSP does not see the sound's buffer\n");
		return -ENXIO;
	}
	return misc_register(&sound_dev);
}
