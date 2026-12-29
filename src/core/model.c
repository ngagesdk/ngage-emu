/* ngage-emu: the N-Gage's models (see model.h). */
#include "model.h"

#include <string.h>

/* [DEV] The NEM-4: three 64 Mbit AMD chips, one per 32 MB chip select
 * (docs/HARDWARE.md, "Flash").
 * [FILE][ROM] The RH-29 has two: a 128 Mbit one at 0, which its firmware
 * files fill to 0x00F8EFFF, and a 64 Mbit one at 0x02000000 whose upper half
 * is C:. The bootstrap (V4.60, table at 0x744) maps the same, and the
 * service manual's parts list has a 128 Mbit (D311) and a 64 Mbit (D312)
 * chip.
 * Nokia fitted several makes. [DEV] An RH-29 with V4.10 keeps the types 0x11
 * and 0x10 for its two chips (0x804040C0), which the bootstrap (flash
 * 0x5A44) gives for Samsung's 00EC with 22F8 and 22FA; it looks at no other
 * word. [ROM] medint.pdd takes the top 64 KB of the second as 8 KB sectors
 * (0x503805F4). [DS] That is Samsung's K8S6415ET (135 blocks) and K8S2815ET,
 * whose data sheet (K8S2815ET(B)C, revision 1.2) has 16 banks, eight boot
 * sectors of 8 KB, word 03 zero and these times. [HYP] It is of a later die,
 * which answers 2404; the 64 Mbit part has 16 banks and the same times.
 * [DEV] The line fills: 47 cycles for a load that misses on the NEM-4 and 44
 * on the RH-29, from either of its chips, 68 and [HYP: two lines] 65 for a
 * fetch (ngbench cpu2.txt, cpu7.txt). */
#define NEM4_SECTORS 0x00004000u, 400000u, 400000u, 5000000u, 46, 67, 0
#define RH29_SECTORS 0x00002000u, 700000u, 200000u, 14000000u, 43, 64, 1

static const NgModel models[NG_MODEL_COUNT] = {
    {
        NG_MODEL_NEM4,
        "N-Gage",
        "NEM-4",
        3,
        {
            { "flash0", 0x00000000u, 0x00800000u, 0x00000000u, 0x00200000u, NEM4_SECTORS, { 0x0001, 0x257E, 0x2502, 0x2500, 0x0040 }, 1 },
            { "flash1", 0x02000000u, 0x00800000u, 0x00800000u, 0x00200000u, NEM4_SECTORS, { 0x0001, 0x257E, 0x2502, 0x2500, 0x0040 }, 0 },
            { "flash2", 0x04000000u, 0x00800000u, 0x01000000u, 0x00200000u, NEM4_SECTORS, { 0x0001, 0x257E, 0x2502, 0x2500, 0x0040 }, 0 },
        },
        0x007F0000u,
        0x00C00000u,
        1,
        12,
        0,
        0x0082,
        { 0x3C56, 0x119F },
        "BL-5C",
        1020,
        0x0442,
        0x7F00,
        1437,
        795,
        0,
        { 0xBABF6DFFu, 0x001D4CFFu, 0x003D6DFFu },
        0x00800000u,
        { { 18, 50 }, { 6, 0 }, { 6, 6 }, { 6, 6 }, 16, 36, 4, 0 },
        3u * 32768u / 2u,
        "nem440.3c1 and nem440.326",
    },
    {
        NG_MODEL_RH29,
        "N-Gage QD",
        "RH-29",
        2,
        {
            { "flash0", 0x00000000u, 0x01000000u, 0x00000000u, 0x00100000u, RH29_SECTORS, { 0x00EC, 0x22F8, 0x0000, 0x0000, 0x0000 }, 0 },
            { "flash1", 0x02000000u, 0x00800000u, 0x01000000u, 0x00080000u, RH29_SECTORS, { 0x00EC, 0x22FA, 0x0000, 0x0000, 0x0000 }, 0 },
        },
        0x00FF0000u,
        0x01400000u,
        0,
        16,
        0x00290000u,
        0x1081,
        { 0x3450, 0x021E },
        "BL-6C",
        1070,
        0x0461,
        0x6E00,
        1359,
        797,
        0x0A00,
        { 0xBABF77FFu, 0x001D52FFu, 0x003D73FFu },
        0x000C0000u,
        { { 16, 67 }, { 4, 12 }, { 4, 18 }, { 3, 29 }, 14, 26, 5, 1 },
        5u * 32768u / 2u,
        "RH2946.0C1 and RH2946.0S5",
    },
};

const NgModel *ng_model(NgModelId id) { return &models[id]; }

/* [FILE] ENOS keeps its version as text, "V SLSW_4_60\n18-10-2005\nRH-29\n(c)
 * NMP.", in the plain part of the first chip on both models (at 0x41B2AF in
 * V4.60 for the RH-29, 0x418B8C in V4.03 for the NEM-4). */
#define VERSION_SPAN 0x00700000u

const NgModel *ng_model_of_image(const u8 *image)
{
    static const char text[] = "\nRH-29\n";
    const u8 *p = image, *end = image + VERSION_SPAN;
    while ((p = (const u8 *)memchr(p, text[0], (size_t)(end - p))) != NULL) {
        if (!memcmp(p, text, sizeof text - 1)) {
            return &models[NG_MODEL_RH29];
        }
        p++;
    }
    return &models[NG_MODEL_NEM4];
}

/* The kernel itself is compressed, so its drivers' names do not show. */
#define TREE_SPAN 0x4000u

const NgModel *ng_model_of_linux(const u8 *image, size_t size)
{
    static const char name[] = "nokia,ngage-rh29";
    size_t at = size > TREE_SPAN ? size - TREE_SPAN : 0;
    for (; at + sizeof name <= size; at++) {
        if (!memcmp(image + at, name, sizeof name)) {
            return &models[NG_MODEL_RH29];
        }
    }
    return &models[NG_MODEL_NEM4];
}

long ng_model_offset(const NgModel *m, u32 pa)
{
    int i;
    for (i = 0; i < m->chips; i++) {
        const NgFlashPart *c = &m->chip[i];
        if (pa - c->base < c->size) {
            return (long)(c->image + (pa - c->base));
        }
    }
    return -1;
}

const NgModel *ng_model_of_address(u32 pa)
{
    int nem = ng_model_offset(&models[NG_MODEL_NEM4], pa) >= 0, qd = ng_model_offset(&models[NG_MODEL_RH29], pa) >= 0;
    if (nem == qd) {
        return NULL;
    }
    return &models[nem ? NG_MODEL_NEM4 : NG_MODEL_RH29];
}

int ng_model_chip(const NgModel *m, u32 off, u32 *in_chip)
{
    int i;
    for (i = 0; i < m->chips - 1 && off - m->chip[i].image >= m->chip[i].size; i++) {
    }
    *in_chip = off - m->chip[i].image;
    return i;
}
