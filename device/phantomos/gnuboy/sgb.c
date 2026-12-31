/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The Super Game Boy, as far as a border needs it. A game sends it commands bit by bit
 * over P1, 16 bytes a packet. To see whether there is one it asks for two players, whose
 * numbers can be read from P1 in turn. Tiles, the map and the colours of the border then
 * are 4 KB each that the game shows as a picture; they are read from the video memory
 * here. The game's own colours, sounds and programs for the Super Nintendo are left out.
 */
#include <stddef.h>
#include <string.h>

#include "defs.h"

#include "cpuregs.h"
#include "hw.h"
#include "lcd.h"
#include "loader.h"
#include "mem.h"
#include "regs.h"
#include "sgb.h"

#define PACKET 16
#define WAIT   3 /* frames until what a game sends is on its screen */
#define SHOWN  4096
#define KEPT   8  /* borders */
#define QUIET  60 /* frames without anything new until a border is seen as whole */

enum
{
    PAL01 = 0x00,
    PAL23 = 0x01,
    PAL03 = 0x02,
    PAL12 = 0x03,
    PAL_SET = 0x0A,
    PAL_TRN = 0x0B,
    MLT_REQ = 0x11,
    CHR_TRN = 0x13,
    PCT_TRN = 0x14,
    MASK_EN = 0x17
};

void pad_refresh_dmg(void); /* hw.c's own */

typedef struct Border
{
    byte tiles[2 * SHOWN], map[SHOWN];
} Border;

static struct
{
    int on;
    byte last, player, players;
    int receiving, bits, size; /* bits of the packet; bytes of the packets before it */
    byte command[7 * PACKET];
    int coming, half, wait; /* a picture with data: the command, of which tiles, frames */
    int mask, has_tiles, has_map, news;
    un16 back; /* the colour behind all */
    int quiet;
    byte colors[SHOWN];
    Border sent;
    Border kept[KEPT]; /* from here on it outlasts a reset */
    int n, at;         /* so many are kept; the one that is seen, or -1 for what is being sent */
} sgb;

void sgb_reset(void)
{
    const byte *head = rom.bank[0];

    memset(&sgb, 0, offsetof(__typeof__(sgb), kept)); /* the borders stay, as it is the same game */
    sgb.players = 1;
    sgb.last = 0x30;
    sgb.back = 0x7FFF;
    sgb.at = sgb.n - 1;
    sgb.on = !hw.cgb && head[0x146] == 0x03 && head[0x14B] == 0x33;
    if (sgb.on) {
        C = 0x14; /* as its own program leaves it, which some games look at */
    }
}

/* P1 as the game reads it: without a row of keys it has the player's number, and only
 * the first one has keys. */
void pad_refresh(void)
{
    byte keys = hw.pad;

    if (sgb.player) {
        hw.pad = 0;
    }
    pad_refresh_dmg();
    hw.pad = keys;
    if (sgb.player && (R_P1 & 0x30) == 0x30) {
        R_P1 -= sgb.player;
    }
}

static un16 two(const byte *p) { return (un16)(p[0] | p[1] << 8); }

static void command(void)
{
    const byte *c = sgb.command;

    switch (c[0] >> 3) {
    case PAL01:
    case PAL23:
    case PAL03:
    case PAL12:
        sgb.back = two(c + 1);
        sgb.news = 1;
        break;
    case PAL_SET:
        sgb.back = two(sgb.colors + (two(c + 1) & 511) * 8);
        sgb.news = 1;
        if (c[9] & 0x40) {
            sgb.mask = SGB_SHOW;
        }
        break;
    case MLT_REQ:
        sgb.players = c[1] & 1 ? (c[1] & 2 ? 4 : 2) : 1;
        sgb.player = 0;
        break;
    case PAL_TRN:
    case CHR_TRN:
    case PCT_TRN:
        sgb.coming = c[0] >> 3;
        sgb.half = c[1] & 1;
        sgb.wait = WAIT;
        break;
    case MASK_EN:
        sgb.mask = c[1] & 3;
        break;
    }
}

void sgb_write(byte b)
{
    byte was = sgb.last;

    b &= 0x30;
    if (!sgb.on || b == was) {
        return;
    }
    sgb.last = b;
    if (b & 0x20 && !(was & 0x20)) {
        sgb.player = (sgb.player + 1) & (sgb.players - 1);
    }
    if (!b) { /* a packet begins */
        sgb.receiving = 1;
        sgb.bits = 0;
        return;
    }
    if (!sgb.receiving || b == 0x30 || was != 0x30) {
        return;
    }
    if (sgb.bits < PACKET * 8) {
        byte *to = &sgb.command[sgb.size + sgb.bits / 8];

        *to = (byte)(*to >> 1 | (b == 0x10 ? 0x80 : 0));
        sgb.bits++;
        return;
    }
    sgb.receiving = 0; /* the bit behind it is a 0 */
    sgb.size = b == 0x20 ? sgb.size + PACKET : 0;
    if (sgb.size && sgb.size >= (sgb.command[0] & 7) * PACKET) {
        command();
        sgb.size = 0;
    }
}

/* The first 4 KB of tiles on the screen, row by row */
static void picture(byte *to)
{
    const byte *map = lcd.vbank[0] + (R_LCDC & 0x08 ? 0x1C00 : 0x1800);
    int i;

    for (i = 0; i < SHOWN / 16; i++) {
        int tile = map[i / 20 * 32 + i % 20];

        memcpy(to + i * 16, lcd.vbank[0] + (R_LCDC & 0x10 || tile > 127 ? tile : tile + 256) * 16, 16);
    }
}

static int has_border(void) { return sgb.has_tiles && sgb.has_map; }

/* Keeps the border that was sent, if it is another one; the oldest goes if there are too many. */
static void keep(void)
{
    int i;

    memset(sgb.sent.map + 0x700, 0, 0x100); /* what is not of the border differs without meaning */
    memset(sgb.sent.map + 0x880, 0, SHOWN - 0x880);
    for (i = 0; i < sgb.n && memcmp(&sgb.kept[i], &sgb.sent, sizeof sgb.sent); i++) {
    }
    if (i == KEPT) {
        memmove(sgb.kept, sgb.kept + 1, sizeof sgb.kept - sizeof sgb.kept[0]);
        i--;
    }
    sgb.kept[i] = sgb.sent;
    sgb.n = i < sgb.n ? sgb.n : i + 1;
    sgb.at = i;
}

int sgb_frame(void)
{
    int news;

    if (sgb.coming && R_LCDC & 0x80 && !--sgb.wait) {
        if (sgb.coming == CHR_TRN) {
            picture(sgb.sent.tiles + sgb.half * SHOWN);
            sgb.has_tiles = 1;
        } else if (sgb.coming == PCT_TRN) {
            picture(sgb.sent.map);
            sgb.has_map = 1;
        } else {
            picture(sgb.colors);
        }
        if (sgb.coming != PAL_TRN) {
            sgb.at = -1;
            sgb.quiet = 0;
        }
        sgb.coming = 0;
        sgb.news = 1;
    }
    if (sgb.at < 0 && has_border() && ++sgb.quiet == QUIET) {
        keep();
    }
    news = sgb.news && has_border();
    sgb.news = 0;
    return news;
}

int sgb_mask(void) { return sgb.mask; }
int sgb_borders(void) { return sgb.n ? sgb.n : has_border(); }
int sgb_border(void) { return sgb.at < 0 ? (sgb.n ? sgb.n - 1 : 0) : sgb.at; }

void sgb_choose(int which)
{
    if (which >= 0 && which < sgb.n) {
        sgb.at = which;
    }
}

static un16 color(un16 c) { return (un16)((c >> 1 & 15) << 8 | (c >> 6 & 15) << 4 | (c >> 11 & 15)); }

void sgb_draw(un16 *to)
{
    const Border *b = sgb.at < 0 ? &sgb.sent : &sgb.kept[sgb.at];
    int x, y;

    for (y = 0; y < SGB_HEIGHT; y++) {
        for (x = 0; x < SGB_WIDTH; x++) {
            int sx = x + SGB_X, sy = y + SGB_Y, e, row, bit, c;
            const byte *t;

            if (sx >= 48 && sx < 208 && sy >= 40 && sy < 184) {
                x = 208 - SGB_X - 1;
                continue;
            }
            e = two(b->map + (sy / 8 * 32 + sx / 8) * 2);
            row = e & 0x8000 ? 7 - sy % 8 : sy % 8;
            bit = e & 0x4000 ? sx % 8 : 7 - sx % 8;
            t = b->tiles + (e & 255) * 32 + row * 2;
            c = (t[0] >> bit & 1) | (t[1] >> bit & 1) << 1 | (t[16] >> bit & 1) << 2 | (t[17] >> bit & 1) << 3;
            /* its four palettes are 4 to 7 */
            to[y * SGB_WIDTH + x] = color(c ? two(b->map + 0x800 + ((e >> 10 & 3) * 16 + c) * 2) : sgb.back);
        }
    }
}
