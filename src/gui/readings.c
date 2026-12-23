#include "readings.h"
#include "asic.h"

#include <SDL3/SDL.h>

static const GuiReading readings[NG_ADC_CHANNELS] = {
    { "Channel 0", NULL, 0, "The phone's firmware does not read it." },
    { "Battery temperature", "K", 0, "The thermistor in the battery (likely; not confirmed on a phone)." },
    { "Channel 2", NULL, 0, "The firmware's logical channel 9. What it measures is not known." },
    { "Radio temperature", "K", 0, "Read by the radio code: the oscillator's or the power amplifier's (likely)." },
    { "Channel 4", "mV", 0, "The firmware's logical channel 8. What it measures is not known." },
    { "Accessory", "mV", 0, "Read by the accessory code." },
    { "Battery type (BSI)", "kOhm", 1, "The resistor in the battery that names its type. A raw reading of 5 to 93 when the phone starts, as on a service jig, puts it in local mode, without a user interface." },
    { "Channel 7", "mV", 0, "The firmware's logical channel 11. What it measures is not known." },
    { "Channel 8", "mV", 0, "The firmware's logical channel 12. What it measures is not known." },
    { "Charger voltage", "mV", 0, "This alone does not start charging: plug the charger in with the battery model." },
    { "Charger current", "mA", 0, "This alone does not start charging: plug the charger in with the battery model." },
    { "Channel 11", NULL, 0, "The kernel reads it at start-up. What it measures is not known." },
    { "Battery voltage", "mV", 0, "What the firmware's battery check goes by." },
    { "Backup battery", "mV", 0, "The cell that keeps the clock (likely; not confirmed on a phone)." },
};

/* The temperature channels at 39 points (raw, K), straight lines between
 * them. */
static const short kelvin[][2] = {
    { 1, 551 }, { 2, 503 }, { 4, 463 }, { 8, 428 }, { 16, 398 }, { 32, 372 }, { 64, 348 }, { 96, 335 }, { 128, 326 }, { 160, 320 }, { 192, 314 }, { 224, 309 }, { 256, 305 }, { 288, 302 }, { 320, 298 }, { 352, 295 }, { 384, 292 }, { 416, 289 }, { 448, 287 }, { 480, 284 }, { 512, 282 }, { 544, 279 }, { 576, 277 }, { 608, 274 }, { 640, 272 }, { 672, 269 }, { 704, 267 }, { 736, 264 }, { 768, 261 }, { 800, 258 }, { 832, 255 }, { 864, 252 }, { 896, 247 }, { 928, 243 }, { 960, 236 }, { 992, 226 }, { 1008, 217 }, { 1020, 199 }, { 1023, 0 }
};

static int to_kelvin(int raw)
{
    size_t i;
    if (raw < kelvin[0][0]) {
        return 0;
    }
    for (i = 1; i < SDL_arraysize(kelvin); i++) {
        int x0 = kelvin[i - 1][0], y0 = kelvin[i - 1][1], x1 = kelvin[i][0], y1 = kelvin[i][1];
        if (raw <= x1) {
            return y0 + (y1 - y0) * (raw - x0) / (x1 - x0);
        }
    }
    return 0;
}

const GuiReading *gui_reading(int channel) { return &readings[channel]; }

int gui_reading_value(int channel, int raw)
{
    switch (channel) {
    case 1:
    case 3:
        return to_kelvin(raw);
    case 4:
    case 5:
    case 7:
    case 8:
    case 13:
        return (int)(1.31958 * raw);
    case NG_ADC_BSI: /* against the 100 kOhm pull-up */
        return raw < 1008 ? 1000 * raw / (1023 - raw) : 32767;
    case 9:
        return (int)(15.6396 * raw);
    case 10:
        return (int)(1.41736 * raw);
    case NG_ADC_VBAT:
        return (int)(2562.0 + 2.6278 * raw);
    default:
        return raw;
    }
}

int gui_reading_raw(int channel, int value)
{
    int raw, best = 0, off = -1;
    for (raw = 0; raw <= (int)NG_ADC_MAX; raw++) {
        int d = SDL_abs(gui_reading_value(channel, raw) - value);
        if (off < 0 || d < off) {
            off = d;
            best = raw;
        }
    }
    return best;
}

const char *gui_reading_text(int channel, int raw, char *out, int cap)
{
    const GuiReading *r = &readings[channel];
    int v = gui_reading_value(channel, raw);
    out[0] = 0;
    if (r->unit && r->decimals) {
        SDL_snprintf(out, (size_t)cap, "%d.%d %s", v / 10, v % 10, r->unit);
    } else if (r->unit && r->unit[0] == 'K') {
        SDL_snprintf(out, (size_t)cap, "%d K (%d C)", v, v - 273);
    } else if (r->unit) {
        SDL_snprintf(out, (size_t)cap, "%d %s", v, r->unit);
    }
    return out;
}

/* ENOS: (sample / reference - 0.5) x 2200 mA */
int gui_current_ma(int ref, int sample)
{
    return ref > 0 ? (int)SDL_lround(((double)sample / ref - 0.5) * 2200.0) : 0;
}

int gui_current_sample(int ref, int ma) { return (int)SDL_lround((ma / 2200.0 + 0.5) * ref); }
