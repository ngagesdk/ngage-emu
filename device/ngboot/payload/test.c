/* ngboot's test system: shows that nothing of Symbian is needed any more,
 * with the MMU off. It goes in steps, with the step's number large on the
 * screen and the seconds since the start below it, so that the last picture
 * tells what a phone did not survive:
 *   1  the picture only, for five seconds
 *   2  one write to the UEM's watchdog, and five seconds
 *   3  this image is checked, and the rest of the SDRAM tested
 *   4  timer 2's requests are counted at the interrupt controller, for five
 *      seconds
 *   5  it stays on, feeding the watchdog, until 90 seconds have passed
 *   6  it switches the phone off
 * Green is good; red from step 3 on: words in the wrong place or lost, or a
 * timer that does not count. The FBUS port has it in words.
 *
 * The on-chip RAM outlives a restart, so every step also notes itself there,
 * for ngpeek: see note(). */
typedef unsigned int u32;
typedef unsigned short u16;

#define R32(a) (*(volatile u32 *)(a))
#define R16(a) (*(volatile u16 *)(a))

#define ASIC       0x0C000000u
#define INTC       (ASIC + 0x120100u)
#define LCD        (ASIC + 0x121200u)
#define PINS       (ASIC + 0x14F000u) /* pin functions */
#define TIMER2     (ASIC + 0x120A40u) /* not timer 3: a phone restarted after a write to it */
#define TIMER5     (ASIC + 0x120AA0u) /* counts down at 32768 Hz, always */
#define GROUPS     (ASIC + 0x150000u)
#define WATCHDOG   (ASIC + 0x150006u) /* the ASIC's own: about 6.5 s after Symbian's last 0x28 a phone restarted */
#define CBUS       (ASIC + 0x150420u)
#define FBUS       (ASIC + 0x150500u)
#define SDRAM      0x0A000000u
#define SDRAM_SIZE 0x01000000u
#define WIDTH      176u
#define HEIGHT     208u
#define HZ         100u
#define NOTES      (ASIC + 0x4300u) /* what of the on-chip RAM a phone was seen to leave alone when it restarts */
#define NOTES_END  (ASIC + 0x4400u)
#define NOTE_MAGIC 0x4E470000u
#define BUS_HZ     26000000u /* NEM-4 at 104 MHz */
#define TIMER_IRQ  (1u << 2)
#define KEEP_ON    0x20u /* what Symbian writes to the watchdog, about 36 s */

extern u32 __stack[];

static u32 started, bad, step;

static void put(char c)
{
    static u32 held, have;
    if (!have) { /* the port takes two bytes, the first in the high half */
        held = (u32)(unsigned char)c << 8;
        have = 1;
        return;
    }
    while (!(R16(FBUS + 4u) & 0x100u)) {
    }
    R16(FBUS) = (u16)(held | (unsigned char)c);
    have = 0;
}

static void print(const char *s)
{
    while (*s) {
        put(*s++);
    }
}

static void hex(u32 v)
{
    int i;
    for (i = 28; i >= 0; i -= 4) {
        put("0123456789ABCDEF"[(v >> i) & 15u]);
    }
}

static void line(const char *name, u32 v)
{
    print(name);
    hex(v);
    print("\r\n");
}

static u32 cbus_write(u32 reg, u32 v) /* 8 bits; a wider frame to 0x32 switches off */
{
    u32 i;
    for (i = 0; i < 100000u && !(R16(CBUS + 2u) & 0x400u); i++) { /* one of Symbian's may be on its way */
    }
    R16(CBUS) = 7;
    R16(CBUS + 2u) = (u16)reg;
    R16(CBUS + 6u) = (u16)v;
    for (i = 0; i < 100000u; i++) {
        if (R16(CBUS + 2u) & 0x400u) {
            return 1;
        }
    }
    return 0;
}

static void lcd(u32 v)
{
    while (!(R32(LCD + 4u) & 4u)) {
    }
    R32(LCD + 8u) = v;
}

static void lcd_command(u32 command)
{
    u32 i;
    R32(LCD) = 0x49200000u; /* ends what was sent before */
    for (i = 0; i < 10000u && !(R32(LCD) & 0x40000000u); i++) {
    }
    if (i == 10000u) {
        R32(LCD + 4u) = 2;
        R32(LCD + 4u) = 1;
        R32(LCD) = 0x49200000u;
    }
    R32(LCD) = 0x09200000u;
    lcd(command);
}

static void lcd_range(u32 command, u32 range)
{
    lcd_command(command);
    R32(LCD) = 0x09240003u;
    lcd(range);
    lcd(0); /* without it a phone's display takes no picture */
}

static void window(u32 top, u32 end) /* rows, the end not included; then their pixels */
{
    lcd_range(0x15, 0x0B100002u);
    lcd_range(0x75, end << 20 | top);
    lcd_command(0x5C);
    R32(LCD) = 0x89240000u | ((end - top) * WIDTH * 3u / 2u - 1u);
}

static void fill(u32 left, u32 top, u32 end_x, u32 end_y, u32 color)
{
    u32 x, y;
    for (y = top; y < end_y; y++) {
        window(y, y + 1u);
        for (x = 0; x < WIDTH; x += 2) {
            u32 c = x >= left && x < end_x ? color : 0;
            lcd(c | c << 16);
        }
    }
}

/* Two digits of seven lines each, over the whole width. */
static void number(u32 v, u32 top, u32 height, u32 color)
{
    static const unsigned char lines[10] = { 0x77, 0x24, 0x5D, 0x6D, 0x2E, 0x6B, 0x7B, 0x25, 0x7F, 0x6F };
    const u32 thick = height / 8u, wide = height / 2u;
    u32 x, y;
    window(top, top + height);
    for (y = 0; y < height; y++) {
        u32 half = y >= height / 2u, level = y < thick ? 1u : y >= height - thick ? 0x40u
                                                                                  : 0;
        if (y >= (height - thick) / 2u && y < (height + thick) / 2u) {
            level = 8;
        }
        for (x = 0; x < WIDTH; x += 2) {
            u32 right = x >= WIDTH / 2u, at = x - (right ? WIDTH / 2u + 6u : WIDTH / 2u - 6u - wide), on = 0, l, c;
            l = lines[(right ? v : v / 10u) % 10u];
            if (at < wide) {
                on = l & level;
                if (at < thick) {
                    on |= l & (half ? 0x10u : 2u);
                } else if (at >= wide - thick) {
                    on |= l & (half ? 0x20u : 4u);
                }
            }
            c = on ? color : 0;
            lcd(c | c << 16);
        }
    }
}

static u32 seconds(void)
{
    return (started - R32(TIMER5 + 0x10u)) >> 15;
}

/* The same four words over and over, in case the start-up code uses some of the
 * place: a mark with the offset, the step, the ticks of 1/32768 s since the
 * start, and how far the step is. */
static void note(u32 done)
{
    u32 a, t = started - R32(TIMER5 + 0x10u);
    for (a = NOTES; a < NOTES_END; a += 16u) {
        R32(a) = NOTE_MAGIC | (a & 0xFFFFu);
        R32(a + 4u) = step;
        R32(a + 8u) = t;
        R32(a + 12u) = done;
    }
}

static void show(void)
{
    R16(WATCHDOG) = 0x28;
    note(1);
    number(seconds(), 152, 48, 0xFFF);
}

static void next_step(void)
{
    step++;
    note(0);
    fill(0, 0, WIDTH, 16, bad ? 0xF00u : 0x0F0u);
    number(step, 28, 112, bad ? 0xF00u : 0x0F0u);
    show();
    line("step             ", step);
}

static void wait(u32 n)
{
    u32 end = seconds() + n, last = 0;
    while (seconds() < end) {
        note(2);
        if (seconds() != last) {
            last = seconds();
            show();
        }
    }
}

static void every_megabyte(u32 a)
{
    if (!(a & 0xFFFFFu)) {
        show();
        note(a);
    }
}

/* Every word outside this program gets its address, then its inverse. A phone
 * takes 6 s and more for each time through, with the caches off. */
static u32 memory_test(void)
{
    u32 from = ((u32)__stack + 0xFFFu) & ~0xFFFu, a, lost = 0;
    for (a = from; a < SDRAM + SDRAM_SIZE; a += 4) {
        every_megabyte(a);
        R32(a) = a;
    }
    for (a = from; a < SDRAM + SDRAM_SIZE; a += 4) {
        every_megabyte(a);
        lost += R32(a) != a;
        R32(a) = ~a;
    }
    for (a = from; a < SDRAM + SDRAM_SIZE; a += 4) {
        every_megabyte(a);
        lost += R32(a) != ~a;
    }
    return lost;
}

static u32 read_id(void)
{
    u32 v;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 0" : "=r"(v));
    return v;
}

extern const u32 image_words[]; /* the maker's pattern, more than a page of it */
extern const u32 image_words_end[];

void main(void);
void main(void)
{
    const u32 *p;
    u32 bank, words = 0, ticks = 0, last, end;
    for (bank = 0; bank < 3; bank++) { /* all sources off, IRQ and FIQ */
        R32(INTC + bank * 0x40u + 0xCu) = 0xFFFFFFFFu;
        R32(INTC + 0xC0u + bank * 0x40u + 0xCu) = 0xFFFFFFFFu;
    }
    started = R32(TIMER5 + 0x10u);
    R16(PINS + 0x08u) |= 0x0002u; /* the display's lines, which Symbian connects only while it draws */
    R16(PINS + 0x10u) |= 0x0050u;
    R16(PINS + 0x18u) |= 0x2000u;
    fill(0, 0, WIDTH, HEIGHT, 0);
    print("\r\nngboot: Symbian is gone, this is the test system.\r\n");
    line("CPU ID           ", read_id());
    next_step();
    wait(5);

    next_step();
    line("watchdog written ", cbus_write(0x32, KEEP_ON));
    wait(5);

    next_step();
    for (p = image_words; p < image_words_end; p++) {
        words += *p != (u32)(p - image_words) * 0x9E3779B1u;
    }
    line("bad image words  ", words);
    bad = words;
    words = memory_test();
    line("bad SDRAM words  ", words);
    bad |= words;

    next_step();
    (void)cbus_write(0x32, KEEP_ON);
    R32(TIMER2 + 4u) = 0;
    R32(TIMER2 + 0xCu) = 0;
    R32(TIMER2 + 0x18u) = BUS_HZ / HZ - 1u;
    R32(TIMER2 + 0x10u) = BUS_HZ / HZ - 1u;
    R32(TIMER2 + 4u) = 2;
    R32(INTC + 8u) = TIMER_IRQ;
    for (end = seconds() + 5u; seconds() < end;) { /* polled at the controller: no vectors in RAM while the MMU is off */
        if (R32(INTC + 0x14u) == 3u) {
            R32(TIMER2 + 8u) = 0;
            ticks++;
        }
    }
    R32(TIMER2 + 4u) = 0;
    R32(INTC + 0xCu) = TIMER_IRQ;
    line("timer 2's ticks  ", ticks);
    bad |= ticks < 4u * HZ || ticks > 6u * HZ;

    next_step();
    for (last = 0; seconds() < 90u;) {
        if (seconds() != last) {
            last = seconds();
            show();
            if (!(last % 3u)) {
                (void)cbus_write(0x32, KEEP_ON);
            }
        }
    }

    next_step();
    (void)cbus_write(0x32, 0);
    for (;;) {
    }
}
