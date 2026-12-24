/* ngage-emu: the audio DSP ("ADSP"), a TI TMS320DA250 (C55x core) with a
 * flash of its own.
 *
 * [manual] The NEM-4 service manual: TMS320DA250 for MP3/AAC, USB and MMC,
 * its own 16 Mbit flash, 12 MHz clock.
 * [IMG] The 4.03 image (E403A400H450.USB in the Phoenix data package, the
 * package's AdspFile) is that flash's contents: 1.4 MB; its flash driver
 * names Intel GT28F160B3T and ST M28W160BT/CT (16 Mbit, 16-bit, top boot);
 * code at byte 0x1000 starts with a C55x-style interrupt vector table;
 * strings are UTF-16 big-endian (C55x words); it carries its version as
 * "ENOS4.00-ADSP4.00-HH4.50" and TI's CSL 1.05 (Nov 2001).
 * [HYP] The file is the flash from offset 0 on; the rest reads erased.
 *
 * The flash's layout [IMG]: 0-ABh a header that reads random (a signature?);
 * from 1000h a load table of blocks { 32-bit word address, 32-bit word
 * count, the words }, big-endian, ending in erased flash (FFFFFFFFh) at
 * 17698h; the first block is the interrupt vector table (80h words to word
 * 80h, byte 100h); code that runs from the flash itself from 41200h on.
 * [HYP] At reset the DA250's boot ROM (not public) copies the load table into
 * RAM and takes the reset vector it loaded: the reset code (441200h) calls
 * into a loaded block within its first ten instructions. ng_adsp_boot does
 * the same.
 *
 * The core runs on its own (ngage-emu adsp) until it meets something not
 * modelled; asic.c still plays the DSP's side towards the MCU. */
#ifndef NG_ADSP_H
#define NG_ADSP_H

#include "c5509.h"
#include "c55x.h"
#include "mmc.h"
#include "ng_types.h"
#include "tone.h"

#include <stddef.h>

#define NG_ADSP_FLASH_SIZE 0x00200000u /* 16 Mbit */

typedef struct NgAdspInfo
{
    char version[64]; /* e.g. "ENOS4.00-ADSP4.00-HH4.50" */
} NgAdspInfo;

#define NG_ADSP_TABLE 0x1000u /* the load table's flash offset */

/* Discovery: unmodelled I/O ports act as plain storage (reading back what
 * was written, else 0) and every access is counted, to see which ports the
 * firmware uses. Not the real hardware: for finding out what to model. */
typedef struct NgAdspDiscovery
{
    u16 value[0x10000];
    u32 reads[0x10000], writes[0x10000];
    u64 first[0x10000]; /* cycle of the first access + 1, 0 for none */
} NgAdspDiscovery;

typedef struct NgAdsp
{
    u8 *flash; /* NG_ADSP_FLASH_SIZE bytes, NULL without an image */
    u16 *ram;  /* C55X_RAM_WORDS, after ng_adsp_boot */
    C55x cpu;
    struct C55xFast *fast; /* the core's decode cache, after ng_adsp_boot */
    NgC5509 *io;           /* the peripherals, after ng_adsp_boot */
    int io_log;            /* log every I/O access (NG_LOG_INFO) */
    int flash_cmd;         /* the flash chip's mode: 0xFF read array */
    /* For testpoint.h: words the DSP has read and written as data (the code
     * it runs from the flash is not counted), and sent to the codec. */
    u64 flash_reads, flash_writes, dac_words;
    NgAdspDiscovery *discover; /* set by the caller to discover; owned by it */
    u64 link_free_at;          /* cycle McBSP1's receiver is free for the next byte */
    int link_warned;           /* a bad word or a dropped byte was logged */
    /* The audio codec on the DSP's I2C bus, see adsp.c. */
    u16 codec[16];
    u8 codec_n, codec_b0;
    u32 codec_bclk_hz, codec_bclks; /* the clock and frame syncs it drives; 0: none */
    s16 dac_left;                   /* the left word of the frame being sent */
    NgPcm dac;                      /* what its DAC plays, at NG_AUDIO_HZ */
    /* Bytes McBSP1 has sent to the main processor, for ng_adsp_link_take. */
    u8 link_out[256];
    u16 link_out_head, link_out_n;
    /* The memory card slot, which MMC/SD2's pins reach as well (set by the
     * owner; NULL: none), and the main processor's cycle for it. */
    NgMmc *card;
    u64 card_now;
} NgAdsp;

/* Checks that a file is an ADSP flash image. Returns 1, or 0 with a
 * reason in err. */
int ng_adsp_check(const u8 *file, size_t size, NgAdspInfo *info, char *err, int errlen);

/* Gives the ADSP its flash contents (a file that passed ng_adsp_check).
 * Returns 0 when out of memory. */
int ng_adsp_load(NgAdsp *d, const u8 *file, size_t size);
void ng_adsp_free(NgAdsp *d);

/* Resets the DSP and does what its boot ROM does [HYP]: loads the load
 * table into RAM and starts at the reset vector the table's first block
 * put at byte address 100h (word 80h). Returns 0 with a reason in err. */
int ng_adsp_boot(NgAdsp *d, char *err, int errlen);

/* Runs the DSP and its peripherals for up to budget cycles, raising the
 * peripherals' interrupts on the cycle they happen. */
C55xStop ng_adsp_run(NgAdsp *d, u64 budget);

/* The link to the main processor: McBSP1 as a software UART (see
 * docs/HARDWARE.md). [HYP] CLKX1 is clocked at twice the line's bit rate,
 * 115200 Hz for adspserver.exe's 57600 bit/s: two clocks a bit. */
#define NG_ADSP_LINK_CLKX_HZ 115200u
/* Clocks McBSP1's transmitter from the pin (0 = no clock). */
void ng_adsp_link_clock(NgAdsp *d, u32 hz);
/* A byte from the main processor whose start bit begins at DSP cycle at. */
void ng_adsp_link_send(NgAdsp *d, u8 byte, u64 at);
/* The next byte the DSP has sent; 0 for none. */
int ng_adsp_link_take(NgAdsp *d, u8 *byte);
/* Takes up to max samples of what the codec's DAC has played (16-bit mono
 * at NG_AUDIO_HZ); returns how many. */
int ng_adsp_audio(NgAdsp *d, s16 *out, int max);

#endif
