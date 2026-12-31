/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What a Super Game Boy adds to a game that knows it: here, the border.
 */
#ifndef SGB_H
#define SGB_H

#include "defs.h"

/* The part of the 256 x 224 pixels that is seen: the Game Boy's 160 x 144 are at 48, 40
 * there, and at 8, 32 on the N-Gage's screen. */
#define SGB_WIDTH  176
#define SGB_HEIGHT 208
#define SGB_X      40
#define SGB_Y      8

/* What the game does with the picture while it sends something */
enum
{
    SGB_SHOW,
    SGB_FREEZE,
    SGB_BLACK,
    SGB_BLANK
};

void sgb_reset(void);
/* The game wrote b to P1. */
void sgb_write(byte b);
/* A frame is over: 1 if there is a border to draw that was not there before. */
int sgb_frame(void);
int sgb_mask(void);
/* How many borders the game has sent so far, and which one is seen, from 0. Another one is
 * seen until the game sends one. */
int sgb_borders(void);
int sgb_border(void);
void sgb_choose(int which);
/* Draws it in 0xRGB around the game's picture, which stays as it is. */
void sgb_draw(un16 *to);

#endif
