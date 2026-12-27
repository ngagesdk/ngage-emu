/* ngage-emu: NOR flash chip (AMD Am29BDS643G command interface).
 *
 * The NEM-4 carries three AMD Am29N643GT70MVAI parts (marking "N643G7MI"),
 * the multiplexed-bus member of the Am29BDS643G family:
 * 64 Mbit, 4M x 16, 1.8 V, burst, multiplexed address/data bus. The
 * array is read directly; writes go to the chip's command state machine.
 * Only the commands seen so far are modelled; any other command stops
 * the machine in strict mode. */
#ifndef NG_FLASH_H
#define NG_FLASH_H

#include "bus.h"
#include "model.h"

/* What is wrong with a sector (fault.h). */
#define NG_FLASH_LOCKED     1 /* protected: it takes no program or erase */
#define NG_FLASH_FAILS      2 /* a program or erase in it never completes */
#define NG_FLASH_BAD_MAX    16
#define NG_FLASH_SECTOR_MAX 512

typedef struct NgFlash
{
    NgBus *bus;
    const NgFlashPart *part; /* size, banks and IDs */
    const char *name;
    u32 base;                         /* physical address of the part */
    const u8 *array;                  /* initial contents (little-endian 16-bit words) */
    u8 *ram;                          /* writable overlay, allocated on first program/erase */
    u32 size;                         /* bytes of array present */
    int cycle;                        /* position in a command sequence */
    int autoselect;                   /* 1 while a bank is in autoselect (ID) mode */
    u32 id_bank;                      /* that bank */
    u32 config;                       /* burst configuration register (A12-A19) */
    int status;                       /* 1 while reads return the Intel ready status */
    int lock_setup;                   /* 0x60 writes so far: an Intel lock/config setup, Samsung's protection command */
    u8 open[NG_FLASH_SECTOR_MAX / 8]; /* a bit per sector the software unprotected (protects parts) */
    /* Embedded sector erase in progress (see flash.c). */
    const u64 *now;   /* CPU cycle counter; NULL = erase is instant */
    const u32 *hz;    /* CPU clock, to turn erase time into cycles */
    int erasing;      /* 1 from the 0x30 command until the erase ends */
    int suspended;    /* 1 while the erase is suspended (0xB0) */
    u32 erase_sector; /* byte offset of the sector being erased */
    u64 erase_end;    /* cycle the erase finishes (while not suspended) */
    u64 erase_left;   /* cycles still to go while suspended */
    u16 toggle;       /* DQ6/DQ2 toggle-bit state */
    /* Embedded word program in progress (see flash.c). */
    int programming; /* 1 from the data cycle until the word is written */
    u32 prog_off;    /* byte offset of the word */
    u16 prog_data;   /* the value written to it */
    u64 prog_end;    /* cycle the program finishes */
    u16 prog_old;    /* what the word held before */
    int failed;      /* the program or erase will not succeed: DQ5 from its end on */
    /* Faults. */
    NgStuck stuck;
    struct
    {
        u32 sector; /* its first byte */
        int what;   /* NG_FLASH_LOCKED, NG_FLASH_FAILS */
    } bad[NG_FLASH_BAD_MAX];
    int bad_n;
    /* How often the chip was used since its reset, for testpoint.h: the CPU's
     * line fills and uncached reads, and writes. */
    u64 reads, writes;
} NgFlash;

/* Maps a part of the given kind at `base`, whatever base the kind names;
 * `array` may be shorter than the part (the rest reads as erased, 0xFFFF). */
void ng_flash_map_part(NgFlash *f, NgBus *bus, const NgFlashPart *part, const char *name, u32 base,
                       const u8 *array, u32 size, int cost_n, int cost_s);
/* The same with the NEM-4's 8 MB part. */
void ng_flash_map(NgFlash *f, NgBus *bus, const char *name, u32 base,
                  const u8 *array, u32 size, int cost_n, int cost_s);
/* Maps the part a second time at base, as a mirror: the same array and
 * command state (a chip that does not decode the address lines above it). */
void ng_flash_map_mirror(NgFlash *f, const char *name, u32 base, int cost_n, int cost_s);
void ng_flash_reset(NgFlash *f);
/* Gives the part a clock so a sector erase takes its real time; without
 * one an erase finishes at once. */
void ng_flash_set_clock(NgFlash *f, const u64 *cycles, const u32 *hz);
/* The sector holding off is broken from now on. */
void ng_flash_bad_sector(NgFlash *f, u32 off, int what);
/* The supply goes away: what a program or an erase in progress leaves is not
 * defined [DS]; [HYP] every cell it was changing falls either way. */
void ng_flash_power_loss(NgFlash *f);
/* Frees the writable overlay, if any. */
void ng_flash_free(NgFlash *f);

#endif
