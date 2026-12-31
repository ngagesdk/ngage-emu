/* The battery model (src/core/battery.c). */
#include "battery.h"
#include "test.h"

#include <string.h>

#define SECOND 32768u

/* longer than NG_BATTERY_TEXT */
#define TEN_WORDS "charge 50 charge 50 charge 50 charge 50 charge 50 "
#define LONG_TEXT TEN_WORDS TEN_WORDS TEN_WORDS TEN_WORDS

static NgBattery b;
static NgSense s;
static u64 ticks;

static int set(const char *text)
{
    char err[128];
    return ng_battery_set(&b, &s, text, err, (int)sizeof err);
}

static void start(const char *text)
{
    ng_battery_init(&b, ng_model(NG_MODEL_NEM4));
    ng_asic_sense_defaults(&s, ng_model(NG_MODEL_NEM4));
    CHECK_EQ(text, set(text), 1);
}

static u64 deep;
static unsigned sleeps, light;

/* Lets it run, the processor waiting for `idle` of 100 cycles. */
static void run(double seconds, unsigned idle)
{
    u64 end = ticks + (u64)(seconds * SECOND);
    while (ticks < end) {
        ticks += SECOND / 4u;
        deep += SECOND / 4u * sleeps;
        ng_battery_advance(&b, &s, &(NgPowerUse){ ticks, deep, ticks * 100u, ticks * idle, light });
    }
}

static int near_to(double v, double want, double off) { return v > want - off && v < want + off; }

static void texts(void)
{
    static const char *const bad[] = { "", " ", "charge", "charge x", "charge 101", "charge 5.", "charge .5", "charge -1",
                                       "charge 50 load", "load 2001", "load 1.5", "capacity 99", "speed 0", "speed 1001",
                                       "off charge 5", "charge 5 off", "off off", "ohms 4", "charge 1000000000",
                                       "charger", "charger 1", "volts 20.1", "limit 2001", "limit 1.5",
                                       LONG_TEXT };
    size_t i;
    ng_battery_init(&b, ng_model(NG_MODEL_RH29));
    CHECK_EQ("battery: the RH-29's", (int)b.capacity_mah, 1070);
    ng_asic_sense_defaults(&s, ng_model(NG_MODEL_RH29));
    CHECK_EQ("battery: the RH-29's sensor", s.zocus_ref, 1359);
    CHECK_EQ("battery: a load on it", set("charge 50 load 350"), 1);
    CHECK_EQ("battery: its sample", s.zocus_sample, 896); /* (350 / 2200 + 0.5) x 1359 */
    ng_asic_sense_defaults(&s, ng_model(NG_MODEL_NEM4));
    ng_battery_init(&b, ng_model(NG_MODEL_NEM4));
    ng_asic_sense_defaults(&s, ng_model(NG_MODEL_NEM4));
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK_EQ(bad[i], set(bad[i]), 0);
    }
    CHECK_EQ("battery: still off", b.on, 0);
    CHECK_EQ("battery: reading left alone", s.adc[NG_ADC_VBAT], 650);
    CHECK_EQ("battery: spaces", set("  charge 12.5   speed 60 "), 1);
    CHECK_EQ("battery: on", b.on, 1);
    CHECK_EQ("battery: charge", near_to(b.charge, 0.125, 1e-9), 1);
    CHECK_EQ("battery: speed", b.speed, 60);
    CHECK_EQ("battery: capacity as it was", (int)b.capacity_mah, 1020);
    CHECK_EQ("battery: refused whole", set("speed 5 load x"), 0);
    CHECK_EQ("battery: nothing changed", b.speed, 60);
    CHECK_EQ("battery: off", set("off"), 1);
    CHECK_EQ("battery: fixed reading", s.adc[NG_ADC_VBAT], 650);
    CHECK_EQ("battery: fixed current", s.zocus_sample, 795);
}

static void charger(void)
{
    start("charge 50 load 0 charger on");
    CHECK_EQ("charger: there", s.charger, 1);
    CHECK_EQ("charger: the switch is open", b.charging_ma == 0.0, 1);
    CHECK_EQ("charger: 5.7 V", s.adc[NG_ADC_VCHAR], (int)(5700.0 / 15.6396 + 0.5));
    CHECK_EQ("charger: least current", s.adc[NG_ADC_ICHAR], 14);
    s.charge_switch = NG_CHARGE_ON;
    run(900.0, 100);
    CHECK_EQ("charger: 800 mA", near_to(b.charging_ma, 800.0, 1e-6), 1);
    CHECK_EQ("charger: current", s.adc[NG_ADC_ICHAR], (int)(800.0 / 1.41736 + 0.5));
    CHECK_EQ("charger: the sensor's", s.zocus_sample, 196); /* (-800 / 2200 + 0.5) x 1437 */
    CHECK_EQ("charger: 200 mAh more", near_to(b.charge, 0.5 + 200.0 / 1020.0, 1e-3), 1);
    CHECK_EQ("charger: above the open voltage", b.mv > b.open_mv + 100.0, 1);
    s.charge_switch = NG_CHARGE_ON / 4;
    run(0.25, 100);
    CHECK_EQ("charger: a quarter of the time", near_to(b.charging_ma, 200.0, 1e-6), 1);
    CHECK_EQ("charger: weak", set("volts 3.0"), 1);
    CHECK_EQ("charger: gives nothing", b.charging_ma == 0.0, 1);
    CHECK_EQ("charger: out", set("charger off"), 1);
    CHECK_EQ("charger: gone", s.charger, 0);
    CHECK_EQ("charger: no voltage", s.adc[NG_ADC_VCHAR], 1);
    CHECK_EQ("charger: in", set("charger on volts 5.7"), 1);
    CHECK_EQ("charger: model off", set("off"), 1);
    CHECK_EQ("charger: gone with it", s.charger, 0);
    s.charge_switch = 0;
}

void test_battery(void)
{
    /* The voltage without a load, by the equations outside this program. */
    static const struct
    {
        const char *text;
        double mv;
    } open_at[] = { { "charge 100 load 0", 4200.1 }, { "charge 75 load 0", 3959.9 }, { "charge 50 load 0", 3820.3 }, { "charge 25 load 0", 3741.7 }, { "charge 10 load 0", 3685.3 }, { "charge 5 load 0", 3544.8 }, { "charge 2 load 0", 3210.6 }, { "charge 0 load 0", 2654.0 } };
    size_t i;
    texts();
    for (i = 0; i < sizeof open_at / sizeof open_at[0]; i++) {
        start(open_at[i].text);
        CHECK_EQ("battery: open voltage", near_to(b.open_mv, open_at[i].mv, 0.2), 1);
        CHECK_EQ("battery: no load, no drop", near_to(b.mv, b.open_mv, 1e-6), 1);
    }
    /* ENOS's conversion of the reading, 2562 + 2.6278 x raw */
    CHECK_EQ("battery: raw", ng_battery_raw(2562.0 + 2.6278 * 420), 420);
    CHECK_EQ("battery: raw at least 0", ng_battery_raw(0.0), 0);
    CHECK_EQ("battery: raw at most 1023", ng_battery_raw(9000.0), 1023);

    /* A load drops the voltage at once by Nokia's 140 mOhm, then more. */
    ticks = 0;
    start("charge 60 load 350");
    CHECK_EQ("battery: drop at once", near_to(b.open_mv - b.mv, 49.0, 0.1), 1);
    CHECK_EQ("battery: current", s.zocus_sample, 947); /* (350 / 2200 + 0.5) x 1437 */
    run(1200.0, 0);
    CHECK_EQ("battery: drop later", near_to(b.open_mv - b.mv, 77.2, 0.5), 1);
    CHECK_EQ("battery: used", near_to(b.charge, 0.6 - 350.0 / 3.0 / 1020.0, 1e-3), 1);
    CHECK_EQ("battery: reading", s.adc[NG_ADC_VBAT], ng_battery_raw(b.mv));
    CHECK_EQ("battery: load off", set("load 0"), 1);
    run(1800.0, 0);
    CHECK_EQ("battery: recovers", near_to(b.open_mv, b.mv, 0.1), 1);

    /* The estimate: 44 mA waiting, 74 mA busy, 5 in deep sleep, and the light. */
    start("charge 50 load auto");
    ticks = 0;
    run(1.0, 100);
    run(1.0, 100);
    CHECK_EQ("battery: waits", (int)(b.load_ma + 0.5), 44);
    light = 15;
    run(1.0, 100);
    CHECK_EQ("battery: with the light", (int)(b.load_ma + 0.5), 192);
    light = 9;
    run(1.0, 100);
    CHECK_EQ("battery: with less light", (int)(b.load_ma + 0.5), 150);
    light = 0;
    sleeps = 1;
    run(1.0, 100);
    CHECK_EQ("battery: deep sleep", (int)(b.load_ma + 0.5), 5);
    sleeps = 0;
    memset(&b.seen, 0, sizeof b.seen);
    deep = ticks = 0;
    run(1.0, 0);
    CHECK_EQ("battery: busy", (int)(b.load_ma + 0.5), 74);

    /* A restart sets the phone's clocks back; the battery goes on. */
    start("charge 50 load 100");
    ticks = 0;
    run(10.0, 0);
    ticks = 0;
    deep = 0;
    ng_battery_advance(&b, &s, &(NgPowerUse){ 0, 0, 0, 0, 0 });
    run(10.0, 0);
    CHECK_EQ("battery: through a restart", near_to((0.5 - b.charge) * 1020.0 * 36.0, 20.0, 0.1), 1);

    /* 0.2 C from full to 3.0 V, 60 times as fast: about what is on it. */
    start("charge 100 load 204 speed 60");
    ticks = 0;
    while (b.mv > 3000.0 && ticks < (u64)600u * SECOND) {
        run(0.25, 0);
    }
    CHECK_EQ("battery: hours", near_to((double)ticks / SECOND / 60.0, 4.9225, 0.03), 1);
    run(60.0, 0);
    CHECK_EQ("battery: empty", b.charge == 0.0, 1);
    CHECK_EQ("battery: below the UEM's 2.8 V", s.adc[NG_ADC_VBAT] <= 90, 1);
    charger();
}
