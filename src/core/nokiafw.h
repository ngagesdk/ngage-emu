/* ngage-emu: Nokia service firmware files (the "MCU" file, e.g. the NEM-4's
 * nem440.3c1 or the RH-29's RH2946.0C1, and its language pack, e.g.
 * nem440.326 or RH2946.0S5) and the flash image they make.
 *
 * Format [ROM]: worked out from the NEM-4's V4.03 files and the RH-29's V4.60
 * files; every checksum below holds for every block of all four.
 *   byte 0xA2, u32 header length (big-endian), then the header:
 *     u32 count, then count fields {u8 tag, u8 length, bytes}
 *     (0xC2 and 0xC3 are names, e.g. "WD2 BT2" / "STARSHIP & BT ALGORITHM")
 *   then blocks until the end of the file:
 *   0x25  the Bluetooth module's firmware (MCU file only), not contents of
 *         the phone's flash: 15-byte header with its total length (BE u32)
 *         at 6, then chunks {0x20, BE u32 length, u8 0xFF - sum of the
 *         length bytes, data}. [IMG] ARM code for the module's memory map
 *         (linked at 0x8000, RAM at 0x40000, registers at 0x60000), with
 *         the version text "V 4_06 28-09-00 LPRF (c) NMP." and the
 *         module's flash part (ST M28R400CB); see btcpu.c
 *   0x21  the same in the RH-29's MCU file [FILE]: only the total length (BE
 *         u32) and u8 0xFF - sum of its bytes; the 0x20 chunks follow one at
 *         a time between the 0x14 blocks. The firmware is for another
 *         module ("BT102", the LRB-4)
 *   0x14  flash data: BE u32 physical address, u8 two's complement of the
 *         data's byte sum, BE u24 length, u8 0xFF - sum of bytes 1-8, data
 * The language pack is written after the MCU file and replaces some of
 * its blocks (the ROM header and directory gain the language files).
 * One area of the MCU file is coded; ng_fw_decode turns it plain.
 *
 * The blocks are written to physical addresses; model.h says which chip has
 * each and where the flash image holds it. */
#ifndef NG_NOKIAFW_H
#define NG_NOKIAFW_H

#include "model.h"

#include <stddef.h>

typedef struct NgFwInfo
{
    char name[64];  /* the header's 0xC3 name */
    int has_loader; /* 1 for the MCU file (it carries a 0x25 or 0x21 block) */
    u32 bt_size;    /* bytes of the Bluetooth module's firmware in it */
    u32 blocks;     /* 0x14 blocks */
    u32 bytes;      /* flash bytes they hold */
    /* The model whose flash the blocks fit, NULL if more than one does. */
    const NgModel *hw;
} NgFwInfo;

/* Checks a firmware file without writing anything. Returns 1, or 0 with a
 * reason in err. */
int ng_fw_check(const u8 *file, size_t size, NgFwInfo *info, char *err, int errlen);

/* Writes the file's blocks into a flash image of model hw, of
 * NG_FLASH_IMAGE_SIZE bytes (start it at 0xFF, erased). The file must have
 * passed ng_fw_check, and its info's hw must be hw or NULL. */
void ng_fw_apply(const u8 *file, size_t size, const NgModel *hw, u8 *image);

/* The largest Bluetooth module firmware taken (its flash is 512 KB). */
#define NG_BT_FW_MAX 0x80000u

/* Copies the Bluetooth module's firmware (the 0x25 or 0x21 block) of a checked MCU
 * file into out (NG_BT_FW_MAX bytes). Returns its size, 0 for none. */
u32 ng_fw_bt_firmware(const u8 *file, size_t size, u8 *out);

/* Decodes the area of flash the MCU file holds coded (see nokiafw.c), after
 * all files are written. Returns 1 when it decoded, 0 when the ROM has no
 * coded area, or -1 with a reason in err for a key it does not know. */
int ng_fw_decode(u8 *image, char *err, int errlen);

/* What a firmware says it is [IMG]: the text the phone shows for *#0000#,
 * "V 4.03\n26-11-2003\nNEM-4\n(c) NMP" in UTF-16 with \n as two characters,
 * in the language pack's part. The MCU file has the same text in ASCII with
 * line feeds, which is used without the other; a QD's has another version
 * there, SLSW_4_60 for 04.60. A QD's model is RH-29. */
typedef struct NgFwVersion
{
    char model[16];   /* "NEM-4" */
    char version[24]; /* "4.03" */
    char date[16];    /* "26-11-2003" */
} NgFwVersion;

/* Finds that text in a flash image or a system ROM. Returns 1, or 0 with
 * empty texts when there is none. */
int ng_fw_version(const u8 *image, size_t size, NgFwVersion *out);

#endif
