/* ngage-emu: the Nokia N-Gage (NEM-4 / RH-29) as a whole machine. */
#ifndef NG_MACHINE_H
#define NG_MACHINE_H

#include "adsp.h"
#include "air.h"
#include "arm915t.h"
#include "asic.h"
#include "battery.h"
#include "bus.h"
#include "cdsp.h"
#include "fault.h"
#include "flash.h"
#include "imei.h"
#include "keys.h"
#include "mmccid.h"
#include "nokiafw.h"
#include "romimage.h"

/* Clocks, from the NEM-4 service manual: a 26 MHz VCXO is the system
 * clock; after reset the MCU runs on it directly until software starts
 * its DPLL, which can take it up to 104 MHz. */
#define NG_SYSCLK_HZ  26000000u
#define NG_CPU_MAX_HZ 104000000u
#define NG_LCD_W      176
#define NG_LCD_H      208

typedef struct NgMachine
{
    NgBus bus;
    ArmCpu cpu;
    NgAsic asic;
    NgFlash flash[NG_FLASH_CHIPS];
    NgAdsp adsp; /* the audio DSP, see adsp.h */
    /* Run the audio DSP's firmware instead of asic.c's stand-in: set by
     * the host when the image is loaded, unless told otherwise. */
    int adsp_real;
    int adsp_running; /* booted and let run by the UEM */
    u64 adsp_mcu_at;  /* CPU cycle the DSP has caught up with */
    u64 adsp_frac;    /* remainder of the clock conversion */
    /* The cellular DSP, which runs its own program. */
    NgCdsp cdsp;
    NgAir air; /* what it receives */
    u64 cdsp_mcu_at, cdsp_frac;
    const NgModel *model; /* which phone the firmware is for */
    NgRomInfo rom_info;
    u8 *rom;        /* flash contents, NG_FLASH_IMAGE_SIZE bytes */
    u8 *sdram;      /* 16 MB */
    const u8 *boot; /* ng_machine_boot; NULL: the flash */
    u32 boot_size;
    /* Display contents, for the host: per pixel 0x0RGB (12 bits, NEM-4) or
     * RGB565 (RH-29), as the model's lcd_bits says. */
    u16 framebuffer[NG_LCD_W * NG_LCD_H];
    /* Keys held on the device: NG_KEY_BIT(NgKey) set while down. */
    u32 keys;
    u32 keys_stuck, keys_dead; /* fault.h */
    NgFaults faults;
    NgBattery battery;             /* off: fixed readings, battery.h */
    char imei[NG_IMEI_DIGITS + 1]; /* see imei.h */
    u8 mmc_cid[NG_CID_BYTES];      /* the memory card's CID, see mmccid.h */
    /* The memory card in the slot: its contents (card_blocks 512-byte
     * blocks, kept by the host), or NULL for an empty slot. */
    u8 *card;
    u32 card_blocks;
    int card_read_only; /* write-protected (as a retail game card is) */
    /* A real card's own CSD and OCR (from an image of it), used instead of
     * the ones built: card_csd if card_has_csd, card_ocr if not 0. */
    u8 card_csd[16];
    int card_has_csd;
    u32 card_ocr;
    /* Current ARM915T clock: NG_SYSCLK_HZ after reset, then whatever the
     * guest programs into the MCU DPLL. */
    u32 cpu_hz;
    /* ng_machine_trace_mmcif: the driver's DoControl, its exit, and the
     * call being traced (function, its two arguments). */
    struct
    {
        u32 entry, exit_, fn, a1, a2;
    } mmcif;
} NgMachine;

/* Takes a copy of a flash image (NG_FLASH_IMAGE_SIZE bytes, see
 * nokiafw.h); NULL: a NEM-4 with nothing in its flash. Returns 0 on failure. */
int ng_machine_init(NgMachine *m, const u8 *flash);
/* The same with nothing in the flash, for ng_machine_boot. */
int ng_machine_init_empty(NgMachine *m, const NgModel *model);
/* From now on the phone starts this system and not what is in its flash, as
 * PhantomOS's ngboot would leave it: the image (a Linux zImage with its device
 * tree) is at NG_BOOT_PA in the SDRAM and runs from its first byte, with
 * r0 = 0, r1 = all ones, r2 = 0, and MMU, caches and interrupts off. The
 * caller keeps the image. Resets the phone. Returns 0 if it is too large. */
#define NG_BOOT_PA  0x0A008000u
#define NG_BOOT_MAX 0x00800000u
int ng_machine_boot(NgMachine *m, const u8 *image, u32 size);
void ng_machine_free(NgMachine *m);
void ng_machine_reset(NgMachine *m);

/* Logs each call into the memory card driver that games ask about their
 * card (GD1DRV.ldd, device "MmcIf": an ECP game's check): its function,
 * arguments and result, and the card information returned. Found by its
 * code in the firmware. Uses the CPU's one hook: on a boot that formats
 * C: it takes the hook over once the start-up reason has been answered.
 * Returns 1 if installed, 0 with a reason. */
int ng_machine_trace_mmcif(NgMachine *m, char *err, int errlen);
ArmStop ng_machine_run(NgMachine *m, u64 cycles);
/* The battery goes away now: the machine is off, as ng_machine_run then says.
 * With again it also comes back at once, and the phone starts cold. */
void ng_machine_power_cut(NgMachine *m, int again);
/* The host reports the held keys whenever they change. */
void ng_machine_set_keys(NgMachine *m, u32 keys);
/* Takes up to max samples of the phone's sound made so far (16-bit mono
 * at NG_AUDIO_HZ, see pcm.h); returns how many. */
int ng_machine_audio(NgMachine *m, s16 *out, int max);

#endif
