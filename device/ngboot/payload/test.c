/* ngboot's test system: shows that nothing of Symbian is needed any more.
 * With the MMU off it checks its own image, tests the SDRAM, draws color
 * bars on the NEM-4's screen, counts timer 3's requests at the interrupt
 * controller and feeds the UEM's watchdog. The strip at the bottom of the
 * screen shows the result; the FBUS port has it in words, and the seconds. */
typedef unsigned int u32;
typedef unsigned short u16;

#define R32(a) (*(volatile u32 *)(a))
#define R16(a) (*(volatile u16 *)(a))

#define ASIC       0x0C000000u
#define INTC       (ASIC + 0x120100u)
#define LCD        (ASIC + 0x121200u)
#define TIMER3     (ASIC + 0x120A60u)
#define GROUPS     (ASIC + 0x150000u)
#define CBUS       (ASIC + 0x150420u)
#define FBUS       (ASIC + 0x150500u)
#define SDRAM      0x0A000000u
#define SDRAM_SIZE 0x01000000u
#define WIDTH      176u
#define HEIGHT     208u
#define HZ         100u
#define BUS_HZ     26000000u /* NEM-4 at 104 MHz */
#define TIMER_IRQ  (1u << 3)
#define KEEP_ON    0x20u /* what Symbian writes to the watchdog, about 36 s */

extern u32 __stack[];

static volatile u32 ticks;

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

static void lcd(u32 config, u32 v)
{
    R32(LCD) = config;
    while (!(R32(LCD + 4u) & 4u)) {
    }
    R32(LCD + 8u) = v;
}

static void window(u32 top, u32 end) /* rows, the end not included */
{
    lcd(0x09200000u, 0x15);
    lcd(0x09240003u, 0x0B100002u);
    lcd(0x09200000u, 0x75);
    lcd(0x09240003u, end << 20 | top);
    lcd(0x09200000u, 0x5C);
}

static void bars(void)
{
    static const u16 color[8] = { 0xFFF, 0xFF0, 0x0FF, 0x0F0, 0xF0F, 0xF00, 0x00F, 0x000 };
    u32 x, y;
    window(0, HEIGHT);
    for (y = 0; y < HEIGHT; y++) {
        for (x = 0; x < WIDTH; x += 2) {
            u32 c = color[(x / 22u) & 7u];
            lcd(0x8924D67Fu, c | c << 16);
        }
    }
}

/* The lowest 32 rows: green if all was well, else red; black from the left,
 * two columns a second. */
static void strip(u32 bad, u32 seconds)
{
    u32 x, y;
    window(HEIGHT - 32u, HEIGHT);
    for (y = 0; y < 32u; y++) {
        for (x = 0; x < WIDTH; x += 2) {
            u32 c = x / 2u < seconds % (WIDTH / 2u) ? 0 : bad ? 0xF00u
                                                              : 0x0F0u;
            lcd(0x89242BFFu, c | c << 16);
        }
    }
}

/* Every word outside this program gets its address, then its inverse. */
static u32 memory_test(void)
{
    u32 from = ((u32)__stack + 0xFFFu) & ~0xFFFu, a, bad = 0;
    for (a = from; a < SDRAM + SDRAM_SIZE; a += 4) {
        R32(a) = a;
    }
    for (a = from; a < SDRAM + SDRAM_SIZE; a += 4) {
        bad += R32(a) != a;
        R32(a) = ~a;
    }
    for (a = from; a < SDRAM + SDRAM_SIZE; a += 4) {
        bad += R32(a) != ~a;
    }
    return bad;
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
    u32 bank, bad = 0, last = 0, words;
    for (bank = 0; bank < 3; bank++) { /* all sources off, IRQ and FIQ */
        R32(INTC + bank * 0x40u + 0xCu) = 0xFFFFFFFFu;
        R32(INTC + 0xC0u + bank * 0x40u + 0xCu) = 0xFFFFFFFFu;
    }
    for (p = image_words; p < image_words_end; p++) {
        bad += *p != (u32)(p - image_words) * 0x9E3779B1u;
    }
    print("\r\nngboot: Symbian is gone, this is the test system.\r\n");
    line("CPU ID           ", read_id());
    line("bad image words  ", bad);
    line("watchdog written ", cbus_write(0x32, KEEP_ON));
    bars();
    words = memory_test();
    line("bad SDRAM words  ", words);
    bad |= words;
    strip(bad, 0);

    R32(TIMER3 + 4u) = 0;
    R32(TIMER3 + 0xCu) = 0;
    R32(TIMER3 + 0x18u) = BUS_HZ / HZ - 1u;
    R32(TIMER3 + 0x10u) = BUS_HZ / HZ - 1u;
    R32(TIMER3 + 4u) = 2;
    R32(INTC + 8u) = TIMER_IRQ;
    for (;;) { /* interrupts are polled at the controller: no vectors in RAM while the MMU is off */
        if (R32(INTC + 0x14u) == 4u) {
            R32(TIMER3 + 8u) = 0;
            ticks++;
        }
        if (ticks - last >= HZ) {
            last = ticks;
            line("seconds          ", ticks / HZ);
            strip(bad, ticks / HZ);
            if (!(ticks / HZ % 3u)) {
                (void)cbus_write(0x32, KEEP_ON);
            }
        }
    }
}
