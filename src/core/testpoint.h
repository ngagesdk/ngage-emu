/* ngage-emu: the test points of the service manual's troubleshooting guide
 * (chapter 6, "Table 1", pages 6-9 to 6-11) on the emulated phone.
 *
 * [DOC] The numbers, names and what to expect come from the guide, the wiring
 * from the schematics (chapter 8) where the two differ (docs/HARDWARE.md,
 * "Test points"). The emulator knows logic levels, clocks and what went over
 * a bus. It has no voltages: those in the texts are the supplies' nominal
 * ones, never measured. */
#ifndef NG_TESTPOINT_H
#define NG_TESTPOINT_H

#include "machine.h"

typedef enum
{
    NG_TP_NONE,  /* the emulator knows nothing about it */
    NG_TP_LEVEL, /* 0 low, 1 high */
    NG_TP_ADC,   /* the UEM's raw reading of the battery's voltage */
    NG_TP_HZ,    /* a clock's rate, 0: it stands still */
    NG_TP_BUS    /* how much went over it since the phone's last start */
} NgTpKind;

typedef struct NgTestPoint
{
    u16 j; /* J128 and so on */
    NgTpKind kind;
    const char *group;
    const char *signal;
    const char *wiring; /* the parts and pins */
    const char *expect;
    /* LEVEL: what high and low mean, NULL for just that. BUS: what is
     * counted. NONE: why there is nothing. */
    const char *high, *low;
} NgTestPoint;

#define NG_TESTPOINTS 67

/* i: 0 to NG_TESTPOINTS - 1; those of a group follow one another. */
const NgTestPoint *ng_testpoint(int i);
/* Its state now, as its kind says; 0 when there is none, now or ever. */
int ng_testpoint_read(const NgMachine *m, int i, u64 *value);
/* Has it a state only when the audio DSP runs its own firmware? */
int ng_testpoint_dsp(int i);

#endif
