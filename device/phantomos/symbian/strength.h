/* How hard the motor shakes the phone in games, as Settings has it. The line
 * "vibration" of settings.txt is the number of one of these; off is the first.
 * ENOS makes 6 to 15 of a game's per cent, and games ask for all of it. */
#ifndef STRENGTH_H
#define STRENGTH_H

#define VIBRATION_MOST  3
#define VIBRATION_USUAL 2
#define VIBRATION_LEAST 6 /* with less the motor may not start */

static const unsigned char vibration_strength[VIBRATION_MOST + 1] = { 0, 7, 10, 15 };

#endif
