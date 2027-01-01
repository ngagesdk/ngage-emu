/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MACH_NGAGE_NOTES_H
#define MACH_NGAGE_NOTES_H

#include <linux/of.h>
#include <linux/types.h>

/* Words in the on-chip RAM, which outlives a restart: see uem.c */
#define NOTE_LCD_PICTURES 0
#define NOTE_LCD_TIMEOUTS 1 /* the interface did not get idle */
#define NOTE_LCD_CONTROL  2 /* the configuration, as last read */

void ngage_note(unsigned int n, u32 value);
/* Around a sleep in which only the 32 kHz clock runs: timer.c */
bool ngage_sleep_begin(void);
void ngage_sleep_end(void);
int ngage_timer_state(char *text, int size);
void ngage_timer_again(void);

/* The N-Gage QD (RH-29); else it is the first N-Gage (NEM-4) */
static inline bool ngage_qd(void)
{
	return of_machine_is_compatible("nokia,ngage-rh29");
}

/* Turns the light of the display and keys on, for a while: see uem.c */
void ngage_light(void);
bool ngage_light_is_on(void);
void ngage_bus_clock(u32 hz);
void ngage_light_again(void);

/* The display's panel, on or off: lcd.c */
void ngage_panel(bool on);
bool ngage_panel_on(void);
bool ngage_power_irq(void); /* in keypad.c, true if it was the power key */

/* The serial bus, 16 bits a frame: chip in bits 5-7, register in 0-4 */
u16 ngage_bus_read(u8 address);
void ngage_bus_write(u8 address, u16 value);

/* The charger and the battery: uem.c, and for the QD charge.c */
#define CHARGE_NONE 0 /* no charger */
#define CHARGE_RUNS 1
#define CHARGE_FULL 2
#define CHARGE_NOT  3 /* there is one, and it does not charge */
void ngage_charge_switch(bool closed);
bool ngage_charger_there(void);
unsigned int ngage_adc(unsigned int channel); /* the sum of 8; may sleep */
unsigned int ngage_battery_mv(void);
#ifdef CONFIG_NGAGE_CHARGE
void ngage_charge_watch(void);
unsigned int ngage_charge_state(void);
unsigned int ngage_charge_mv(void);
#else
static inline void ngage_charge_watch(void)
{
}
static inline unsigned int ngage_charge_state(void)
{
	return CHARGE_NOT;
}
static inline unsigned int ngage_charge_mv(void)
{
	return 0;
}
#endif

/* The DSP for music, adsp.c: uem.c starts it, mmc.c lends it the card. */
#ifdef CONFIG_NGAGE_ADSP
bool ngage_adsp_on(void);
bool ngage_adsp_irq(void);
void ngage_adsp_wants_card(bool yes);
#else
static inline bool ngage_adsp_on(void)
{
	return false;
}
static inline bool ngage_adsp_irq(void)
{
	return true;
}
static inline void ngage_adsp_wants_card(bool yes)
{
}
#endif
void ngage_uem_adsp(bool run, bool card);
int ngage_card_lend(bool lend);

/* The DSP has a stream, whose samples are in the SDRAM: sound.c */
#if defined(CONFIG_NGAGE_ENOS) || defined(CONFIG_NGAGE_SOUND)
bool ngage_sound_open(void);
#else
static inline bool ngage_sound_open(void)
{
	return false;
}
#endif

#endif
