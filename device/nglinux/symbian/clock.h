/* The driver "PLD01" of NGCLK.LDD, with which games set the processor's clock
 *
 * They open it as a device and "ask" it for its capabilities: one byte in the
 * buffer says what they want. 0x80 and a code switch to that speed, a code alone
 * goes back to 104 MHz. Interface from the source of ngagesdk/gta3 (ngshell_symbian.cpp).
 * The codes from 10 on are the first phone's, those before the QD's.
 *
 * What a program chose counts, not the setting in the menu: it is kept in a file
 * for the user interface, which sets the clock when it changes programs.
 */
#ifndef CLOCK_H
#define CLOCK_H

/* The driver writes the number to the device at once; 0 if it does not know it */
static int clock_is(const char *file, int mhz)
{
    char text[12];
    int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644), n = snprintf(text, sizeof text, "%d", mhz), ok;

    if (fd < 0) {
        return 0;
    }
    ok = write(fd, text, (size_t)n) == n;
    close(fd);
    return ok;
}

static void clock_driver(u32 *d)
{
    static const u8 speeds[] = { 104, 117, 121, 123, 130, 136, 143, 147, 149, 156, 130, 136, 143, 147, 149, 156 };
    char file[24];
    u8 code;
    int mhz = 104;

    if (length_of(d) < 1) {
        return;
    }
    code = *(u8 *)text_of(d);
    if (code & 0x80 && (code & 0x7f) < sizeof speeds) {
        mhz = speeds[code & 0x7f];
    }
    while (!clock_is("/sys/module/speed/parameters/mhz", mhz) && mhz > 104) {
        mhz--; /* the next one that there is */
    }
    snprintf(file, sizeof file, "/tmp/clock.%d", (int)getpid());
    clock_is(file, mhz);
    say("the program sets the clock to %d MHz\n", mhz);
}

#endif
