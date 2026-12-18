/* ngage-emu: a memory card from an AaruFormat image. See aaruimg.h. */
#include "aaruimg.h"

#include "log.h"
#include "mmccid.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef NGEMU_AARUFORMAT
#include <aaruformat.h>
#endif

/* The card's blocks are addressed in bytes (MMC up to version 4.1). */
#define MAX_BLOCKS (2048u * 2048u) /* 2 GB */

int ng_aaru_is_image(const char *path)
{
    SDL_IOStream *f = SDL_IOFromFile(path, "rb");
    char sig[8];
    int is = 0;
    if (!f) {
        return 0;
    }
    /* "AARUFRMT", or "DICMFRMT" from its time as DiscImageChef's format */
    if (SDL_ReadIO(f, sig, sizeof sig) == sizeof sig) {
        is = !memcmp(sig, "AARUFRMT", 8) || !memcmp(sig, "DICMFRMT", 8);
    }
    SDL_CloseIO(f);
    return is;
}

#ifdef NGEMU_AARUFORMAT

/* A 16-byte register from a media tag; its CRC byte set if wrong (a dump
 * through a host controller that drops it reads 00 there). */
static int read_register(void *ctx, int tag, u8 reg[16], int *fixed)
{
    u8 buf[64];
    uint32_t len = sizeof buf;
    u8 crc;
    if (aaruf_read_media_tag(ctx, buf, tag, &len) != AARUF_STATUS_OK || len != 16u) {
        return 0;
    }
    memcpy(reg, buf, 16);
    crc = (u8)(ng_crc7(reg, 15) << 1 | 1u);
    *fixed = reg[15] != crc;
    reg[15] = crc;
    return 1;
}

int ng_aaru_load(const char *path, NgAaruCard *a, char *err, int errlen)
{
    ImageInfo info;
    void *ctx;
    u8 buf[4096];
    uint32_t len;
    u32 i;
    memset(a, 0, sizeof *a);
    ctx = aaruf_open(path, false, NULL);
    if (!ctx) {
        snprintf(err, (size_t)errlen, "%s cannot be read as an AaruFormat image", path);
        return 0;
    }
    if (aaruf_get_image_info(ctx, &info) != AARUF_STATUS_OK) {
        snprintf(err, (size_t)errlen, "%s: the image has no information block", path);
        aaruf_close(ctx);
        return 0;
    }
    if (info.SectorSize != 512u) {
        snprintf(err, (size_t)errlen, "%s: %u-byte blocks, not a memory card's 512", path, (unsigned)info.SectorSize);
        aaruf_close(ctx);
        return 0;
    }
    if (info.Sectors < 1024u || info.Sectors > MAX_BLOCKS) {
        snprintf(err, (size_t)errlen, "%s: %llu blocks; a card for the phone has 512 KB to 2 GB", path,
                 (unsigned long long)info.Sectors);
        aaruf_close(ctx);
        return 0;
    }
    if (info.MediaType < MMC || info.MediaType > MMCmobile) {
        ng_log(NG_LOG_WARN, "%s: the image is not of a MultiMediaCard (media type %u)", path,
               (unsigned)info.MediaType);
    }
    a->blocks = (u32)info.Sectors;
    if (!(a->image = (u8 *)malloc((size_t)a->blocks * 512u))) {
        snprintf(err, (size_t)errlen, "%s: no memory for a %u MB card", path, (unsigned)(a->blocks / 2048u));
        aaruf_close(ctx);
        return 0;
    }
    for (i = 0; i < a->blocks; i++) {
        uint8_t status = 0;
        len = sizeof buf;
        if (aaruf_read_sector(ctx, i, false, buf, &len, &status) != AARUF_STATUS_OK || len != 512u) {
            memset(a->image + (size_t)i * 512u, 0, 512u);
            a->missing++;
        } else {
            memcpy(a->image + (size_t)i * 512u, buf, 512u);
        }
    }
    if (a->missing == a->blocks) {
        snprintf(err, (size_t)errlen, "%s: none of the card's blocks can be read", path);
        free(a->image);
        a->image = NULL;
        aaruf_close(ctx);
        return 0;
    }
    a->has_cid = read_register(ctx, kMediaTagMmcCid, a->cid, &a->fixed_cid);
    a->has_csd = read_register(ctx, kMediaTagMmcCsd, a->csd, &a->fixed_csd);
    len = sizeof buf;
    if (aaruf_read_media_tag(ctx, buf, kMediaTagMmcOcr, &len) == AARUF_STATUS_OK && len == 4u) {
        /* Its power-up bit (31) tells the byte order. */
        u32 be = (u32)buf[0] << 24 | (u32)buf[1] << 16 | (u32)buf[2] << 8 | buf[3];
        u32 le = (u32)buf[3] << 24 | (u32)buf[2] << 16 | (u32)buf[1] << 8 | buf[0];
        if (be & 0x80000000u) {
            a->ocr = be;
            a->has_ocr = 1;
        } else if (le & 0x80000000u) {
            a->ocr = le;
            a->has_ocr = 1;
        }
    }
    aaruf_close(ctx);
    return 1;
}

#else

int ng_aaru_load(const char *path, NgAaruCard *a, char *err, int errlen)
{
    memset(a, 0, sizeof *a);
    snprintf(err, (size_t)errlen, "%s is an AaruFormat image, but this build cannot read them (NGEMU_AARUFORMAT)",
             path);
    return 0;
}

#endif
