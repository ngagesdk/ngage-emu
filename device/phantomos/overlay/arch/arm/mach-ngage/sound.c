// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/sound: 16-bit samples, one channel, 16000 a second, to the phone's
 * loudspeaker. The cellular DSP plays them. How it gets its messages, and who sees
 * to the amplifier, is in enos-sound.c for the first N-Gage and in dsp-sound.c for
 * the QD. See docs/LINUX.md in ngage-emu.
 *
 * A write waits while more than half a second is queued. A close waits for
 * the end of the sound, unless the program was killed. SNDCTL_DSP_GETODELAY says
 * how many bytes are still to be heard, as OSS has it, and SNDCTL_DSP_RESET drops
 * what the DSP does not have yet.
 *
 * One program at a time has it, and others get EBUSY. With O_EXCL it is taken away from
 * that one, whose writes end with EPIPE: a call has to ring while a game stands still.
 *
 * For a program that does not wait the queue grows when it writes more at once: a
 * game's blocks of a second would lose the half of it.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/kfifo.h>
#include <linux/kthread.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/soundcard.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>

#include <asm/cacheflush.h>
#include <asm/memory.h>

#include "notes.h"
#include "sound.h"

#define BLOCK  (1024 * 2) /* bytes the DSP gets at a time, 64 ms */
#define SHORT  (512 * 2)  /* and when there are fewer, at least so many */
#define EARLY  4000       /* microseconds, so long before their time it asks for them */
#define US(n)  ((n) * 125 / 4) /* how long so many bytes last, in microseconds */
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
#define LONG (128 * 1024) /* 4 seconds */
static u8 small[16384], *big;
static DECLARE_KFIFO_PTR(queue, u8);
static DEFINE_MUTEX(lock);
static DECLARE_WAIT_QUEUE_HEAD(changed);
static DEFINE_MUTEX(owners);
static struct file *owner; /* who has it */
static bool opened, wanted, closed, ending, stopped;
/* The worker must not wait for the lock while that waits for ENOS: so nothing is
 * queued for it then */
static bool beginning, answered, finishing;
static u8 which;
static struct kthread_worker *worker;
static ktime_t asked, end; /* when the DSP asked, and until when it has samples */

bool ngage_sound_open(void)
{
	return READ_ONCE(opened);
}

static void sound_fill(struct kthread_work *w)
{
	u8 filled[] = { 0, FILLED, 0, 2, 0, 0 };
	u32 n, length;
	u8 *to;

	mutex_lock(&lock);
	if (wanted && opened && !(ending && kfifo_is_empty(&queue))) {
		wanted = false;
		to = buffer[which];
		/* Without an answer the DSP plays what is still there, over and
		 * over. With less than a block it gets that, and asks again
		 * sooner; only when that is hardly anything silence follows */
		n = kfifo_out(&queue, to, BLOCK);
		length = max(n, (u32)SHORT);
		memset(to + n, 0, length - n);
		__cpuc_flush_dcache_area(to, length);
		filled[4] = length / 2 >> 8;
		filled[5] = length / 2 & 0xff;
		end = ktime_add_us(asked, EARLY + US(length));
		sound_send(filled, sizeof(filled));
	}
	mutex_unlock(&lock);
	wake_up(&changed);
}
static DEFINE_KTHREAD_WORK(fill_work, sound_fill);

static void sound_started(struct kthread_work *w)
{
	static const u8 start[] = { 0, START, 0, 2, BLOCK / 2 >> 8, BLOCK / 2 & 0xff };

	mutex_lock(&lock);
	if (opened) {
		sound_send(start, sizeof(start));
		sound_path_started();
	}
	mutex_unlock(&lock);
}
static DEFINE_KTHREAD_WORK(start_work, sound_started);

/* The DSP's, as it comes: nothing is sent from here. */
void sound_message(const u8 *m, u32 n)
{
	if (n < 10)
		return;
	switch (m[9]) {
	case OPEN + 1:
		if (beginning)
			answered = true;
		else if (!finishing)
			kthread_queue_work(worker, &start_work);
		break;
	case WANTED:
		which = n > 11 && m[11] == 1;
		wanted = true;
		asked = ktime_get();
		if (!finishing) /* the DSP waits 4 ms at most */
			kthread_queue_work(worker, &fill_work);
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
	u32 at = __pa(buffer[0]), next = __pa(buffer[1]);
	u8 open[] = { 0, OPEN, 0x82, 2, SIZE / 2 >> 8, SIZE / 2 & 0xff,
	              at >> 24, at >> 16, at >> 8, at, next >> 24, next >> 16, next >> 8, next, 0, 0x46 };

	wanted = closed = answered = finishing = false;
	beginning = true;
	end = ktime_add_us(ktime_get(), US(BLOCK));
	memset(buffer, 0, sizeof(buffer)); /* the first one is played before it is asked for */
	__cpuc_flush_dcache_area(buffer, sizeof(buffer));
	if (sound_send(open, sizeof(open))) {
		beginning = false;
		return -EIO;
	}
	opened = true;
	sound_path_on();
	beginning = false;
	barrier(); /* what the DSP says interrupts this, and is not interrupted */
	if (answered)
		kthread_queue_work(worker, &start_work);
	return 0;
}

/* With the lock held */
static void sound_longer(void)
{
	u32 n;

	big = vmalloc(LONG);
	if (!big)
		return;
	n = kfifo_out(&queue, big + LONG / 2, sizeof(small));
	kfifo_init(&queue, big, LONG);
	kfifo_in(&queue, big + LONG / 2, n);
}

static ssize_t sound_write(struct file *f, const char __user *from, size_t n, loff_t *at)
{
	unsigned int copied;
	size_t done = 0;
	int r;

	while (done < n) {
		mutex_lock(&lock);
		r = owner != f || (opened && closed) ? -EPIPE : opened ? 0
		                                                       : sound_begin();
		if (!r && !big && f->f_flags & O_NONBLOCK && n - done > kfifo_avail(&queue))
			sound_longer();
		if (!r)
			r = kfifo_from_user(&queue, from + done, n - done, &copied);
		mutex_unlock(&lock);
		if (r)
			return done ? done : r;
		done += copied;
		kthread_queue_work(worker, &fill_work);
		if (done == n)
			break;
		if (f->f_flags & O_NONBLOCK)
			return done ? done : -EAGAIN;
		if (wait_event_interruptible(changed, !kfifo_is_full(&queue) || closed || owner != f))
			return done ? done : -ERESTARTSYS;
		if (closed || owner != f)
			return done ? done : -EPIPE;
	}
	return done;
}

static __poll_t sound_poll(struct file *f, poll_table *wait)
{
	poll_wait(f, &changed, wait);
	if (owner != f)
		return EPOLLOUT | EPOLLERR;
	return kfifo_is_full(&queue) ? 0 : EPOLLOUT;
}

/* How long until a sample that is written now is heard, in bytes */
static long sound_ioctl(struct file *f, unsigned int what, unsigned long to)
{
	s64 left;
	int n;

	if (what != SNDCTL_DSP_GETODELAY && what != SNDCTL_DSP_RESET)
		return -ENOTTY;
	mutex_lock(&lock);
	if (owner != f) {
		mutex_unlock(&lock);
		return -EPIPE;
	}
	if (what == SNDCTL_DSP_RESET) {
		kfifo_reset(&queue);
		mutex_unlock(&lock);
		return 0;
	}
	left = ktime_us_delta(end, ktime_get());
	n = kfifo_len(&queue);
	mutex_unlock(&lock);
	if (left > 0)
		n += min_t(s64, left, 1000000) * 4 / 125 & ~1;
	return put_user(n, (int __user *)to);
}

/* With owners held: ends the sound of who has it, and nobody has it then */
static void sound_stop(void)
{
	static const u8 stop[] = { 0, CLOSE };

	mutex_lock(&lock); /* no write is in the middle */
	owner = NULL;
	closed = finishing = true;
	mutex_unlock(&lock);
	wake_up(&changed); /* one that waits */
	kthread_cancel_work_sync(&start_work);
	kthread_cancel_work_sync(&fill_work);
	mutex_lock(&lock);
	if (opened) {
		stopped = false;
		sound_send(stop, sizeof(stop));
		wait_event_timeout(changed, stopped, ANSWER);
		sound_path_off();
	}
	opened = false;
	kfifo_init(&queue, small, sizeof(small));
	vfree(big);
	big = NULL;
	mutex_unlock(&lock);
}

static int sound_open(struct inode *i, struct file *f)
{
	int r = 0;

	mutex_lock(&owners);
	if (owner && !(f->f_flags & O_EXCL)) {
		r = -EBUSY;
	} else {
		if (owner)
			sound_stop();
		kfifo_init(&queue, small, sizeof(small));
		ending = false;
		owner = f;
	}
	mutex_unlock(&owners);
	return r;
}

static int sound_release(struct inode *i, struct file *f)
{
	if (owner == f && opened && !(current->flags & PF_EXITING)) {
		ending = true;
		kthread_queue_work(worker, &fill_work);
		/* Until the DSP asks for more than there is */
		while (owner == f && !closed && !(wanted && kfifo_is_empty(&queue)) &&
		       wait_event_interruptible_timeout(changed,
		                                        owner != f || closed || (wanted && kfifo_is_empty(&queue)), ANSWER) > 0)
			;
	}
	mutex_lock(&owners);
	if (owner == f)
		sound_stop();
	mutex_unlock(&owners);
	return 0;
}

static const struct file_operations sound_ops = {
	.open = sound_open,
	.write = sound_write,
	.poll = sound_poll,
	.unlocked_ioctl = sound_ioctl,
	.release = sound_release,
};

static struct miscdevice sound_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "sound",
	.fops = &sound_ops,
	.mode = 0600,
};

int sound_init(struct kthread_worker *w)
{
	worker = w;
	if (__pa(buffer) < DSP_SEES || __pa(buffer) + sizeof(buffer) > DSP_SEES_END) {
		pr_err("sound: the DSP does not see the sound's buffer\n");
		return -ENXIO;
	}
	return misc_register(&sound_dev);
}
