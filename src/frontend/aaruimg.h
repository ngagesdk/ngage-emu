/* ngage-emu: a memory card from an AaruFormat image.
 *
 * AaruFormat (Aaru's dump format, read with libaaruformat) keeps a real
 * card's blocks together with its registers: the CID, CSD and OCR as the
 * card sent them. A card made from such an image is the real card: its
 * own size, identity and write protection. The image file is never
 * written; what the phone writes stays in memory for the run. */
#ifndef NG_AARUIMG_H
#define NG_AARUIMG_H

#include "ng_types.h"

typedef struct NgAaruCard
{
    u8 *image; /* blocks * 512 bytes, malloc'd */
    u32 blocks;
    u8 cid[16], csd[16];
    u32 ocr;
    int has_cid, has_csd, has_ocr;
    int fixed_cid, fixed_csd; /* their CRC byte was wrong and is set */
    u64 missing;              /* blocks the image does not hold (read as 0) */
} NgAaruCard;

/* Whether the file at path is an AaruFormat image (by its signature). */
int ng_aaru_is_image(const char *path);

/* Reads the card in the image at path. Returns 0 with a reason in err. */
int ng_aaru_load(const char *path, NgAaruCard *a, char *err, int errlen);

#endif
