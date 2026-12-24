#include "testpoint.h"

#define POWER   "Power"
#define ADSP    "Audio DSP"
#define CODEC   "Audio codec"
#define FLASH   "Flash memory"
#define KEYPAD  "Keypad"
#define ROCKER  "Joystick and music key"
#define DISPLAY "Display"
#define SIM     "SIM card"
#define CARD    "Memory card"
#define USB     "USB"

#define ROW_WANT   "high; low while one of its keys is held"
#define COL_WANT   "low; pulses while a key is held"
#define PRESS_WANT "high; low while pressed"
#define LCD_WANT   "busy while the picture changes"
#define FLASH_WANT "busy while the phone runs"
#define FLASH_UNIT "accesses"
#define NO_CABLE   "the emulator has no USB cable"

/* Where a point's state comes from. */
typedef enum
{
    FROM_NONE,
    FROM_BATTERY,
    FROM_ZOCUS,
    FROM_RUNNING,
    FROM_GENIO, /* pin arg */
    FROM_GPIO,  /* pin arg */
    FROM_ROW,   /* arg */
    FROM_COL,   /* arg */
    FROM_LINK_OUT,
    FROM_LINK_IN,
    FROM_FLASH, /* chip select arg */
    FROM_FLASH_ALL,
    FROM_LCD,
    FROM_SIM_RESET,
    FROM_SIM_CLOCK,
    FROM_SIM_DATA,
    FROM_MMC_CLOCK,
    FROM_MMC_COMMAND,
    FROM_MMC_DATA,
    FROM_MMC_WRITTEN,
    FROM_SLOT_COMMAND,
    FROM_SLOT_DATA,
    /* from here on only with the audio DSP's own firmware */
    FROM_DSP_FLASH,
    FROM_DSP_FLASH_READ,
    FROM_DSP_FLASH_WRITE,
    FROM_CODEC_BIT,
    FROM_CODEC_FRAME,
    FROM_CODEC_DATA
} Source;

static const struct
{
    Source from;
    u8 arg;
    NgTestPoint tp;
} points[NG_TESTPOINTS] = {
    { FROM_BATTERY, 0, { 398, NG_TP_ADC, POWER, "Battery (VBAT)", "behind the current sensor's resistor R382", "3.7 V, 3.2 to 4.2 V", NULL, NULL } },
    { FROM_ZOCUS, 0, { 902, NG_TP_LEVEL, POWER, "Current sensor's interrupt", "N301 Zint, to UPP GPIO19", "asks when it has measured", "asks for the processor", "nothing to say" } },
    { FROM_RUNNING, 0, { 904, NG_TP_LEVEL, POWER, "VCOREA and VMEMA enable", "N261 and N267 EN, from the UEM (UEMRST)", "high (3.7 V) while the phone is on", "high (3.7 V): VCOREA and VMEMA on", "low: VCOREA and VMEMA off" } },
    { FROM_GENIO, 16, { 903, NG_TP_LEVEL, POWER, "VAUX2 enable: audio DSP's pins and flash", "N264 EN, GENIO16", "high (1.8 V) while the audio DSP is in use", "high (1.8 V): VAUX2 on (3.1 V)", "low: VAUX2 off" } },
    { FROM_GENIO, 25, { 901, NG_TP_LEVEL, POWER, "VAUD enable: audio codec", "N265 EN, GENIO25", "high (1.8 V) while the codec is in use", "high (1.8 V): VAUD on (3.1 V)", "low: VAUD off" } },
    { FROM_GENIO, 14, { 900, NG_TP_LEVEL, POWER, "VHPA enable: headphone amplifier", "N266 EN, GENIO14", "high while headphones play", "high (1.8 V): VHPA on (3.1 V)", "low: VHPA off" } },
    { FROM_GENIO, 8, { 4, NG_TP_LEVEL, POWER, "Loudspeaker amplifier's shutdown", "N330 _SHUTDOWN, GENIO8", "high while the loudspeaker plays", "high (1.8 V): amplifier on", "low: amplifier off" } },
    { FROM_NONE, 0, { 218, NG_TP_NONE, POWER, "GenTest0", "UPP GenTest0", "", "a test pin of the UPP with no known use", NULL } },

    { FROM_GPIO, 1, { 128, NG_TP_LEVEL, ADSP, "Request to the audio DSP", "UPP GPIO1 to the DSP", "changes when the two talk", NULL, NULL } },
    { FROM_GPIO, 0, { 129, NG_TP_LEVEL, ADSP, "Answer from the audio DSP", "the DSP to UPP GPIO0", "follows J128", NULL, NULL } },
    { FROM_LINK_OUT, 0, { 906, NG_TP_BUS, ADSP, "Serial line to the audio DSP", "DSP S11, through the UEM (IRLEDC)", "busy when the two talk", "bytes", NULL } },
    { FROM_LINK_IN, 0, { 907, NG_TP_BUS, ADSP, "Serial line from the audio DSP", "DSP S13, through the UEM (IRRXN)", "busy when the two talk", "bytes", NULL } },
    { FROM_DSP_FLASH, 0, { 567, NG_TP_BUS, ADSP, "Audio DSP's flash: chip enable", "DSP C5 (CE1#) to D551", "busy when the DSP starts", "data words", NULL } },
    { FROM_DSP_FLASH_READ, 0, { 562, NG_TP_BUS, ADSP, "Audio DSP's flash: output enable", "DSP C1 (OE#) to D551", "busy when the DSP starts", "data words read", NULL } },
    { FROM_DSP_FLASH_WRITE, 0, { 563, NG_TP_BUS, ADSP, "Audio DSP's flash: write enable", "DSP C2 (WE#) to D551", "quiet, but for commands", "words written", NULL } },

    { FROM_CODEC_BIT, 0, { 558, NG_TP_HZ, CODEC, "Bit clock", "DSP CLKR0, BCLK of the codec", "runs while sound plays", NULL, NULL } },
    { FROM_CODEC_FRAME, 0, { 561, NG_TP_HZ, CODEC, "Left/right clock", "DSP FSX0, LRC of the codec", "the sample rate while sound plays", NULL, NULL } },
    { FROM_CODEC_DATA, 0, { 560, NG_TP_BUS, CODEC, "Sound to the codec", "DSP DX0", "busy while sound plays", "samples", NULL } },
    { FROM_NONE, 0, { 559, NG_TP_NONE, CODEC, "Sound from the codec", "DSP DR0", "busy while the DSP records", "recording is not modelled", NULL } },

    { FROM_FLASH, 0, { 311, NG_TP_BUS, FLASH, "Chip select 0", "D311 _CE, UPP FLCS0X", FLASH_WANT, FLASH_UNIT, NULL } },
    { FROM_FLASH, 1, { 312, NG_TP_BUS, FLASH, "Chip select 1", "D310 _CE, UPP FLCS1X", FLASH_WANT, FLASH_UNIT, NULL } },
    { FROM_FLASH, 2, { 313, NG_TP_BUS, FLASH, "Chip select 2", "D313 _CE, UPP FLCS2X", FLASH_WANT, FLASH_UNIT, NULL } },
    { FROM_FLASH_ALL, 0, { 315, NG_TP_BUS, FLASH, "Clock, for all three", "D310, D311 and D313 CLK, UPP FLClk", FLASH_WANT, FLASH_UNIT, NULL } },

    { FROM_ROW, 0, { 196, NG_TP_LEVEL, KEYPAD, "Row 0", "GPIO12: left softkey, menu", ROW_WANT, NULL, NULL } },
    { FROM_ROW, 1, { 197, NG_TP_LEVEL, KEYPAD, "Row 1", "GPIO13: clear", ROW_WANT, NULL, NULL } },
    { FROM_ROW, 2, { 118, NG_TP_LEVEL, KEYPAD, "Row 2", "GPIO14: right softkey, *, #, edit", ROW_WANT, NULL, NULL } },
    { FROM_ROW, 3, { 119, NG_TP_LEVEL, KEYPAD, "Row 3", "GPIO15: 1, 2, 3, 0", ROW_WANT, NULL, NULL } },
    { FROM_ROW, 4, { 175, NG_TP_LEVEL, KEYPAD, "Row 4", "GPIO17: 4, 5, 6, send", ROW_WANT, NULL, NULL } },
    { FROM_ROW, 5, { 176, NG_TP_LEVEL, KEYPAD, "Row 5", "GPIO18: 7, 8, 9, end", ROW_WANT, NULL, NULL } },
    { FROM_COL, 0, { 117, NG_TP_LEVEL, KEYPAD, "Column 0", "GPIO8: left softkey, clear", COL_WANT, NULL, NULL } },
    { FROM_COL, 1, { 180, NG_TP_LEVEL, KEYPAD, "Column 1", "GPIO9: menu", COL_WANT, NULL, NULL } },
    { FROM_COL, 2, { 177, NG_TP_LEVEL, KEYPAD, "Column 2", "GPIO10: right softkey, 1, 4, 7", COL_WANT, NULL, NULL } },
    { FROM_COL, 3, { 178, NG_TP_LEVEL, KEYPAD, "Column 3", "GPIO11: *, 2, 5, 8", COL_WANT, NULL, NULL } },
    { FROM_COL, 4, { 179, NG_TP_LEVEL, KEYPAD, "Column 4", "GPIO16: #, 3, 6, 9", COL_WANT, NULL, NULL } },
    { FROM_COL, 5, { 116, NG_TP_LEVEL, KEYPAD, "Column 5", "GPIO30: edit, 0, send, end", COL_WANT, NULL, NULL } },

    { FROM_GENIO, 1, { 181, NG_TP_LEVEL, ROCKER, "Up", "GENIO1, rocker 1", PRESS_WANT, NULL, NULL } },
    { FROM_GENIO, 2, { 145, NG_TP_LEVEL, ROCKER, "Right", "GENIO2, rocker 2", PRESS_WANT, NULL, NULL } },
    { FROM_GENIO, 10, { 182, NG_TP_LEVEL, ROCKER, "Down", "GENIO10, rocker 3", PRESS_WANT, NULL, NULL } },
    { FROM_GENIO, 13, { 183, NG_TP_LEVEL, ROCKER, "Left", "GENIO13, rocker 4", PRESS_WANT, NULL, NULL } },
    { FROM_GENIO, 11, { 184, NG_TP_LEVEL, ROCKER, "Pressed", "GENIO11, rocker 5", PRESS_WANT, NULL, NULL } },
    { FROM_GENIO, 28, { 194, NG_TP_LEVEL, ROCKER, "Music key", "GENIO28", PRESS_WANT, NULL, NULL } },

    { FROM_GENIO, 4, { 912, NG_TP_LEVEL, DISPLAY, "Display reset", "GENIO4 to X133, through V101", "high while the display is on", NULL, NULL } },
    { FROM_LCD, 0, { 185, NG_TP_BUS, DISPLAY, "LCDM", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 186, NG_TP_BUS, DISPLAY, "LCDFSP", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 187, NG_TP_BUS, DISPLAY, "LCDLLClk", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 188, NG_TP_BUS, DISPLAY, "LCDDISPClk", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 189, NG_TP_BUS, DISPLAY, "LCDDa0", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 190, NG_TP_BUS, DISPLAY, "LCDDa1", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 191, NG_TP_BUS, DISPLAY, "LCDDa3", "UPP to X133, through V101", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 114, NG_TP_BUS, DISPLAY, "LCDDa4", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_LCD, 0, { 113, NG_TP_BUS, DISPLAY, "LCDDa5", "UPP to X133, through Z130", LCD_WANT, "words", NULL } },
    { FROM_NONE, 0, { 905, NG_TP_NONE, DISPLAY, "Display light", "UEM DLIGHT to D135 SD", "high while the light is on", "the register behind it is not known yet", NULL } },

    { FROM_SIM_RESET, 0, { 406, NG_TP_LEVEL, SIM, "Reset", "UEM to the SIM card", "high once the card has started", "high: the card runs", "low: the card is held" } },
    { FROM_SIM_CLOCK, 0, { 405, NG_TP_HZ, SIM, "Clock", "UEM to the SIM card", "3.25 MHz", NULL, NULL } },
    { FROM_SIM_DATA, 0, { 404, NG_TP_BUS, SIM, "Data", "UEM to and from the SIM card", "busy when the phone starts", "bytes", NULL } },

    { FROM_GENIO, 12, { 911, NG_TP_LEVEL, CARD, "Level shifter: EN1", "N470 EN1, GENIO12", "high while the card is used", NULL, NULL } },
    { FROM_GENIO, 15, { 910, NG_TP_LEVEL, CARD, "Level shifter: EN2", "N470 EN2, GENIO15", "low", NULL, NULL } },
    { FROM_MMC_CLOCK, 0, { 576, NG_TP_BUS, CARD, "Clock, processor's side", "N470 A1, UPP MMCClk", "busy when the card is used", "commands and data bytes", NULL } },
    { FROM_MMC_COMMAND, 0, { 578, NG_TP_BUS, CARD, "Command, processor's side", "N470 A3, UPP MMCCmd", "busy when the card is used", "commands", NULL } },
    { FROM_MMC_COMMAND, 0, { 577, NG_TP_BUS, CARD, "Command direction", "N470 Dir3, UPP MMCCmdDir", "turns with each command", "commands", NULL } },
    { FROM_MMC_DATA, 0, { 593, NG_TP_BUS, CARD, "Data, processor's side", "N470 A2, UPP MMCDa", "busy when the card is used", "data bytes", NULL } },
    { FROM_MMC_WRITTEN, 0, { 579, NG_TP_BUS, CARD, "Data direction", "N470 Dir2, UPP MMCDaDir", "turns for what is written", "data bytes written", NULL } },
    { FROM_SLOT_COMMAND, 0, { 913, NG_TP_BUS, CARD, "Command, card's side", "X553 CMD, also from the audio DSP", "busy when the card is used", "commands", NULL } },
    { FROM_SLOT_DATA, 0, { 914, NG_TP_BUS, CARD, "Data, card's side", "X553 DAT0, also from the audio DSP", "busy when the card is used", "data bytes", NULL } },

    { FROM_NONE, 0, { 568, NG_TP_NONE, USB, "Pull-up", "DSP PU", "", NO_CABLE, NULL } },
    { FROM_NONE, 0, { 569, NG_TP_NONE, USB, "D+", "DSP DP", "", NO_CABLE, NULL } },
    { FROM_NONE, 0, { 575, NG_TP_NONE, USB, "D-", "DSP DN", "", NO_CABLE, NULL } },
};

const NgTestPoint *ng_testpoint(int i) { return &points[i].tp; }

static u64 flash_uses(const NgFlash *f) { return f->reads + f->writes; }

int ng_testpoint_read(const NgMachine *m, int i, u64 *value)
{
    const NgAsic *a = &m->asic;
    const NgMmc *c = &a->mmc;
    const NgAdsp *d = &m->adsp;
    const u64 card_bytes = c->bytes_read + c->bytes_written;
    const int arg = points[i].arg;
    if (points[i].from >= FROM_DSP_FLASH && !m->adsp_real) {
        return 0;
    }
    switch (points[i].from) {
    case FROM_BATTERY:
        *value = a->sense.adc[NG_ADC_VBAT];
        return 1;
    case FROM_ZOCUS:
        *value = (u64)ng_asic_zocus_asks(a);
        return 1;
    case FROM_RUNNING:
        *value = !a->power_off;
        return 1;
    case FROM_GENIO:
        *value = (u64)ng_asic_genio(a, arg);
        return 1;
    case FROM_GPIO:
        *value = (u64)ng_asic_gpio(a, arg);
        return 1;
    case FROM_ROW:
        *value = (u64)ng_asic_key_row(a, arg);
        return 1;
    case FROM_COL:
        *value = (u64)ng_asic_key_column(a, arg);
        return 1;
    case FROM_LINK_OUT:
        *value = a->adsp_sent;
        return 1;
    case FROM_LINK_IN:
        *value = a->adsp_got;
        return 1;
    case FROM_FLASH:
        *value = flash_uses(&m->flash[arg]);
        return 1;
    case FROM_FLASH_ALL:
        *value = flash_uses(&m->flash[0]) + flash_uses(&m->flash[1]) + flash_uses(&m->flash[2]);
        return 1;
    case FROM_LCD:
        *value = a->lcd_words;
        return 1;
    case FROM_SIM_RESET:
        *value = (a->sim_pins & NG_SIM_PIN_RESET) != 0;
        return 1;
    case FROM_SIM_CLOCK:
        *value = a->sim_pins & NG_SIM_PIN_CLOCK ? NG_SIM_CLK_HZ : 0;
        return 1;
    case FROM_SIM_DATA:
        *value = a->sim_bytes;
        return 1;
    case FROM_MMC_CLOCK:
        *value = c->commands + card_bytes;
        return 1;
    case FROM_MMC_COMMAND:
        *value = c->commands;
        return 1;
    case FROM_MMC_DATA:
        *value = card_bytes;
        return 1;
    case FROM_MMC_WRITTEN:
        *value = c->bytes_written;
        return 1;
    case FROM_SLOT_COMMAND:
        *value = c->commands + c->ext_commands;
        return 1;
    case FROM_SLOT_DATA:
        *value = card_bytes + c->ext_bytes;
        return 1;
    case FROM_DSP_FLASH:
        *value = d->flash_reads + d->flash_writes;
        return 1;
    case FROM_DSP_FLASH_READ:
        *value = d->flash_reads;
        return 1;
    case FROM_DSP_FLASH_WRITE:
        *value = d->flash_writes;
        return 1;
    case FROM_CODEC_BIT:
        *value = d->codec_bclks ? d->codec_bclk_hz : 0;
        return 1;
    case FROM_CODEC_FRAME:
        *value = d->codec_bclks ? (d->codec_bclk_hz + d->codec_bclks / 2u) / d->codec_bclks : 0;
        return 1;
    case FROM_CODEC_DATA:
        *value = d->dac_words;
        return 1;
    default:
        return 0;
    }
}

int ng_testpoint_dsp(int i) { return points[i].from >= FROM_DSP_FLASH; }
