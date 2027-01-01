// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/sound on the first N-Gage: ENOS passes the DSP's messages on, on channel 20
 * as for Symbian's ring tones, and its audio server sees to the amplifier.
 */
#include <linux/jiffies.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/wait.h>

#include "enos.h"
#include "sound.h"

#define AUDIO  5 /* channels */
#define STREAM 20
#define ANSWER msecs_to_jiffies(250)

static DECLARE_WAIT_QUEUE_HEAD(given);

static int send(u32 channel, u8 resource, u8 object, const u8 *text, u32 n)
{
	u8 m[32] __aligned(4) = { 0, 0, 0, resource, n + 2, 0, 0, object };

	memcpy(m + 8, text, n);
	return enos_send(channel, m, 8 + n);
}

int sound_send(const u8 *text, u32 n)
{
	return send(STREAM, 0xe8, 0x4c, text, n);
}

/*
 * ENOS's audio server. 0x00 opens something there and gets a number for it, 0x04
 * closes it. Symbian opens 1 at its start, whose number its wishes for a ring
 * tone's volumes have (0x14, 0x19 takes one back), and 0x0c for each sound.
 */
#define MINE 1 /* transactions: the answer has the same number */
#define ONE  2

static u8 mine, one; /* what ENOS gave, 0: nothing yet */

static void path(const u8 *text, u32 n)
{
	send(AUDIO, 0x0b, 0x4e, text, n);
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
	wake_up(&given);
}

void sound_path_on(void)
{
	static const u8 me[] = { MINE, 0, 0x01 }, kind[] = { ONE, 0, 0x0c };
	u8 volume1[] = { 0, 0x14, 0, 5, 0xff, 0xff, 0xff, 1, 3, 8, 5, 0, 0, 0x10, 0xff, 0xff };
	u8 volume2[] = { 0, 0x14, 0, 4, 0xff, 0xff, 0xff, 1, 3, 8, 0, 0, 0, 1, 0xff, 0xff };

	one = 0;
	if (!mine)
		path(me, sizeof(me));
	path(kind, sizeof(kind));
	wait_event_timeout(given, mine && one, ANSWER);
	volume1[2] = volume2[2] = mine;
	path(volume1, sizeof(volume1));
	path(volume2, sizeof(volume2));
}

void sound_path_started(void)
{
	/* 9 is all of it, as Symbian has it for games */
	u8 volume[] = { 0, 0x14, mine, 4, 0xff, 0xff, 0xff, 1, 3, 8, 2, 0, 0, 9, 0xff, 0xff };

	path(volume, sizeof(volume));
}

void sound_path_off(void)
{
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

	if (one)
		path(end, sizeof(end));
	for (k = 0; k < 3; k++) {
		memcpy(m, silent[k], sizeof(silent[k]));
		m[10] = mine;
		enos_send(AUDIO, m, sizeof(silent[k]));
	}
}
