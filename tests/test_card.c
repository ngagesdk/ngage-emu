/* Memory card tests: the FAT16 image, zip reading, the ECP card token. */
#include "card.h"
#include "ecp.h"
#include "fatimg.h"
#include "mmccid.h"
#include "nokiadat.h"
#include "zipread.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void test_card(int *checks, int *failures);

static int *g_checks, *g_failures;

#define CHECK(name, got, want)                                               \
    do {                                                                     \
        unsigned long g_ = (unsigned long)(got), w_ = (unsigned long)(want); \
        (*g_checks)++;                                                       \
        if (g_ != w_) {                                                      \
            (*g_failures)++;                                                 \
            printf("FAIL %s: got %lX, want %lX\n", name, g_, w_);            \
        }                                                                    \
    } while (0)

/* Generated with Python's zlib and zipfile. */
/* k_dyn: 1500 bytes, crc C18920DD */
static const u8 k_dyn[548] = {
    0x4D,
    0x54,
    0xDB,
    0x95,
    0xE5,
    0x30,
    0x08,
    0xFB,
    0xA7,
    0x0A,
    0x5A,
    0x33,
    0xA2,
    0xFF,
    0x1A,
    0x56,
    0x0F,
    0x72,
    0x77,
    0x32,
    0x27,
    0x99,
    0x5C,
    0x9B,
    0x80,
    0x24,
    0x84,
    0xE7,
    0xE1,
    0xBD,
    0x37,
    0xAF,
    0xF8,
    0x84,
    0x5E,
    0x75,
    0xE7,
    0x31,
    0xD0,
    0x46,
    0xEE,
    0xD7,
    0x98,
    0xDD,
    0xF1,
    0xEB,
    0x54,
    0xCF,
    0xF2,
    0xAD,
    0xC0,
    0xAD,
    0x56,
    0xD0,
    0x4C,
    0x2F,
    0xFF,
    0x35,
    0xEF,
    0x1D,
    0xCC,
    0xD3,
    0x6E,
    0xFB,
    0x43,
    0x80,
    0xFF,
    0x97,
    0x4B,
    0xE0,
    0xBA,
    0xB3,
    0x3A,
    0xD9,
    0x53,
    0x26,
    0x8C,
    0xCA,
    0x2E,
    0x78,
    0x39,
    0x0D,
    0x03,
    0xAF,
    0x98,
    0x9F,
    0x70,
    0x5E,
    0x06,
    0x6F,
    0xB7,
    0x61,
    0xF0,
    0x07,
    0x51,
    0xD6,
    0xF8,
    0x1E,
    0xDD,
    0xFE,
    0x21,
    0xB0,
    0xA5,
    0x88,
    0xE1,
    0x63,
    0x0E,
    0x63,
    0x0B,
    0xDA,
    0xD3,
    0x2A,
    0x73,
    0x3F,
    0xD5,
    0xDF,
    0xAB,
    0xBE,
    0x5E,
    0xE5,
    0x55,
    0xC7,
    0x7C,
    0x8A,
    0xA9,
    0xC5,
    0x62,
    0x0B,
    0xCA,
    0x5F,
    0x82,
    0xF1,
    0x42,
    0xA0,
    0xAA,
    0x0F,
    0x4E,
    0x71,
    0x71,
    0xF9,
    0x5B,
    0x61,
    0x5D,
    0x2A,
    0xBC,
    0xFC,
    0x1E,
    0xEB,
    0x0A,
    0x0A,
    0x10,
    0x1C,
    0xC6,
    0x88,
    0xEF,
    0x43,
    0x89,
    0xEC,
    0x68,
    0x89,
    0xAA,
    0xB1,
    0x7C,
    0x4D,
    0x85,
    0x97,
    0x03,
    0xB5,
    0x29,
    0xC4,
    0xFE,
    0x76,
    0x3E,
    0x91,
    0xF7,
    0x49,
    0x3A,
    0x37,
    0x22,
    0x74,
    0x5D,
    0x2B,
    0x59,
    0xB4,
    0x4C,
    0x28,
    0x4C,
    0xD5,
    0xA8,
    0x7C,
    0x81,
    0xF9,
    0x7A,
    0xF4,
    0x50,
    0x57,
    0x7C,
    0x56,
    0x9A,
    0x1D,
    0x18,
    0xED,
    0xB5,
    0xEA,
    0x56,
    0xE2,
    0x2D,
    0xA8,
    0x69,
    0x4F,
    0x9B,
    0x11,
    0xD9,
    0x56,
    0x60,
    0x09,
    0x93,
    0x48,
    0xB7,
    0xB2,
    0x70,
    0xF5,
    0x05,
    0xDC,
    0xDB,
    0xC6,
    0xA9,
    0xE5,
    0xAC,
    0x11,
    0x94,
    0x39,
    0x49,
    0xCA,
    0xAD,
    0x6A,
    0x55,
    0xAC,
    0xBD,
    0xC6,
    0xD6,
    0xB8,
    0x21,
    0x5C,
    0x76,
    0x37,
    0xFB,
    0x6B,
    0xBB,
    0xD0,
    0x38,
    0x44,
    0x49,
    0xD8,
    0xEB,
    0x2C,
    0x05,
    0xA1,
    0xE2,
    0xE1,
    0x46,
    0x10,
    0x80,
    0xBA,
    0x2D,
    0xA3,
    0xE9,
    0x62,
    0x58,
    0x5F,
    0x5A,
    0xF2,
    0x9E,
    0xEB,
    0x5E,
    0x72,
    0xC9,
    0x56,
    0x28,
    0xFB,
    0xA7,
    0x55,
    0xD3,
    0x04,
    0x81,
    0xB5,
    0x24,
    0xE8,
    0x96,
    0x22,
    0xBB,
    0xD7,
    0xE4,
    0xFD,
    0x18,
    0x4E,
    0x19,
    0x43,
    0x45,
    0x39,
    0x1B,
    0xA5,
    0xED,
    0xFA,
    0x71,
    0x55,
    0xF7,
    0x45,
    0x8C,
    0xEC,
    0x53,
    0xE9,
    0x66,
    0x95,
    0xA4,
    0xA8,
    0xAC,
    0x20,
    0x30,
    0xBF,
    0xD1,
    0x70,
    0xDB,
    0xCF,
    0x15,
    0x8C,
    0x9F,
    0xBD,
    0x0A,
    0xB0,
    0xA9,
    0xF1,
    0x22,
    0x8C,
    0x0C,
    0x0B,
    0xFF,
    0xC5,
    0xD7,
    0x6E,
    0x4D,
    0xFA,
    0x73,
    0xF2,
    0xD0,
    0x2C,
    0x7D,
    0x5B,
    0x3B,
    0x31,
    0x24,
    0xDC,
    0x85,
    0x9B,
    0x3C,
    0x68,
    0xAC,
    0xDC,
    0x9A,
    0xC9,
    0x75,
    0x6C,
    0x26,
    0x60,
    0x45,
    0xDC,
    0x6D,
    0xD3,
    0xC0,
    0xCD,
    0xF1,
    0x2C,
    0x4F,
    0xDF,
    0xC4,
    0x6B,
    0x71,
    0x52,
    0xF4,
    0x66,
    0x5B,
    0xDE,
    0x49,
    0x3D,
    0x46,
    0xC9,
    0xDB,
    0xAC,
    0x11,
    0x73,
    0x70,
    0x39,
    0xD9,
    0x61,
    0xF6,
    0x73,
    0x67,
    0x82,
    0x55,
    0x08,
    0x24,
    0xCF,
    0x92,
    0xC4,
    0x3D,
    0xF3,
    0xC5,
    0x37,
    0x4A,
    0x0F,
    0x7E,
    0x5B,
    0x86,
    0xB2,
    0x8F,
    0xCA,
    0xBB,
    0x73,
    0x3E,
    0x08,
    0x62,
    0x30,
    0xBB,
    0xF0,
    0xE6,
    0xEF,
    0x66,
    0x59,
    0x94,
    0x75,
    0x92,
    0x64,
    0xFC,
    0x6E,
    0xDC,
    0xE1,
    0x83,
    0xC8,
    0xAE,
    0x17,
    0x42,
    0xF7,
    0x7A,
    0xFD,
    0xFD,
    0xA9,
    0x46,
    0xC4,
    0x95,
    0xB3,
    0x25,
    0x49,
    0xCA,
    0x3A,
    0xC4,
    0x38,
    0xD1,
    0xC2,
    0x33,
    0xA4,
    0x19,
    0x7D,
    0xEF,
    0x77,
    0x90,
    0xE5,
    0xA5,
    0x88,
    0x20,
    0xF6,
    0x94,
    0x57,
    0x12,
    0x7C,
    0x50,
    0x50,
    0x99,
    0x8C,
    0x9B,
    0x44,
    0x11,
    0x6A,
    0x79,
    0xC3,
    0xF2,
    0x7C,
    0x19,
    0xE6,
    0xFD,
    0x79,
    0xFB,
    0xBF,
    0xDA,
    0x37,
    0x1E,
    0x46,
    0xAB,
    0xBB,
    0x2C,
    0x16,
    0x45,
    0xF2,
    0x96,
    0xDE,
    0xEB,
    0x05,
    0x63,
    0x7B,
    0x76,
    0xDE,
    0x11,
    0xF0,
    0x21,
    0x08,
    0x8F,
    0xA5,
    0xA8,
    0xD7,
    0xF9,
    0x24,
    0x0D,
    0x5C,
    0x37,
    0x51,
    0xC3,
    0x98,
    0x36,
    0xD6,
    0x37,
    0xD4,
    0x39,
    0x6E,
    0x06,
    0xF3,
    0x9B,
    0x5A,
    0x88,
    0xD6,
    0xE6,
    0x28,
    0x40,
    0x8E,
    0x51,
    0x4D,
    0x06,
    0x1E,
    0xFE,
    0x01,
};
static const u8 k_fix[15] = {
    0x4B,
    0x4C,
    0x4A,
    0x4E,
    0x84,
    0x21,
    0x85,
    0x8C,
    0xD4,
    0x9C,
    0x9C,
    0x7C,
    0x64,
    0x12,
    0x00,
};
static const u8 k_zip[372] = {
    0x50,
    0x4B,
    0x03,
    0x04,
    0x14,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x21,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x05,
    0x00,
    0x00,
    0x00,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x50,
    0x4B,
    0x03,
    0x04,
    0x14,
    0x00,
    0x00,
    0x00,
    0x08,
    0x00,
    0x00,
    0x00,
    0x21,
    0x00,
    0x51,
    0xBC,
    0x49,
    0x31,
    0x0B,
    0x00,
    0x00,
    0x00,
    0x7C,
    0x00,
    0x00,
    0x00,
    0x1E,
    0x00,
    0x00,
    0x00,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x53,
    0x79,
    0x73,
    0x74,
    0x65,
    0x6D,
    0x2F,
    0x41,
    0x70,
    0x70,
    0x73,
    0x2F,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2E,
    0x61,
    0x70,
    0x70,
    0xAB,
    0x64,
    0x60,
    0x10,
    0x48,
    0x2C,
    0x28,
    0x18,
    0x10,
    0x04,
    0x00,
    0x50,
    0x4B,
    0x03,
    0x04,
    0x14,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x21,
    0x00,
    0xB5,
    0x01,
    0xAF,
    0x0F,
    0x0B,
    0x00,
    0x00,
    0x00,
    0x0B,
    0x00,
    0x00,
    0x00,
    0x0F,
    0x00,
    0x00,
    0x00,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x72,
    0x65,
    0x61,
    0x64,
    0x6D,
    0x65,
    0x2E,
    0x74,
    0x78,
    0x74,
    0x73,
    0x74,
    0x6F,
    0x72,
    0x65,
    0x64,
    0x20,
    0x74,
    0x65,
    0x78,
    0x74,
    0x50,
    0x4B,
    0x01,
    0x02,
    0x14,
    0x00,
    0x14,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x21,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x05,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x80,
    0x01,
    0x00,
    0x00,
    0x00,
    0x00,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x50,
    0x4B,
    0x01,
    0x02,
    0x14,
    0x00,
    0x14,
    0x00,
    0x00,
    0x00,
    0x08,
    0x00,
    0x00,
    0x00,
    0x21,
    0x00,
    0x51,
    0xBC,
    0x49,
    0x31,
    0x0B,
    0x00,
    0x00,
    0x00,
    0x7C,
    0x00,
    0x00,
    0x00,
    0x1E,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x80,
    0x01,
    0x23,
    0x00,
    0x00,
    0x00,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x53,
    0x79,
    0x73,
    0x74,
    0x65,
    0x6D,
    0x2F,
    0x41,
    0x70,
    0x70,
    0x73,
    0x2F,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2E,
    0x61,
    0x70,
    0x70,
    0x50,
    0x4B,
    0x01,
    0x02,
    0x14,
    0x00,
    0x14,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x21,
    0x00,
    0xB5,
    0x01,
    0xAF,
    0x0F,
    0x0B,
    0x00,
    0x00,
    0x00,
    0x0B,
    0x00,
    0x00,
    0x00,
    0x0F,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x80,
    0x01,
    0x6A,
    0x00,
    0x00,
    0x00,
    0x47,
    0x61,
    0x6D,
    0x65,
    0x2F,
    0x72,
    0x65,
    0x61,
    0x64,
    0x6D,
    0x65,
    0x2E,
    0x74,
    0x78,
    0x74,
    0x50,
    0x4B,
    0x05,
    0x06,
    0x00,
    0x00,
    0x00,
    0x00,
    0x03,
    0x00,
    0x03,
    0x00,
    0xBC,
    0x00,
    0x00,
    0x00,
    0xA2,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
};

/* --- FAT16 ------------------------------------------------------------- */

typedef struct Seen
{
    int n;
    char paths[16][128];
    u32 sizes[16];
    int dirs[16];
} Seen;

static int note(void *ctx, const NgFatEntry *e)
{
    Seen *s = (Seen *)ctx;
    if (s->n < 16) {
        snprintf(s->paths[s->n], sizeof s->paths[0], "%s", e->path);
        s->sizes[s->n] = e->size;
        s->dirs[s->n] = e->is_dir;
        s->n++;
    }
    return 1;
}

static int find_path(const Seen *s, const char *p)
{
    int i;
    for (i = 0; i < s->n; i++) {
        if (!strcmp(s->paths[i], p)) {
            return i;
        }
    }
    return -1;
}

typedef struct Grab
{
    const NgFat *fat;
    const char *path;
    u8 *out;
    int ok;
} Grab;

static int grab(void *ctx, const NgFatEntry *e)
{
    Grab *g = (Grab *)ctx;
    if (!strcmp(e->path, g->path)) {
        g->ok = ng_fat_read(g->fat, e, g->out);
    }
    return 1;
}

static void test_fat(void)
{
    const u32 sectors = 65536u * 2u; /* 64 MB */
    u8 *img = (u8 *)malloc((size_t)sectors * NG_FAT_SECTOR), *big = (u8 *)malloc(100000), *back = (u8 *)malloc(100000);
    NgFat f, g;
    Seen s;
    Grab gr;
    u64 free0;
    int i, k;
    for (i = 0; i < 100000; i++) {
        big[i] = (u8)(i * 7 + (i >> 8));
    }
    CHECK("fat format", ng_fat_format(&f, img, sectors, "NGAGE"), 1);
    CHECK("fat mbr type", img[0x1BE + 4], 0x06);
    CHECK("fat signature", img[511], 0xAA);
    free0 = ng_fat_free(&f);
    CHECK("fat free", free0 > 60u * 1024u * 1024u, 1);
    CHECK("fat mkdir", ng_fat_mkdir(&f, "System/Apps/Game"), 1);
    CHECK("fat mkdir again", ng_fat_mkdir(&f, "system\\apps"), 1);
    CHECK("fat write big", ng_fat_write(&f, "System/Apps/Game/Game.app", big, 100000), 1);
    CHECK("fat write 8.3", ng_fat_write(&f, "README.TXT", (const u8 *)"hi", 2), 1);
    CHECK("fat write empty", ng_fat_write(&f, "System/Apps/Game/empty.dat", NULL, 0), 1);
    CHECK("fat write long 1", ng_fat_write(&f, "System/Apps/Game/A long file name.dat", (const u8 *)"1", 1), 1);
    CHECK("fat write long 2", ng_fat_write(&f, "System/Apps/Game/A long file name 2.dat", (const u8 *)"22", 2), 1);
    CHECK("fat write twice", ng_fat_write(&f, "readme.txt", (const u8 *)"x", 1), 0);
    CHECK("fat dot name", ng_fat_write(&f, "a/../b", (const u8 *)"x", 1), 0);
    CHECK("fat file as dir", ng_fat_write(&f, "README.TXT/x", (const u8 *)"x", 1), 0);
    /* enough entries to need a second cluster of a directory */
    for (i = 0; i < 80; i++) {
        char name[64];
        snprintf(name, sizeof name, "Data/Level number %d.bin", i);
        if (!ng_fat_write(&f, name, (const u8 *)&i, sizeof i)) {
            break;
        }
    }
    CHECK("fat many", i, 80);
    CHECK("fat used", free0 - ng_fat_free(&f) >= 100000u, 1);

    /* read back through a fresh look at the image */
    CHECK("fat open", ng_fat_open(&g, img, sectors), 1);
    memset(&s, 0, sizeof s);
    CHECK("fat walk", ng_fat_walk(&g, note, &s), 1);
    CHECK("fat walk System", s.dirs[find_path(&s, "System")], 1);
    k = find_path(&s, "System/Apps/Game/Game.app");
    CHECK("fat walk app", k >= 0 && s.sizes[k] == 100000u && !s.dirs[k], 1);
    CHECK("fat walk case kept", find_path(&s, "System/Apps/Game/A long file name 2.dat") >= 0, 1);
    CHECK("fat walk 8.3", find_path(&s, "README.TXT") >= 0, 1);
    memset(back, 0, 100000);
    gr.fat = &g;
    gr.path = "System/Apps/Game/Game.app";
    gr.out = back;
    gr.ok = 0;
    ng_fat_walk(&g, grab, &gr);
    CHECK("fat read", gr.ok && !memcmp(back, big, 100000), 1);
    {
        u8 v[4] = { 0 };
        int want = 79;
        gr.path = "Data/Level number 79.bin";
        gr.out = v;
        gr.ok = 0;
        ng_fat_walk(&g, grab, &gr);
        CHECK("fat read 79", gr.ok && !memcmp(v, &want, 4), 1);
    }
    /* the volume alone, without the MBR, as the phone may format it */
    memmove(img, img + 32u * NG_FAT_SECTOR, (size_t)(sectors - 32u) * NG_FAT_SECTOR);
    CHECK("fat open no mbr", ng_fat_open(&g, img, sectors - 32u), 1);
    memset(&s, 0, sizeof s);
    ng_fat_walk(&g, note, &s);
    CHECK("fat no mbr walk", find_path(&s, "README.TXT") >= 0, 1);
    memset(img, 0, NG_FAT_SECTOR);
    CHECK("fat open blank", ng_fat_open(&g, img, sectors), 0);
    CHECK("fat too small", ng_fat_format(&f, img, 1000, ""), 0);
    free(img);
    free(big);
    free(back);
}

/* A card a program in the phone has damaged: folders that lead back up, and
   more in its files than it has room for. */
static void test_fat_damaged(void)
{
    const u32 sectors = 65536u;
    u8 *img = (u8 *)malloc((size_t)sectors * NG_FAT_SECTOR), *a, *b;
    NgFat f;
    Seen s;
    u32 ca, i;
    if (!img || !ng_fat_format(&f, img, sectors, "")) {
        CHECK("fat damaged card", 0, 1);
        free(img);
        return;
    }
    ng_fat_mkdir(&f, "AAAA/BBBB");
    ng_fat_write(&f, "FILE", (const u8 *)"x", 1);
    memset(&s, 0, sizeof s);
    CHECK("fat sound", ng_fat_walk(&f, note, &s), 1);
    a = img + (size_t)f.root * NG_FAT_SECTOR;
    ca = (u32)a[26] | (u32)a[27] << 8;
    b = img + (size_t)(f.data + (ca - 2u) * f.spc) * NG_FAT_SECTOR + 64;
    CHECK("fat damaged folder found", memcmp(b, "BBBB", 4), 0);
    i = b[26];
    b[26] = (u8)ca; /* the folder holds itself */
    memset(&s, 0, sizeof s);
    CHECK("fat folder loop", ng_fat_walk(&f, note, &s), 0);
    b[26] = (u8)i;
    a[32 + 31] = 0x7F; /* FILE's size, close to 2 GB */
    memset(&s, 0, sizeof s);
    CHECK("fat file larger than the card", ng_fat_walk(&f, note, &s), 0);
    a[32 + 31] = 0;
    /* a folder in every cluster of the card, all of its entries deleted:
       done at once, not in minutes */
    for (i = ca; i < f.clusters + 1u; i++) {
        u8 *e = img + (size_t)f.fat * NG_FAT_SECTOR + 2u * i;
        e[0] = (u8)(i + 1u);
        e[1] = (u8)((i + 1u) >> 8);
    }
    for (b = img + (size_t)f.data * NG_FAT_SECTOR; b + 32 <= img + (size_t)sectors * NG_FAT_SECTOR; b += 32) {
        b[0] = 0xE5;
    }
    memset(&s, 0, sizeof s);
    CHECK("fat longest folder", ng_fat_walk(&f, note, &s), 1);
    free(img);
}

/* Gives the long name from (ASCII) on the image another one of its length. */
static int rename_raw(NgCard *c, const char *from, const char *to)
{
    static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    size_t n = strlen(from), i, k, size = (size_t)c->blocks * NG_FAT_SECTOR;
    for (i = 0; i + 32 <= size; i += 32) {
        u8 *e = c->image + i;
        if (e[0] != 0x41 || e[11] != 0x0F) {
            continue;
        }
        for (k = 0; k < n && e[at[k]] == (u8)from[k] && !e[at[k] + 1]; k++) {
        }
        if (k == n && !e[at[k]]) {
            for (k = 0; k < n; k++) {
                e[at[k]] = (u8)to[k];
            }
            return 1;
        }
    }
    return 0;
}

static int exists(const char *dir, const char *name)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return SDL_GetPathInfo(path, NULL);
}

/* What the phone wrote goes back into the folder, and nowhere else. */
static void test_save(void)
{
    const char *base = SDL_GetBasePath();
    char top[1024], dir[1100], err[256] = "", path[1200];
    NgCard c;
    NgFat f;
    CHECK("name plain", ng_card_path_ok("System/Apps/My game.app"), 1);
    CHECK("name dots inside", ng_card_path_ok("a..b/...c"), 1);
    CHECK("name up", ng_card_path_ok("a/../b"), 0);
    CHECK("name here", ng_card_path_ok("./b"), 0);
    CHECK("name backslash", ng_card_path_ok("a\\..\\b"), 0);
    CHECK("name stream or drive", ng_card_path_ok("c:x"), 0);
    CHECK("name control", ng_card_path_ok("a\x1B[m"), 0);
    CHECK("name empty", ng_card_path_ok("a//b") || ng_card_path_ok(""), 0);
#ifdef _WIN32
    CHECK("name device", ng_card_path_ok("a/NUL") || ng_card_path_ok("com1.txt") || ng_card_path_ok("Aux .x"), 0);
    CHECK("name no device", ng_card_path_ok("console") && ng_card_path_ok("com10") && ng_card_path_ok("lpt"), 1);
    CHECK("name end", ng_card_path_ok("a.") || ng_card_path_ok("a "), 0);
#endif
    if (!base) {
        CHECK("save test directory", 0, 1);
        return;
    }
    snprintf(top, sizeof top, "%ssave-%llu", base, (unsigned long long)SDL_GetTicksNS());
    snprintf(dir, sizeof dir, "%s/card", top);
    snprintf(path, sizeof path, "%s/keep.txt", dir);
    CHECK("save fixtures", SDL_CreateDirectory(dir) && SDL_SaveFile(path, "old", 3), 1);
    CHECK("save load", ng_card_load(&c, dir, err, sizeof err) && ng_card_build(&c, err, sizeof err), 1);
    if (c.image && ng_fat_open(&f, c.image, c.blocks)) {
        CHECK("save writes on the card",
              ng_fat_write(&f, "Zz/escape.txt", (const u8 *)"bad", 3) &&
                  ng_fat_write(&f, "made/new.txt", (const u8 *)"good", 4) &&
                  ng_fat_write(&f, "keep.txt:s", (const u8 *)"bad", 3) &&
                  ng_fat_write(&f, "x_x_out.txt", (const u8 *)"bad", 3),
              1);
        CHECK("save makes the names", rename_raw(&c, "Zz", "..") && rename_raw(&c, "x_x_out.txt", "x/../ut.txt"), 1);
        CHECK("save", ng_card_save(&c, err, sizeof err), 1);
    }
    CHECK("save nothing outside", exists(top, "escape.txt") || exists(dir, "escape.txt") || exists(dir, "ut.txt"), 0);
    CHECK("save new file", exists(dir, "made/new.txt"), 1);
    CHECK("save no stream", exists(dir, "keep.txt:s"), 0);
    CHECK("save kept file", exists(dir, "keep.txt"), 1);
    ng_card_free(&c);
    snprintf(path, sizeof path, "%s/made/new.txt", dir);
    SDL_RemovePath(path);
    snprintf(path, sizeof path, "%s/made", dir);
    SDL_RemovePath(path);
    snprintf(path, sizeof path, "%s/keep.txt", dir);
    SDL_RemovePath(path);
    SDL_RemovePath(dir);
    SDL_RemovePath(top);
}

/* --- zip ----------------------------------------------------------------- */

static void test_zip(void)
{
    u8 out[1500];
    NgZip z;
    NgZipEntry e;
    u32 pos = 0;
    int n = 0;
    CHECK("inflate dynamic", ng_inflate(k_dyn, sizeof k_dyn, out, 1500), 1);
    CHECK("inflate dynamic crc", ng_crc32(out, 1500), 0xC18920DDu);
    CHECK("inflate short output", ng_inflate(k_dyn, sizeof k_dyn, out, 1499), 0);
    CHECK("inflate truncated", ng_inflate(k_dyn, sizeof k_dyn - 20, out, 1500), 0);
    CHECK("inflate fixed", ng_inflate(k_fix, sizeof k_fix, out, 30), 1);
    CHECK("inflate fixed text", memcmp(out, "abcabcabcabc hello hello hello", 30), 0);
    CHECK("crc32 check value", ng_crc32((const u8 *)"123456789", 9), 0xCBF43926u);
    CHECK("zip open", ng_zip_open(&z, k_zip, sizeof k_zip), 1);
    CHECK("zip entries", z.entries, 3);
    while (ng_zip_next(&z, &pos, &e)) {
        n++;
        if (!strcmp(e.name, "Game/System/Apps/Game/Game.app")) {
            CHECK("zip deflated", e.method, 8);
            CHECK("zip app extract", ng_zip_extract(&z, &e, out), 1);
            CHECK("zip app bytes", out[0] == 0x79 && out[3] == 0x10 && out[4] == 'a', 1);
        } else if (!strcmp(e.name, "Game/readme.txt")) {
            CHECK("zip stored", e.method, 0);
            CHECK("zip stored extract", ng_zip_extract(&z, &e, out), 1);
            CHECK("zip stored text", memcmp(out, "stored text", 11), 0);
        } else {
            CHECK("zip dir", strcmp(e.name, "Game/"), 0);
        }
    }
    CHECK("zip walked", n, 3);
    CHECK("zip end", pos == z.dir_size, 1);
    {
        u8 bad[sizeof k_zip];
        memcpy(bad, k_zip, sizeof bad);
        bad[z.dir] ^= 1; /* the first entry's signature */
        pos = 0;
        CHECK("zip damaged directory", ng_zip_open(&z, bad, sizeof bad) && ng_zip_next(&z, &pos, &e), 0);
        CHECK("zip damage told", pos, NG_ZIP_DAMAGED);
    }
    CHECK("zip not a zip", ng_zip_open(&z, k_dyn, sizeof k_dyn), 0);
}

/* --- ECP ----------------------------------------------------------------- */

/* The research note's fixtures: family (0 xor2, 1 linear), a, b, delta,
   token. */
static void affine_case(const char *name, int fam, int a, int b, int delta, const u8 *token)
{
    u8 l[16], t[NG_ECP_TOKEN];
    char err[96];
    int i;
    for (i = 0; i < 8; i++) {
        l[i] = (u8)(a * token[i] + b + (fam ? i : i ^ 2));
        l[i + 8] = (u8)(l[i] + delta);
    }
    CHECK(name, ng_ecp_affine(l, t, err, sizeof err) && !memcmp(t, token, NG_ECP_TOKEN), 1);
}

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
}

static void test_ecp(void)
{
    /* the note's worked example, Glimmerati */
    static const u8 glim[16] = { 0xB2, 0x1F, 0xB0, 0x5A, 0x03, 0x7F, 0xA1, 0x7D,
                                 0xBA, 0x27, 0xB8, 0x62, 0x0B, 0x87, 0xA9, 0x85 };
    static const u8 t_glim[8] = { 0x00, 0x04, 0x00, 0x0B, 0x37, 0xD8, 0x17, 0xD8 };
    static const u8 t_one[8] = { 0x00, 0x04, 0x00, 0x0B, 0x2B, 0x18, 0x79, 0x7D };
    static const u8 t_civ[8] = { 0x00, 0x04, 0x00, 0x0B, 0x7B, 0xD9, 0x6B, 0x8C };
    static const u8 perm[16] = { 0, 13, 10, 7, 4, 1, 14, 11, 8, 5, 2, 15, 12, 9, 6, 3 };
    u8 t[NG_ECP_TOKEN], bad[16], cid[16], nc[16], want[16], plain[16], st[16];
    char err[96];
    u8 *wb;
    u32 sum, i, r, p, v;
    CHECK("ecp glimmerati", ng_ecp_affine(glim, t, err, sizeof err) && !memcmp(t, t_glim, 8), 1);
    affine_case("ecp one", 0, 243, 0xE8, 0xF8, t_one);
    affine_case("ecp civilization", 1, 177, 0x90, 0x08, t_civ);
    memcpy(bad, glim, 16);
    bad[15] ^= 1;
    CHECK("ecp halves differ", ng_ecp_affine(bad, t, err, sizeof err), 0);
    /* The token is CID bytes 1-8: an archive's MMC-ID with it matches. */
    CHECK("ecp name cid", ng_cid_from_name("x (MMC-ID 4a60966f-d80118a9-b37d817-6000400)", cid), 1);
    CHECK("ecp matches", ng_ecp_matches(cid, t_glim), 1);
    memcpy(cid, ng_cid_default, 16);
    CHECK("ecp default differs", ng_ecp_matches(cid, t_one), 0);
    ng_ecp_apply(cid, t_one, 0);
    CHECK("ecp applied", ng_ecp_matches(cid, t_one), 1);
    CHECK("ecp crc", cid[15], (ng_crc7(cid, 15) << 1) | 1);
    CHECK("ecp mid kept", cid[0], ng_cid_default[0]);
    CHECK("ecp revision", cid[9], 0x01);
    CHECK("ecp serial kept", memcmp(cid + 10, ng_cid_default + 10, 4), 0);
    /* A real card's CID keeps its revision. */
    memcpy(cid, ng_cid_default, 16);
    cid[9] = 0x23;
    ng_ecp_apply(cid, t_one, 1);
    CHECK("ecp genuine revision kept", cid[9], 0x23);
    CHECK("ecp genuine crc", cid[15], (ng_crc7(cid, 15) << 1) | 1);

    /* Glimmerati: nc.dat decrypted with its cwivenc.dat gives these bytes,
       whose token is bytes 1-8 of a real Glimmerati card's CID. */
    {
        static const u8 glim_real[16] = { 0xB2, 0x1F, 0xB0, 0x5A, 0x82, 0x3F, 0x82, 0x19,
                                          0xBA, 0x27, 0xB8, 0x62, 0x8A, 0x47, 0x8A, 0x21 };
        static const u8 t_card[8] = { 0x00, 0x04, 0x00, 0x0B, 0x24, 0x18, 0x4A, 0x6C };
        CHECK("ecp glimmerati retail", ng_ecp_affine(glim_real, t, err, sizeof err) && !memcmp(t, t_card, 8), 1);
        CHECK("ecp glimmerati card", ng_cid_from_name("x (MMC-ID 5075817-6c0100c6-b24184a-7000400)", cid), 1);
        CHECK("ecp glimmerati card carries it", ng_ecp_matches(cid, t_card), 1);
    }
    /* The game's view: the driver's card information holds the CID in
       reverse order and the game takes its token from bytes 14 down to 7.
       For the research token 0004000B37D817D8, SecurityLab CFG18's
       answer has D8 17 D8 37 0B 00 04 00 at bytes 7-14. */
    {
        static const u8 cfg18[8] = { 0xD8, 0x17, 0xD8, 0x37, 0x0B, 0x00, 0x04, 0x00 };
        u8 info[20];
        memcpy(cid, ng_cid_default, 16);
        ng_ecp_apply(cid, t_glim, 0);
        memset(info, 0, sizeof info);
        for (i = 0; i < 16; i++) {
            info[i] = cid[15 - i];
        }
        for (i = 0; i < 8; i++) {
            t[i] = info[14 - i];
        }
        CHECK("ecp game takes the token", memcmp(t, t_glim, 8), 0);
        CHECK("ecp cfg18 layout", memcmp(info + 7, cfg18, 8), 0);
    }

    /* The white-box walk, with tables that only move bytes: each round
       puts byte S[P[p]] at p, and so does the final table. */
    wb = (u8 *)calloc(0x2807C, 1);
    put32(wb, 0x11223344u);
    put32(wb + 4, 2);
    put32(wb + 12, 12);
    memcpy(wb + 16, "WBAESDecrypt", 12);
    memcpy(wb + 0x30, "Standard_Beta", 13);
    for (sum = 0, r = 0; r < 9; r++) {
        for (p = 0; p < 16; p++) {
            for (v = 0; v < 256; v++) {
                u32 w = v << (24 - 8 * (p % 4));
                put32(wb + 0x74 + 4 * ((r * 16 + p) * 256 + v), w);
                sum += w;
            }
        }
    }
    put32(wb + 0x24074, sum);
    for (sum = 0, p = 0; p < 16; p++) {
        for (v = 0; v < 256; v++) {
            put32(wb + 0x24078 + 4 * (p * 256 + v), v);
            sum += v;
        }
    }
    put32(wb + 0x28078, sum);
    for (i = 0; i < 16; i++) {
        nc[i] = (u8)(0x30 + i);
    }
    memcpy(want, nc, 16);
    for (r = 0; r < 10; r++) {
        for (p = 0; p < 16; p++) {
            st[p] = want[perm[p]];
        }
        memcpy(want, st, 16);
    }
    CHECK("ecp decrypt", ng_ecp_decrypt(nc, 16, wb, 0x2807C, plain, err, sizeof err), 1);
    CHECK("ecp decrypt bytes", memcmp(plain, want, 16), 0);
    CHECK("ecp nc size", ng_ecp_decrypt(nc, 15, wb, 0x2807C, plain, err, sizeof err), 0);
    wb[0x1000] ^= 1;
    CHECK("ecp round checksum", ng_ecp_decrypt(nc, 16, wb, 0x2807C, plain, err, sizeof err), 0);
    wb[0x1000] ^= 1;
    wb[0x25000] ^= 1;
    CHECK("ecp final checksum", ng_ecp_decrypt(nc, 16, wb, 0x2807C, plain, err, sizeof err), 0);
    wb[0x25000] ^= 1;
    wb[0x30] = 'X';
    CHECK("ecp family", ng_ecp_decrypt(nc, 16, wb, 0x2807C, plain, err, sizeof err), 0);
    free(wb);
}

static void test_launch(void)
{
    const char *base = SDL_GetBasePath();
    char exe[1024], app[1024], mdl[1024], rsc[1024], caption[1024], err[256], expected[256];
    unsigned long long id = (unsigned long long)SDL_GetTicksNS();
    NgCard c;
    int ok, i, resources;
    if (!base) {
        CHECK("launch test directory", 0, 1);
        return;
    }
    snprintf(exe, sizeof exe, "%sstage-%llu.exe", base, id);
    snprintf(app, sizeof app, "%sstage-%llu.app", base, id);
    snprintf(mdl, sizeof mdl, "%sstage-%llu.mdl", base, id);
    snprintf(rsc, sizeof rsc, "%sSTAGE-%llu.rsc", base, id);
    snprintf(caption, sizeof caption, "%sstage-%llu_caption.RSC", base, id);
    ok = SDL_SaveFile(exe, "exe", 3) && SDL_SaveFile(app, "app", 3) && SDL_SaveFile(mdl, "mdl", 3) &&
         SDL_SaveFile(rsc, "rsc", 3) && SDL_SaveFile(caption, "caption", 7);
    CHECK("launch fixtures", ok, 1);
    if (ok) {
        CHECK("empty launch card", ng_card_load(&c, NULL, err, sizeof err), 1);
        CHECK("stage exe", ng_card_stage_app(&c, exe, mdl, err, sizeof err), 1);
        CHECK("stage exe entries", c.n, 3);
        if (c.n == 3) {
            snprintf(expected, sizeof expected, "E:\\system\\programs\\stage-%llu.exe", id);
            CHECK("launch request length", c.files[2].size, strlen(expected));
            if (c.files[2].size == strlen(expected)) {
                CHECK("launch request path", memcmp(c.files[2].data, expected, strlen(expected)), 0);
            }
            CHECK("stage rejects conflict", ng_card_stage_app(&c, exe, mdl, err, sizeof err), 0);
        }
        ng_card_free(&c);

        memset(&c, 0, sizeof c);
        CHECK("stage app", ng_card_stage_app(&c, app, mdl, err, sizeof err), 1);
        CHECK("app includes companion resources", c.n, 5);
        if (c.n == 5) {
            snprintf(expected, sizeof expected, "E:\\system\\apps\\stage-%llu\\stage-%llu.app", id, id);
            CHECK("app request length", c.files[2].size, strlen(expected));
            if (c.files[2].size == strlen(expected)) {
                CHECK("app request path", memcmp(c.files[2].data, expected, strlen(expected)), 0);
            }
            resources = 0;
            for (i = 3; i < c.n; i++) {
                snprintf(expected, sizeof expected, "system/apps/stage-%llu/STAGE-%llu.rsc", id, id);
                if (!strcmp(c.files[i].path, expected) && c.files[i].size == 3 &&
                    !memcmp(c.files[i].data, "rsc", 3)) {
                    resources |= 1;
                }
                snprintf(expected, sizeof expected, "system/apps/stage-%llu/stage-%llu_caption.RSC", id, id);
                if (!strcmp(c.files[i].path, expected) && c.files[i].size == 7 &&
                    !memcmp(c.files[i].data, "caption", 7)) {
                    resources |= 2;
                }
            }
            CHECK("companion paths and contents", resources, 3);
        }
        ng_card_free(&c);

        memset(&c, 0, sizeof c);
        c.files = (NgCardFile *)calloc(1, sizeof *c.files);
        if (c.files) {
            snprintf(expected, sizeof expected, "system/apps/stage-%llu/STAGE-%llu.rsc", id, id);
            c.files[0].path = (char *)malloc(strlen(expected) + 1);
            c.files[0].data = (u8 *)malloc(4);
            if (c.files[0].path && c.files[0].data) {
                memcpy(c.files[0].path, expected, strlen(expected) + 1);
                memcpy(c.files[0].data, "card", 4);
                c.files[0].size = 4;
                c.n = c.cap = 1;
                CHECK("stage app with existing resource", ng_card_stage_app(&c, app, mdl, err, sizeof err), 1);
                CHECK("existing resource retained", memcmp(c.files[0].data, "card", 4), 0);
            } else {
                free(c.files[0].path);
                free(c.files[0].data);
                CHECK("allocate existing resource", 0, 1);
            }
        } else {
            CHECK("allocate existing resource", 0, 1);
        }
        ng_card_free(&c);

        memset(&c, 0, sizeof c);
        CHECK("invalid image extension", ng_card_stage_app(&c, mdl, mdl, err, sizeof err), 0);
        c.is_image = 1;
        CHECK("real card image rejected", ng_card_stage_app(&c, exe, mdl, err, sizeof err), 0);
        c.is_image = 0;
        ng_card_free(&c);
    }
    SDL_RemovePath(exe);
    SDL_RemovePath(app);
    SDL_RemovePath(mdl);
    SDL_RemovePath(rsc);
    SDL_RemovePath(caption);
}

/* nokia.dat: SHA-1, and the manufacturer found with a made-up key table. */
static void test_nokiadat(void)
{
    static const u8 abc[20] = { 0xA9, 0x99, 0x3E, 0x36, 0x47, 0x06, 0x81, 0x6A, 0xBA, 0x3E,
                                0x25, 0x71, 0x78, 0x50, 0xC2, 0x6C, 0x9C, 0xD0, 0xD8, 0x9D };
    static const u8 two[20] = { 0x84, 0x98, 0x3E, 0x44, 0x1C, 0x3B, 0xD2, 0x6E, 0xBA, 0xAE,
                                0x4A, 0xA1, 0xF9, 0x51, 0x29, 0xE5, 0xE5, 0x46, 0x70, 0xF1 };
    const char *msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    u8 h[20], cid[16], in[16], dat[20], mid = 0;
    u8 *flash = (u8 *)calloc(1, 0x10000);
    u32 x = 12345;
    int i, j;
    ng_sha1((const u8 *)"abc", 3, h);
    CHECK("sha1 abc", memcmp(h, abc, 20), 0);
    ng_sha1((const u8 *)msg, strlen(msg), h);
    CHECK("sha1 two blocks", memcmp(h, two, 20), 0);
    if (!flash) {
        CHECK("nokiadat memory", 0, 1);
        return;
    }
    memset(dat, 0, sizeof dat);
    memcpy(cid, ng_cid_default, sizeof cid);
    CHECK("nokiadat no table", ng_nokiadat_mid(flash, 0x10000, dat, cid, &mid), (unsigned long)-1);
    for (i = 0; i < 128; i++) {
        for (j = 0; j < 9; j++) {
            x = x * 1103515245u + 12345u;
            flash[0x1000 + 12 * i + j] = (u8)(x >> 16);
        }
    }
    CHECK("nokiadat no manufacturer fits", ng_nokiadat_mid(flash, 0x10000, dat, cid, &mid), 0);
    in[0] = 0x42;
    memcpy(in + 1, cid + 3, 6);
    memcpy(in + 7, flash + 0x1000 + 12 * (cid[8] & 0x7F), 9);
    ng_sha1(in, sizeof in, dat);
    CHECK("nokiadat found", ng_nokiadat_mid(flash, 0x10000, dat, cid, &mid), 1);
    CHECK("nokiadat manufacturer", mid, 0x42);
    free(flash);
}

void test_card(int *checks, int *failures)
{
    g_checks = checks;
    g_failures = failures;
    test_fat();
    test_fat_damaged();
    test_save();
    test_zip();
    test_ecp();
    test_nokiadat();
    test_launch();
}
