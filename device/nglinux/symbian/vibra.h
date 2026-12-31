/* The driver for the vibration motor, vbrdrv.dll. An N-Gage QD has it in its ROM,
 * and the library that games bring along, VIBRACTRL.DLL, loads it there. On an
 * N-Gage the library asks for the phone's model and does nothing, although the
 * phone has a motor. Here this driver serves on both.
 *
 * Not part of "kernel" but for vibrate(): the library calls these functions. It
 * uses three of them: on, off and whether it is on. It counts the time itself and
 * ends each vibration after 15 s. */

#include "strength.h"

#define VIBRA_MOTOR   "/sys/module/uem/parameters/vibrate"
#define VIBRA_LONGEST 16000 /* ms, if nobody ends it */

static int vibra_strength = 100; /* per cent, as ENOS has it at first */

/* In "kernel" */
static void vibrate(int on)
{
    static int told, most = -1;
    char text[24];
    int fd, n, strength;

    if (most < 0) { /* what the owner wants */
        n = setting("vibration\t", VIBRATION_USUAL);
        most = vibration_strength[n >= 0 && n <= VIBRATION_MOST ? n : VIBRATION_USUAL];
    }
    strength = on ? (vibra_strength * most + 50) / 100 : 0;
    if (strength && strength < VIBRATION_LEAST) {
        strength = VIBRATION_LEAST;
    }
    n = snprintf(text, sizeof text, "%d %d\n", strength ? VIBRA_LONGEST : 0, strength);
    if (on && !told++) {
        say("the motor runs, at %d of 15\n", strength);
    }
    fd = open(VIBRA_MOTOR, O_WRONLY);
    if (fd >= 0) {
        write(fd, text, (size_t)n);
        close(fd);
    }
    vibra_on = on;
}

static u32 vibra_switch(void *driver, u32 on)
{
    (void)driver;
    ask_kernel(VIBRATE, on, 0, 0);
    return 0;
}
static u32 vibra_start(void *driver) { return vibra_switch(driver, 1); }
static u32 vibra_stop(void *driver) { return vibra_switch(driver, 0); }
static u32 vibra_is_on(void *driver)
{
    (void)driver;
    return (u32)vibra_on;
}
static u32 vibra_set_strength(void *driver, u32 strength)
{
    (void)driver;
    vibra_strength = strength > 100 ? 100 : (int)strength;
    return 0;
}
static u32 vibra_nothing(void *driver)
{
    (void)driver;
    return 0;
}
static void *vibra_new(void)
{
    static const void *const table[] = { 0, 0, (const void *)vibra_stop }; /* its destructor */
    static const void *const *driver = table;
    return &driver;
}

/* Its header, as that of a library in the ROM */
static u32 vibra_driver(void)
{
    static const void *const functions[] = {
        (const void *)vibra_nothing, (const void *)vibra_nothing, (const void *)vibra_is_on,
        (const void *)vibra_new, (const void *)vibra_nothing, (const void *)vibra_set_strength,
        (const void *)vibra_start, (const void *)vibra_stop, (const void *)vibra_nothing
    };
    static u32 header[ROM_WORDS] = { UID_LIBRARY };

    header[ROM_EXPORTS] = sizeof functions / sizeof functions[0];
    header[ROM_EXPORT_LIST] = (u32)functions;
    return (u32)header;
}

static int is_vibra_driver(const u16 *file, int length)
{
    static const char name[] = "vbrdrv.dll";
    int i, n = (int)sizeof name - 1;

    for (i = 0; length >= n && i < n && (file[length - n + i] | 0x20) == (u8)(name[i] | 0x20); i++) {
    }
    return i == n;
}
