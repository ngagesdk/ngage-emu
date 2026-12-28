/* ngage-emu: the Bluetooth module's processor running its own firmware.
 *
 * The LRB-2 module (N430) carries Nokia's Bluetooth chip (BT102, marked
 * Nokia 4370853), an Infineon radio and a 4 Mbit ST M28R400CB flash. Its
 * firmware is the 0x25 block of the phone's MCU file (nokiafw.h): ARM
 * code linked at 0x8010. What is known of the chip comes from that code
 * alone; see btcpu.c for the memory map and the registers worked out so
 * far, each marked [IMG] (read from the firmware) or [HYP]. */
#ifndef NG_BTCPU_H
#define NG_BTCPU_H

#include "arm915t.h"
#include "bus.h"

#define NG_BTCPU_FLASH_SIZE 0x80000u /* M28R400CB: 4 Mbit */
#define NG_BTCPU_APP_BASE   0x8010u  /* where the firmware is linked [IMG] */
#define NG_BTCPU_RAM_BASE   0x40000u /* [IMG] */
#define NG_BTCPU_RAM_SIZE   0x8000u  /* [IMG] the start-up code's limit, 0x48000 */
#define NG_BTCPU_IO_BASE    0x60000u /* [IMG] */
#define NG_BTCPU_IO_SIZE    0x1000u
#define NG_BTCPU_EE_BASE    0x4000u /* EEPROM emulation, two blocks [IMG] */
#define NG_BTCPU_EE_SIZE    0x2000u
#define NG_BTCPU_HZ         13000000u /* [HYP] half the 26 MHz system clock */

typedef struct NgBtCpu
{
    ArmCpu cpu;
    NgBus bus;
    u8 flash[NG_BTCPU_FLASH_SIZE];
    u8 ram[NG_BTCPU_RAM_SIZE];
    u16 io[NG_BTCPU_IO_SIZE / 2]; /* registers: what was last written [HYP] */
    u32 io_reads[NG_BTCPU_IO_SIZE / 2], io_writes[NG_BTCPU_IO_SIZE / 2];
    int log_io;    /* log every register access */
    int fl_mode;   /* the flash's read mode, see btcpu.c */
    u8 fl_cmd;     /* first cycle of a two-cycle command */
    u16 fl_status; /* its status register */
    u64 tmr_at[3]; /* 0x607E0 timers: cycle each runs out, 0 for stopped */
    u64 slot_at;   /* cycle of the next slot interrupt, 0 for none */
    /* the phone's side of the link (see btcpu.c) */
    u16 ph_status; /* status the phone reads in its reg 6 */
    u16 ph_hdr;    /* header the phone reads in reg 8 */
    u16 ph_hdr_in; /* header the phone last wrote */
    u16 ph_reason; /* reset reason the phone reads in reg 9 */
    u16 ph_new;    /* status bits raised since the owner last looked */
} NgBtCpu;

/* Sets the module up with firmware fw (size bytes, linked at 0x8010) in
 * its flash. Returns 0 when it does not fit. */
int ng_btcpu_init(NgBtCpu *b, const u8 *fw, u32 size);
void ng_btcpu_reset(NgBtCpu *b);
/* [HYP] Two freshly formatted EEPROM emulation blocks (see btcpu.c). */
void ng_btcpu_format_eeprom(NgBtCpu *b);
/* Writes Bluetooth address addr (as printed, first byte first) into the
 * freshly formatted EEPROM. */
void ng_btcpu_set_address(NgBtCpu *b, const u8 addr[6]);
/* The phone's accesses to its link registers (btldd.ldd's numbering,
 * see btmod.c): reg 0 data, 1 length, 8 header, 9 reset reason, 10 wake. */
u16 ng_btcpu_link_read(NgBtCpu *b, u32 reg);
void ng_btcpu_link_write(NgBtCpu *b, u32 reg, u16 v);
ArmStop ng_btcpu_run(NgBtCpu *b, u64 cycles);

#endif
