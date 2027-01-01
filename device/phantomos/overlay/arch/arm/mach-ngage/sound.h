/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MACH_NGAGE_SOUND_H
#define MACH_NGAGE_SOUND_H

#include <linux/types.h>

struct kthread_worker;

/* sound.c. The worker is the one that may send. */
int sound_init(struct kthread_worker *w);
void sound_message(const u8 *message, u32 n); /* the DSP's answers, with interrupts off */

/* enos-sound.c or dsp-sound.c, with sound.c's lock held */
int sound_send(const u8 *text, u32 n); /* about the stream: its second byte says what */
void sound_path_on(void);              /* the stream is open; may wait */
void sound_path_started(void);
void sound_path_off(void); /* the stream is closed */

#endif
