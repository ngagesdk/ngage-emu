/* ngage-emu: the N-Gage's models, and what sets them apart.
 *
 * Two phones share the N-Gage's name and most of its hardware: the N-Gage
 * (NEM-4) and the N-Gage QD (RH-29). Which one a firmware is for shows in
 * the firmware itself, so the model follows from the installed files and is
 * never set by hand (ng_model_of_image, ng_model_of_address).
 *
 * The flash image has 24 MB for both: the contents of the chips, one after
 * the other. How they are divided differs, so an image can only be read with
 * its model. */
#ifndef NG_MODEL_H
#define NG_MODEL_H

#include "ng_types.h"

#define NG_FLASH_CHIPS      3 /* at most */
#define NG_FLASH_IMAGE_SIZE 0x01800000u

typedef enum NgModelId
{
    NG_MODEL_NEM4,
    NG_MODEL_RH29,
    NG_MODEL_COUNT
} NgModelId;

/* One flash chip. Its last 64 KB are boot sectors, the rest 64 KB sectors. */
typedef struct NgFlashPart
{
    const char *name;
    u32 base;                            /* physical address */
    u32 size;                            /* bytes; the part appears once more right above itself */
    u32 image;                           /* where its contents start in the flash image */
    u32 bank;                            /* bytes of a bank (flash.c) */
    u32 boot;                            /* bytes of a boot sector */
    u32 erase_us, boot_us, erase_max_us; /* sector erase times: typical, a boot sector's, longest */
    int fill, ifill;                     /* cycles of a D- and an I-cache line fill from it (arm915t.c) */
    int protects;                        /* 1 when power-on protects every sector until the software opens it (flash.c) */
    u16 id[5];                           /* autoselect words 00, 01, 0E, 0F and 03 */
    int mirrors;                         /* 1: it also answers at base + size */
} NgFlashPart;

/* A time that follows both clocks. */
typedef struct NgBusTime
{
    u8 ticks;  /* of the peripheral bus */
    u8 cycles; /* of the CPU, besides */
} NgBusTime;

/* What the DMA controller takes (asic.c, dma_group_cycles). */
typedef struct NgDmaSpeed
{
    NgBusTime word;       /* a word read and written in memory */
    NgBusTime write;      /* each further narrow write */
    NgBusTime read;       /* each further narrow read from SDRAM (with "later", per word further on) */
    NgBusTime flash_read; /* the same from flash */
    u8 row;               /* CPU cycles more between two rows of one SDRAM bank */
    u8 flash;             /* CPU cycles more from flash */
    u8 lcd;               /* bus ticks of a word to the display, besides 14 CPU cycles */
    u8 later;             /* the RH-29's controller: steps of 6 bits, word addresses, bursts */
} NgDmaSpeed;

typedef struct NgModel
{
    NgModelId id;
    const char *name; /* "N-Gage" */
    const char *type; /* "NEM-4", as in the firmware's version text */
    int chips;
    NgFlashPart chip[NG_FLASH_CHIPS];
    u32 pmm;             /* flash image offset of ENOS's settings, 64 KB */
    u32 cdrive;          /* flash image offset of the C: drive, 4 MB */
    int has_adsp;        /* a TI audio DSP with firmware of its own */
    int lcd_bits;        /* colour bits of the display: 12 or 16 */
    u32 lcd_id;          /* what its display answers to command 0x04; 0: an Epson panel */
    u16 chip_rev;        /* 0x0C14B000 */
    u16 genio[2];        /* idle levels of the GENIO inputs, ports A and B */
    const char *battery; /* "BL-5C" */
    int battery_mah;
    u16 zocus_id; /* the current sensor's register 0x80 */
    u16 zocus_97;
    u16 zocus_ref, zocus_sample; /* its usual readings (NgSense) */
    u16 pins;                    /* 0x0C14F000 after a reset */
    u32 memctl[3];               /* the memory controller's words +0C, +2C and +4C */
    u32 gpio_in;                 /* GPIO inputs held high from outside, but for the keypad's */
    NgDmaSpeed dma;
    u32 key_hold;      /* 32 kHz cycles the start's press of the power key lasts */
    const char *files; /* what "install" takes, for messages */
} NgModel;

const NgModel *ng_model(NgModelId id);

/* The model a flash image is for: its version text names the RH-29,
 * anything else is a NEM-4. */
const NgModel *ng_model_of_image(const u8 *image);

/* The model a Linux image is for: the device tree at its end names the RH-29,
 * anything else is for a NEM-4. */
const NgModel *ng_model_of_linux(const u8 *image, size_t size);

/* The model whose firmware files write flash at physical address pa, or
 * NULL if both do. */
const NgModel *ng_model_of_address(u32 pa);

/* Byte offset in the model's flash image of a physical address, or -1. */
long ng_model_offset(const NgModel *m, u32 pa);

/* The chip that holds byte off of the flash image, and off within it. */
int ng_model_chip(const NgModel *m, u32 off, u32 *in_chip);

#endif
