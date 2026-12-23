/* ngage-emu-gui: what the phone's analogue readings mean. The conversions
 * are ENOS's own, as its energy management server gave them for raw
 * readings on the emulated phone (docs/HARDWARE.md, "UEM ADC channels");
 * a real phone adds its own calibration. */
#ifndef GUI_READINGS_H
#define GUI_READINGS_H

typedef struct GuiReading
{
    const char *name;
    const char *unit; /* NULL: no conversion known */
    int decimals;     /* 1: the value is in tenths of the unit */
    const char *note;
} GuiReading;

/* channel: 0 to NG_ADC_CHANNELS - 1 */
const GuiReading *gui_reading(int channel);
/* A raw reading, 0 to 1023, in the channel's unit. */
int gui_reading_value(int channel, int raw);
/* The raw reading that comes closest to a value. */
int gui_reading_raw(int channel, int value);
/* The value with its unit; "" when no conversion is known. */
const char *gui_reading_text(int channel, int raw, char *out, int cap);

/* The current sensor, in mA. */
int gui_current_ma(int ref, int sample);
int gui_current_sample(int ref, int ma);

#endif
