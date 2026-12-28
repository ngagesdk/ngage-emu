/* ngage-emu: the N-Gage's Nokia ASIC (memory controller and peripherals).
 *
 * Only registers whose address and role are established are modelled.
 * Every other access inside a device window is reported through
 * ng_bus_unhandled(), so strict mode stops on it with the PC.
 *
 * Provenance tags, as in machine.c:
 *   [ROM]  read from the ROM's own code (bootstrap or kernel variant)
 *   [HYP]  working hypothesis
 *   [CAL]  value to be measured on hardware */
#ifndef NG_ASIC_H
#define NG_ASIC_H

#include "arm920t.h"
#include "btmod.h"
#include "bus.h"
#include "cell.h"
#include "mmc.h"
#include "model.h"
#include "simcard.h"
#include "tone.h"

/* [ROM] Physical windows, from the bootstrap's memory-map table. The kernel
 * uses virtual 0x59E00000 for the memory controller and 0x58000000 for the
 * peripheral window (its accessors add offsets to that base). */
#define NG_MEMCTL_PA   0x08000000u
#define NG_MEMCTL_SIZE 0x00001000u
#define NG_PERIPH_PA   0x0C000000u
#define NG_PERIPH_SIZE 0x00200000u

/* The first 64 KB of the peripheral window, PA 0x0C000000. [ROM] The
 * bootstrap copies code to 0x0C004748 and runs it there with the
 * instruction cache off (while it retunes the memory interface), and the
 * abort handlers keep state at 0x0C0047DC. [DEV] A phone's data reads
 * show 2 KB of RAM at +4000, repeated through +4000-+7FFF and again at
 * +C000-+FFFF, and all ones at +0000-+3FFF and +8000-+BFFF. [ROM] The
 * kernel calls Thumb code at +0CF4-+0F38 there (a table at flash
 * 0x2CD9B0, chosen by the chip revision): [HYP] an on-chip ROM that data
 * reads cannot see. Its contents are unknown, so the emulator stops on
 * any access to it. */
#define NG_ISRAM_PA   0x0C000000u
#define NG_ISRAM_SIZE 0x00010000u /* the whole window */
#define NG_SRAM_SIZE  0x00000800u /* the RAM in it */

/* Kernel debug-text port (see asic.c). */
/* Trace port [HYP]: 64 KB per channel, kernel virtual 0x58200000 +
 * (channel << 16); the debug text port is its top channels. */
#define NG_TRACE_PA     0x0D000000u
#define NG_TRACE_SIZE   (NG_DBGPORT_PA - NG_TRACE_PA)
#define NG_DBGPORT_PA   0x0DE00000u
#define NG_DBGPORT_SIZE 0x00200000u
#define NG_DBGPORT_LINE 256

/* DSP memory as the ARM sees it (see asic.c). */
#define NG_DSPMEM_PA   0x0C010000u
#define NG_DSPMEM_SIZE 0x000F0000u
/* MCU-DSP shared memory (see asic.c). */
#define NG_MDI_PA   0x0C100000u
#define NG_MDI_SIZE 0x00020000u
#define NG_REGS_PA  0x0C120000u /* the register part of the window */

#define NG_INTC_BANKS   3 /* 3 x 32 sources */
#define NG_TIMERS       6
#define NG_IRQ_GROUPS   7
#define NG_FBUS_QUEUE   1024 /* bytes on their way to the FBUS port */
#define NG_FBUS_REGS    0x40 /* 0x150500..0x15057F, 16-bit registers */
#define NG_PLAIN_REGS   128  /* room for asic.c's plain_regs table */
#define NG_DPLLS        3
#define NG_SIM_REGS     16 /* 0x150800..0x15081F, 16-bit */
#define NG_DMA_CHANNELS 7  /* 0x120300..0x1204BF, see asic.c */
#define NG_DMA_REGS     16 /* 32-bit registers per channel */

typedef struct NgTimer
{
    u32 mode, served, prescaler, counter, reload;
    u64 frac;     /* clock-tick remainder, in tick*cpu_hz units */
    u32 pre_left; /* input ticks the prescaler has counted */
} NgTimer;

/* What the phone's analogue inputs read. The host may change the readings
 * between runs; they and the counts stay through a reset. */
#define NG_ADC_CHANNELS 14u    /* UEM channels, see asic.c */
#define NG_ADC_BSI      6u     /* the battery's BSI resistor */
#define NG_ADC_VCHAR    9u     /* the charger's voltage [HYP] */
#define NG_ADC_ICHAR    10u    /* the charging current [HYP] */
#define NG_ADC_VBAT     12u    /* the battery's voltage */
#define NG_ADC_MAX      0x3FFu /* 10 bits */

#define NG_CHARGE_ON 256

typedef struct NgSense
{
    const NgModel *model;           /* whose readings these are; NULL: the NEM-4's */
    u16 adc[NG_ADC_CHANNELS];       /* raw readings of the UEM's ADC */
    u32 adc_reads[NG_ADC_CHANNELS]; /* how often the phone took each */
    u16 zocus_ref, zocus_sample;    /* the current sensor's reference and sample */
    u32 zocus_reads;                /* how often the phone took a sample */
    int charger;                    /* one is plugged in */
    int charge_switch;              /* set by the UEM: 0 open to NG_CHARGE_ON closed */
} NgSense;

/* The SIM card's pins, as the UEM drives them. */
#define NG_SIM_PIN_RESET 1u /* released */
#define NG_SIM_PIN_CLOCK 2u /* it runs, at NG_SIM_CLK_HZ */
#define NG_SIM_CLK_HZ    3250000u

typedef struct NgAsic
{
    NgBus *bus;
    ArmCpu *cpu;
    const NgModel *model; /* set before ng_asic_init */
    u32 memctl[NG_MEMCTL_SIZE / 4];
    u8 sram[NG_SRAM_SIZE]; /* on-chip RAM, see above */
    u8 dspmem[NG_DSPMEM_SIZE];
    u8 mdi[NG_MDI_SIZE];
    /* The cellular DSP running its own program (cdsp.h, owned by the
     * machine): then the two memories above are its. cdsp_real asks for
     * it, cdsp_start says that ENOS let it go. */
    struct NgCdsp *cdsp;
    u8 cdsp_real, cdsp_start;
    u16 cdsp_seen; /* its messages up to this word of the ring are recorded */
    /* Interrupt controller: per bank, the IRQ and FIQ enable masks and
     * the level of each source. */
    u32 irq_enable[NG_INTC_BANKS];
    u32 fiq_enable[NG_INTC_BANKS];
    u32 source[NG_INTC_BANKS];
    u32 level[NG_INTC_BANKS];   /* sources held by interrupt groups, see asic.c */
    u32 intc_1c[NG_INTC_BANKS]; /* +1C, one per bank for IRQ and FIQ */
    NgTimer timer[NG_TIMERS];
    u32 clock;                      /* 0x120014 sets, 0x120018 clears bits */
    u32 clk_ctrl;                   /* 0x120004 */
    u32 clk_ack;                    /* 0x120020, see asic.c */
    char dbg_line[NG_DBGPORT_LINE]; /* debug-port message being built */
    int dbg_len;
    u32 trace_writes;         /* writes to the trace port */
    u32 clk_08;               /* 0x120008 */
    u32 clk_34, clk_38;       /* 0x120034 / 0x120038 */
    u32 dpll[NG_DPLLS];       /* 0x148000, 0x149000, 0x14A000 */
    u64 dpll_lock_at;         /* CPU cycle the CPU's DPLL locks at; 0: it is not locking */
    u32 dpll_hz;              /* the CPU's clock from then on */
    u64 adc_ready;            /* CPU cycle the UEM's ADC has its result at */
    u32 cpu_hz;               /* CPU clock the DPLL gives */
    u32 cpu_dpll;             /* ng_asic_set_cpu_clock; 0: the firmware's */
    u32 plain[NG_PLAIN_REGS]; /* storage registers, see asic.c */
    /* Display interface at 0x121200, see asic.c. */
    u32 lcd_cfg, lcd_ctrl, lcd_data;
    u64 lcd_words;                      /* data words sent, for the log */
    u16 *lcd_fb;                        /* the panel's picture (XRGB4444, RGB565 on the RH-29), set by the machine */
    u32 lcd_pixels;                     /* pixels in lcd_fb */
    u16 lcd_x0, lcd_x1, lcd_y0, lcd_y1; /* the panel's write window, inclusive */
    u16 lcd_x, lcd_y;                   /* next pixel the panel writes */
    u8 lcd_param;                       /* parameter words since the command */
    u8 lcd_cmd;                         /* last panel command */
    u8 lcd_short;                       /* NEM-4: a window was not sent whole, so no pictures */
    u32 lcd_range;                      /* its first word */
    u8 lcd_args[4];                     /* first parameter bytes, for the RH-29's panel */
    u8 lcd_madctl, lcd_colmod;          /* its scan directions and pixel format */
    u32 lcd_state;                      /* its status word, but for those two */
    /* DMA controller at 0x120060 and 0x120300, see asic.c. */
    u32 dma_cfg; /* 0x120060: 4 bits per channel */
    u32 dma_reg[NG_DMA_CHANNELS][NG_DMA_REGS];
    u64 dma_done_at[NG_DMA_CHANNELS];   /* cycle a running transfer ends; 0: idle */
    u8 dma_wait[NG_DMA_CHANNELS];       /* waits for its peripheral's request */
    u64 dma_group_at[NG_DMA_CHANNELS];  /* when a transfer's next group began */
    u32 dma_group_cyc[NG_DMA_CHANNELS]; /* and the cycles each takes */
    /* Serial bus to the companion chips at 0x150420, see asic.c. */
    u16 sbus_len, sbus_cmd, sbus_data, sbus_data_hi;
    u64 sbus_busy;        /* cycle the transfer under way ends */
    u32 sbus_regs[0x200]; /* by register address */
    u16 reg_150004;
    u64 now;     /* CPU cycle the timers are advanced to */
    u64 run_end; /* CPU cycle the current run ends at, see periph_store */
    /* 32 kHz frame counter at 0x150112-0x150116, see asic.c. */
    u16 frame_count, frame_reload, frames, frame_cmp;
    /* GENIO ports A and B at 0x150200, see asic.c. */
    u16 genio_latch[2], genio_dir[2], genio_cfg[2], genio_in[2];
    u16 genio_ctl, genio_drive, genio_line;             /* 0x150200, MBUS 0x15021C, 0x15021E */
    u16 mbus[3];                                        /* MBUS 0x150220, 0x150222, 0x150238 */
    u16 grp_pend[NG_IRQ_GROUPS], grp_en[NG_IRQ_GROUPS]; /* second-level interrupt groups, see asic.c */
    u16 setclr;                                         /* 0x150030 / 0x150032 */
    u16 setclr2;                                        /* 0x150034 / 0x150036 */
    u16 clkmode;                                        /* 0x150002, see asic.c */
    u16 fbus[NG_FBUS_REGS];                             /* FBUS serial port, see asic.c */
    u64 fbus_tx_at;                                     /* cycle the half word being sent has gone out; 0: none */
    u64 fbus_rx_at;                                     /* cycle the next received byte is complete; 0: none */
    u8 fbus_in[NG_FBUS_QUEUE];                          /* bytes on the line to the phone */
    u16 fbus_in_pos, fbus_in_n;
    u8 fbus_rx;            /* last byte received */
    u8 fbus_wake;          /* the start of a byte raises the wake-up interrupt */
    u8 fbus_frame[2][300]; /* frame from and to the phone, for the log */
    u16 fbus_frame_len[2];
    void (*fbus_out)(void *ctx, u8 byte); /* what is attached to the port; NULL: nothing */
    void *fbus_out_ctx;
    u16 reset_cause; /* what the software wrote to 0x150000 to reset the phone; 0: power-on */
    u64 frame_frac;
    u64 clock32k;              /* 32768 Hz ticks since reset */
    u64 uem_wd_end;            /* clock32k tick the UEM's watchdog runs out at, see asic.c */
    u8 uem_wd_step;            /* values of its unlock sequence seen, see asic.c */
    int power_off;             /* the watchdog ran out: the UEM switched the phone off */
    u64 asic_wd_end;           /* the same for the ASIC's own watchdog, 0: not started */
    int restart;               /* and it did: the phone starts again */
    u64 rtc_start;             /* UEM real-time clock at reset, in seconds; see asic.c */
    u16 adc_sel;               /* UEM ADC control (channel), see asic.c */
    u8 adc_vbat, adc_vbat_set; /* channel 12 is the battery: now, from the next write on */
    NgSense sense;             /* what the ADC and the current sensor read */
    int charger;               /* sense.charger as last seen, see asic.c */
    u64 charge_t0;             /* clock32k tick the charge switch's pulses began at */
    u64 charge_n;              /* pulses begun since */
    /* the current sensor's measurement, see "Zocus" */
    u64 zocus_t0;    /* clock32k tick it was started at */
    u64 zocus_step;  /* steps done since */
    u32 zocus_steps; /* of those, in the measurement under way */
    int zocus_sum;
    /* Faults (fault.h). */
    u8 sbus_fault[8]; /* by device (register / 0x20): the data line held 1 low, 2 high */
    int sim_open;     /* the SIM card's contacts are open */
    int sim_mute;     /* it lost its power that way: silent until its next reset */
    /* Keypad and the pin ports D and E it is wired to, see asic.c. */
    u32 keys;           /* NG_KEY_BIT mask of the keys held */
    u16 port_data[2];   /* 0x150400, 0x15040C: output data */
    u8 port_mode[2][4]; /* the set/clear registers +2, +4, +8, +A */
    u16 kp_low;         /* key lines that read low at the last update */
    /* General-purpose pins at 0x120C00, see asic.c. */
    u32 gpio_out, gpio_input, gpio_in, gpio_cfg; /* gpio_input: 1 = input */
    u64 adsp_sent, adsp_got;                     /* bytes to and from the audio DSP, for testpoint.h */
    /* Stand-in for the audio DSP on the serial port at 0x150500, see asic.c. */
    u8 uart_rx[16];            /* receive FIFO */
    u8 uart_rx_wp, uart_rx_rp; /* its write and read positions */
    u64 uart_tx_done_at;       /* cycle the transmit FIFO has emptied; 0: idle */
    u8 adsp_out[512];          /* bytes on their way from the audio DSP */
    u16 adsp_out_len, adsp_out_pos;
    u64 adsp_byte_at; /* cycle the next of them arrives; 0: none */
    u64 adsp_boot_at; /* cycle the audio DSP has started; 0: not due */
    u8 adsp_in[300];  /* frame coming from the phone */
    u16 adsp_in_len;
    u8 adsp_on, adsp_seq, adsp_sync;
    /* The real audio DSP instead of the stand-in (set by the machine). */
    u8 adsp_real;
    u8 link_byte[64]; /* bytes from the phone to it, with the cycle each starts */
    u64 link_at[64];
    u8 link_head, link_n;
    u64 link_free_at;    /* cycle the serial line is free again */
    u8 adsp_dsp_in[300]; /* frame coming from it, for the log */
    u16 adsp_dsp_in_len;
    /* The Bluetooth module on serial bus device 5, see btmod.h. */
    NgBtModule bt;
    /* Stand-in for the DSP's side of the MDI mailboxes, see asic.c. */
    u64 dsp_hello_at; /* cycle of the DSP's first message; 0: none due */
    u32 dsp_m2d_msgs; /* MCU-to-DSP messages taken */
    u8 dsp_taking;    /* they are being taken: not again from inside that */
    /* DevSound's sample stream to the DSP (resource 0xE8, asic.c) */
    u8 pcm_open, pcm_run, pcm_asked;
    u8 pcm_obj, pcm_dsp_obj; /* ENOS's object that opened it; the DSP's */
    u32 pcm_buf;             /* where the phone puts the samples */
    u32 pcm_len;             /* samples a request asks for */
    u64 pcm_check_at;        /* when to look at the queue again */
    u8 pcm_cut;              /* volume: 3 dB steps below full scale; DS_MUTE: none */
    u8 speech;               /* the phone has opened a call's sound, both ways */
    u8 talking;              /* the other side of a call is heard */
    u32 talk_n;              /* samples of it so far */
    NgTone tone;             /* the tones it is asked to play */
    NgCell cell;             /* the GSM cell it receives (cell.h) */
    u32 cell_dropped;        /* cell messages the full ring had no room for */
    struct NgPnLog *pn_log;  /* where the messages with the DSP are recorded, or NULL */
    u8 rom_seen[128];        /* on-chip ROM entries already reported, one bit a word */
    const char *imei;        /* the phone's IMEI, 15 digits (set by the machine; NULL: none) */
    NgMmc mmc;               /* MMC host controller 0x120600, see mmc.h */
    /* SIM interface and card, see asic.c */
    NgSimCard sim;
    int sim_on;    /* card powered and out of reset */
    u8 sim_pins;   /* NG_SIM_PIN_ */
    u64 sim_bytes; /* over its data line, both ways, for testpoint.h */
    u16 sim_reg[NG_SIM_REGS];
    u16 sim_status;
    int sim_rx_want; /* receive count: +08 plus one, then 16 */
    int sim_rx_got;  /* bytes received towards it */
    u8 sim_rx[288];  /* received, not yet read */
    int sim_rx_pos, sim_rx_n;
    u8 sim_tx[32]; /* written, not yet sent */
    int sim_tx_n;
    u8 sim_out[NG_SIM_MAX_OUT * 2]; /* the card's answer, not yet sent */
    int sim_out_pos, sim_out_n;
    u64 sim_next_at; /* end of the character on the line; 0: idle */
} NgAsic;

void ng_asic_init(NgAsic *a, NgBus *bus, ArmCpu *cpu);
/* The SIM card's contacts close or open. */
/* Puts a PhoNet frame of n bytes, header first, in the mailbox as if the
 * cellular DSP had sent it. Returns 0, with the reason in err, if the phone
 * cannot take it. */
int ng_asic_dsp_inject(NgAsic *a, const u8 *frame, u32 n, char *err, int errlen);
void ng_asic_sim_contact(NgAsic *a, int closed);
/* The battery was gone and is back: what a restart keeps in the chips is
 * lost, except the clock and what else the backup battery holds. */
void ng_asic_power_on(NgAsic *a);
/* The readings a phone on its battery gives (see asic.c). */
void ng_asic_sense_defaults(NgSense *s, const NgModel *model);
/* The CPU's clock where the firmware asks for its usual 104 MHz: the DPLL value
 * for the clock nearest to mhz that it can give, with *hz that clock; 0 if mhz
 * is outside NG_CPU_MHZ_MIN to NG_CPU_MHZ_MAX. */
#define NG_CPU_MHZ_MIN 52
#define NG_CPU_MHZ_MAX 312
u32 ng_cpu_dpll(double mhz, u32 *hz);
/* Takes ng_cpu_dpll's value, before the phone starts. It stays through a
 * reset; 0: the firmware's own clock. See asic.c, "Another CPU clock". */
void ng_asic_set_cpu_clock(NgAsic *a, u32 dpll);
/* The cellular DSP's signals for the main processor: NG_CDSP_SENT and
 * NG_CDSP_TOOK. */
void ng_asic_cdsp_signal(NgAsic *a, int what);

/* The gain of the amplifier behind the cellular DSP's sound, Q15. */
u16 ng_asic_sound_gain(const NgAsic *a);
void ng_asic_reset(NgAsic *a);
/* What the phone's boot code does that a system started after it counts on:
 * the processor's clock is at 104 MHz, and the UEM's watchdog can be set. */
void ng_asic_boot_state(NgAsic *a);
/* The keys held (NG_KEY_BIT mask), as the host reports them. */
void ng_asic_set_keys(NgAsic *a, u32 keys);

/* The levels of pins, for testpoint.h: 0 low, 1 high. */
int ng_asic_genio(const NgAsic *a, int pin); /* 0 to 31 */
int ng_asic_gpio(const NgAsic *a, int bit);  /* bit of the register, 0 to 31 */
int ng_asic_key_row(const NgAsic *a, int n);
int ng_asic_key_column(const NgAsic *a, int n);
/* Does the current sensor ask for the processor? */
int ng_asic_zocus_asks(const NgAsic *a);

/* A device raises or lowers interrupt source `id` (0..95). */
void ng_asic_set_source(NgAsic *a, int id, int level);

/* Brings the timers up to CPU cycle `now` (raising their interrupts), and
 * says at which cycle the next timer interrupt falls (~0 for none). */
void ng_asic_advance(NgAsic *a, u64 now);
u64 ng_asic_next_event(const NgAsic *a);

/* The real audio DSP's side of the serial port at 0x150500 (see asic.c):
 * the next byte the phone sent it whose start bit begins by CPU cycle
 * now, with that cycle, 0 for none; a byte from it. */
int ng_asic_link_take(NgAsic *a, u64 now, u8 *byte, u64 *at);
void ng_asic_link_put(NgAsic *a, u8 byte);

/* Bytes for the phone's FBUS receiver, from whatever is attached to the
 * port (see asic.c); it takes them at the port's bit rate. Returns how many
 * there was room for. What the phone sends goes to fbus_out. */
u32 ng_asic_fbus_put(NgAsic *a, const u8 *p, u32 n);

/* [HYP] What the UEM's ADC result register reads (see asic.c). */
#define NG_UEM_ADC_RESULT  0x3A
#define NG_UEM_ADC_BATTERY 461 /* a Nokia battery's BSI [DEV], see asic.c */
#define NG_SBUS_ID_REG     0x80

#endif
