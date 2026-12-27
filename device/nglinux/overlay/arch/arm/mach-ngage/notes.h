/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MACH_NGAGE_NOTES_H
#define MACH_NGAGE_NOTES_H

#include <linux/types.h>

/* Words in the on-chip RAM, which outlives a restart: see uem.c */
#define NOTE_LCD_PICTURES	0
#define NOTE_LCD_TIMEOUTS	1	/* the interface did not get idle */
#define NOTE_LCD_CONTROL	2	/* the configuration, as last read */

void ngage_note(unsigned int n, u32 value);

/* Turns the light of the display and keys on, for a while: see uem.c */
void ngage_light(void);

#endif
