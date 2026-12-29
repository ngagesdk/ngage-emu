/* ngage-emu: the MMC host controller at 0x0C120600 and the card in the
 * slot (MultiMediaCard system specification 3.x).
 *
 * Registers, from the Symbian driver in epbus.dll (flash 0x3F3E44-
 * 0x3FD7DC) [ROM]:
 *   +04  control. Bit 0 starts the command in +1C with the argument in
 *        +20 and reads as 0 once the controller has taken it (the driver
 *        polls it). Bits 2-5 give the kind: 0 no response, 1 48-bit with
 *        CRC (R1), 2 48-bit (R3, with bit 6: no CRC to check), 3 136-bit
 *        (R2), 4 48-bit with busy (R1b); data, with an R1: 5 / 8 a transfer
 *        towards / from the card with the command in +1C, 6 / 9 the next block
 *        of a multiple-block transfer (no command goes out), 7 / 10 its
 *        last block, after which the command in +1C (CMD12) goes out
 *        [ROM: epbus.dll sets +1C to 12, +20 to 0 and +08 to the block's
 *        length before it starts these, 0x503F4B88-0x503F4C74]. A write
 *        with bit 0 clear (0, 2, 0x40) resets the command state, bit 1
 *        the data transfer too [DEV].
 *   +08  data length in bytes for the transfer (512 a block), 0 for none
 *   +0C, +10  written 0x1DC130 together, +14 written 0x280: [HYP] clock
 *        and timeout set-up, stored only
 *   +18  status: bit 3 command busy, bit 2 data busy, bit 4 the data port
 *        has data or takes some [DEV], bit 8 response ready, bit 6 response time-out, bit 1 response CRC error, bit 9
 *        command error; bits 0, 5, 7, 10 are data errors
 *   +1C  command index
 *   +20  write: argument; read: the next 32-bit response word, the most
 *        significant first (an R2 is four words, CID or CSD bits 127-0)
 *   +24  data port, four bytes a word, the first in the low byte [HYP];
 *        epbus.dll moves it with DMA channel 0 (asic.c)
 * Interrupts, bank 0 [ROM] (the kernel's interrupt names in order, and the
 * driver's bound ids 0x72/0x74/0x75 = 93 + source): 21 MMCDataIdle,
 * 22 MMCDataRdy, 23 MMCCmdIdle, 24 MMCCmdRdy. [HYP] They are levels:
 * command idle = not busy, command ready = response ready, data idle = no
 * data transfer. The driver enables each one only while it waits.
 * The card: a MultiMediaCard of up to 2 GB at byte addresses, its contents
 * in memory (ng_mmc_insert). */
#ifndef NG_MMC_H
#define NG_MMC_H

#include "ng_types.h"

#define NG_MMC_REGS 16 /* 0x120600..0x12063F, 32-bit */

#define NG_MMC_SRC_DATA_IDLE 21
#define NG_MMC_SRC_DATA_RDY  22
#define NG_MMC_SRC_CMD_IDLE  23
#define NG_MMC_SRC_CMD_RDY   24

typedef struct NgMmc
{
    u32 reg[NG_MMC_REGS]; /* what was written, by offset / 4 */
    u32 status;           /* +18 */
    u32 cpu_hz, clk_hz;   /* the CPU's and the card's clocks (0: 104 and 8.67 MHz), set by asic.c */
    u32 resp[4];          /* response words, most significant first */
    int resp_n, resp_i;   /* words in resp, words read */
    u64 done_at;          /* when the command in progress ends, 0 if none */
    u64 idle_at;          /* when the bus goes idle after an R2, 0 if none */
    int r2_tail_done;     /* the R2 tail has passed: idle once all but its last word are read */
    /* the card */
    int present; /* a card is in the slot */
    int state;   /* card state (MMC spec: 0 idle, 1 ready, ...) */
    u16 rca;     /* relative card address */
    u8 cid[16];
    u8 csd[16];
    u32 ocr;
    u8 *data;        /* the card's contents, data_blocks * 512 bytes (not owned) */
    u32 data_blocks; /* blocks in data */
    u32 blocks;      /* 512-byte blocks the card has, per its CSD */
    int open;        /* its contacts are open (fault.h) */
    int off;         /* the phone does not supply it */
    int read_only;   /* write-protected (CSD TMP or PERM_WRITE_PROTECT) */
    /* a data transfer: the card's byte address, bytes left of it (from
     * +08), and its direction */
    u32 data_addr, data_left;
    int data_dir;              /* 0 none, NG_MMC_READ (card to host), NG_MMC_WRITE */
    int multi;                 /* a multiple-block transfer, open until CMD12 */
    int stop;                  /* its last block: CMD12 goes out once it has moved */
    int moved;                 /* a block's last byte has gone through the port just now */
    u64 data_at;               /* when a read block's first byte comes, 0 if not waited for */
    u64 tail_at;               /* when a read block's CRC and end bit are in, 0 if not */
    u32 read_area, write_area; /* the 64 KB of the card read and written last */
    u64 prog_at;               /* when the card has finished programming, 0 if not */
    /* a read the audio DSP's controller started: the next byte's address */
    u32 ext_addr;
    int ext_read;
    /* how much went over the bus, and by the DSP's controller, for testpoint.h */
    u64 commands, bytes_read, bytes_written;
    u64 ext_commands, ext_bytes;
} NgMmc;

#define NG_MMC_READ  1
#define NG_MMC_WRITE 2

#define NG_MMC_BLOCK 512u

/* Empties the slot and resets the controller. */
void ng_mmc_reset(NgMmc *m);

/* The card's contacts close or open. It loses its power with them. */
void ng_mmc_contact(NgMmc *m, int closed);

/* Its supply goes on or off. Without it the card does not answer. */
void ng_mmc_supply(NgMmc *m, int on);

/* Card command classes (CSD CCC) of a ROM card: 0 (basic) and 2 (block
 * read). The phone's GD1DRV.ldd, which games ask about their card, sorts
 * a card by its classes (epbus.dll): 2 and 4 (block write) without 9
 * (I/O) a read/write card, 2 without 4 and 9 a ROM card. A retail ECP
 * game card is a ROM card (Glimmerati's, from its CSD), and the game
 * checks. */
#define NG_MMC_CCC_ROM 0x005u

/* Puts a card in the slot: contents data of blocks 512-byte blocks (kept
 * by the caller, at least 1024 and a power of two times 256 up to 2 GB),
 * the CID, and whether the card is write-protected. Builds its CSD: a
 * write-protected card is a ROM card (NG_MMC_CCC_ROM). */
void ng_mmc_insert(NgMmc *m, u8 *data, u32 blocks, const u8 cid[16], int read_only);

/* After ng_mmc_insert: a real card's own CSD (csd, NULL to keep the one
 * built) and OCR (0 to keep 80FF8000h). The card's size is then its CSD's,
 * at most the blocks given to ng_mmc_insert; it is write-protected if its
 * CSD says so, and if read_only is set its CSD is made to say so
 * (TMP_WRITE_PROTECT, CRC set again). */
void ng_mmc_card_registers(NgMmc *m, const u8 csd[16], u32 ocr, int read_only);

/* A CSD's card command classes (CCC, bits 95-84). */
u32 ng_mmc_csd_ccc(const u8 csd[16]);

/* Blocks of 512 bytes a CSD gives the card (C_SIZE, C_SIZE_MULT,
 * READ_BL_LEN), and whether it is write-protected (TMP or PERM). */
u32 ng_mmc_csd_blocks(const u8 csd[16]);
int ng_mmc_csd_protected(const u8 csd[16]);

u32 ng_mmc_read(NgMmc *m, u32 off);
void ng_mmc_write(NgMmc *m, u32 off, u32 v, u64 now);

/* Command idx with argument arg to the card from another host on its
 * lines (the audio DSP's controller): its response as sent, index byte
 * first (6 bytes, or 17 for an R2), in out. Returns the length, 0 when the
 * card does not answer. A read command opens a read for
 * ng_mmc_card_read; writes are the phone's only. */
int ng_mmc_card_command(NgMmc *m, unsigned idx, u32 arg, u8 out[17], u64 now);

/* Up to n bytes of the read the other host started (CMD17 or CMD18) into
 * out; returns how many (0: none open, or past the card's end). */
int ng_mmc_card_read(NgMmc *m, u8 *out, int n);

/* Finishes a command whose time has come. */
void ng_mmc_advance(NgMmc *m, u64 now);

/* When the next thing happens, or ~0 if nothing is pending. */
u64 ng_mmc_next_event(const NgMmc *m);

/* Whether the card has data for the port (dir NG_MMC_READ) or takes it
 * (NG_MMC_WRITE): the DMA request towards the controller. */
int ng_mmc_data_ready(const NgMmc *m, int dir);

/* Whether interrupt source id (NG_MMC_SRC_*) is asserted. */
int ng_mmc_line(const NgMmc *m, int id);

#endif
