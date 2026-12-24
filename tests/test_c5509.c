/* The audio DSP's peripherals (C5509 I/O space): register reset values,
 * the PLL's lock, the timers, the watchdog, the I2C master, the DMA
 * controller, the McBSPs, the MMC/SD controllers and the strict refusals. */
#include "c5509.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

/* Data space for the DMA: words 0-1FFFFh. */
static u16 mem[0x20000];

static int mem_read(void *ctx, u32 w, u16 *v)
{
    (void)ctx;
    if (w >= 0x20000) {
        return 0;
    }
    *v = mem[w];
    return 1;
}

static int mem_write(void *ctx, u32 w, u16 v)
{
    (void)ctx;
    if (w >= 0x20000) {
        return 0;
    }
    mem[w] = v;
    return 1;
}

static void dma_reset(NgC5509 *p)
{
    c5509_reset(p);
    p->mem_read = mem_read;
    p->mem_write = mem_write;
    memset(mem, 0, sizeof mem);
}

/* Writes a channel's registers: CSDP, CICR, start addresses (bytes), CEN,
 * CFN, then CCR. */
static int dma_setup(NgC5509 *p, int ch, u16 csdp, u16 cicr, u32 src, u32 dst, u16 cen, u16 cfn,
                     u16 ccr, u64 now, char *why)
{
    u16 b = (u16)(0x0C00 + 0x20 * ch);
    c5509_write(p, b, csdp, now, why, 160);
    c5509_write(p, (u16)(b + 2), cicr, now, why, 160);
    c5509_write(p, (u16)(b + 4), (u16)src, now, why, 160);
    c5509_write(p, (u16)(b + 5), (u16)(src >> 16), now, why, 160);
    c5509_write(p, (u16)(b + 6), (u16)dst, now, why, 160);
    c5509_write(p, (u16)(b + 7), (u16)(dst >> 16), now, why, 160);
    c5509_write(p, (u16)(b + 8), cen, now, why, 160);
    c5509_write(p, (u16)(b + 9), cfn, now, why, 160);
    return c5509_write(p, (u16)(b + 1), ccr, now, why, 160);
}

static void test_dma(NgC5509 *p, char *why)
{
    u16 v = 0;
    int k;

    /* unsynchronized, SARAM to SARAM, 16-bit, both post-increment: two
     * frames of three elements, one every 2 cycles; channel 1 */
    dma_reset(p);
    for (k = 0; k < 6; k++) {
        mem[0x10000 + k] = (u16)(0x1110 * (k + 1));
    }
    CHECK_EQ("unsynchronized channel starts",
             dma_setup(p, 1, 0x0001, 0x0028, 0x20000, 0x20100, 3, 2, 0x5080, 100, why), C5509_OK);
    CHECK_EQ("first element in 2", c5509_sync(p, 100), 2);
    c5509_sync(p, 111);
    CHECK_EQ("five elements by cycle 111", mem[0x10084] == 0x5550 && mem[0x10085] == 0, 1);
    c5509_read(p, 0x0C2D, 111, &v, why, 160);
    CHECK_EQ("DMA_CDAC follows", v, 0x010A);
    CHECK_EQ("no interrupt but FRAME yet", c5509_take_irqs(p), 1u << 9);
    c5509_sync(p, 112);
    CHECK_EQ("sixth element", mem[0x10085], 0x6660);
    CHECK_EQ("block: DMAC1 is vector 9", c5509_take_irqs(p), 1u << 9);
    c5509_read(p, 0x0C21, 112, &v, why, 160);
    CHECK_EQ("EN cleared after the block", v, 0x5000);
    c5509_read(p, 0x0C23, 112, &v, why, 160);
    CHECK_EQ("DMA_CSR: BLOCK and FRAME", v, 0x0028);
    c5509_read(p, 0x0C23, 112, &v, why, 160);
    CHECK_EQ("a read clears DMA_CSR", v, 0);
    CHECK_EQ("nothing left to do", c5509_sync(p, 113) == ~(u64)0, 1);

    /* McBSP1 transmitter fed by channel 2 on XEVT1: 32-bit elements from
     * DARAM to DXR2_1/DXR1_1 (byte 5804h); the clock comes from the pin */
    dma_reset(p);
    mem[0x0800] = 0x0002;
    mem[0x0801] = 0x2222;
    mem[0x0802] = 0x0003;
    mem[0x0803] = 0x3333;
    c5509_write(p, 0x2C12, 0x4905, 0, why, 160); /* PCR1: CLKX from the pin */
    c5509_write(p, 0x2C0A, 0x2000, 0, why, 160); /* SRGR2: FSGM 0 */
    c5509_write(p, 0x2C09, 0x00A0, 0, why, 160); /* XCR1: 32-bit words */
    CHECK_EQ("channel waits for XEVT1",
             dma_setup(p, 2, 0x0606, 0x0008, 0x1000, 0x5804, 4, 1, 0x1086, 200, why), C5509_OK);
    CHECK_EQ("nothing to do before the event", c5509_sync(p, 205) == ~(u64)0, 1);
    CHECK_EQ("transmitter out of reset", c5509_write(p, 0x2C04, 0x0001, 210, why, 160), C5509_OK);
    c5509_read(p, 0x2C04, 210, &v, why, 160);
    CHECK_EQ("ready and empty", v, 0x0003);
    CHECK_EQ("XEVT1: element in 2", c5509_sync(p, 210), 2);
    CHECK_EQ("XINT1 is vector 7", c5509_take_irqs(p), 1u << 7);
    c5509_sync(p, 220);
    c5509_read(p, 0x2C03, 220, &v, why, 160);
    CHECK_EQ("second word waits in DXR1", v, 0x3333);
    c5509_read(p, 0x2C02, 220, &v, why, 160);
    CHECK_EQ("DXR2 first", v, 0x0003);
    c5509_read(p, 0x2C04, 220, &v, why, 160);
    CHECK_EQ("not ready, shift register full", v, 0x0005);
    c5509_read(p, 0x0C4C, 220, &v, why, 160);
    CHECK_EQ("DMA_CSAC after two elements", v, 0x1008);
    CHECK_EQ("waits for the transmit clock", c5509_sync(p, 221) == ~(u64)0, 1);
    CHECK_EQ("sample rate generator", c5509_write(p, 0x2C04, 0x00C1, 230, why, 160), C5509_OK);

    /* a clock on CLKX1: 34 cycles a clock, 32 bits a word */
    p->clkx_hz[1] = 1764706; /* 60 MHz / 34 */
    c5509_write(p, 0x1C00, 0x0290, 230, why, 160);
    c5509_sync(p, 2000); /* the PLL locks: 60 MHz */
    {
        int port = -1;
        u32 w = 0;
        c5509_sync(p, 2001);
        CHECK_EQ("the first word goes out after 32 clocks", c5509_sync(p, 2001), 32 * 34 - 1);
        c5509_sync(p, 2001 + 32 * 34);
        CHECK_EQ("shifted out", c5509_mcbsp_take(p, &port, &w, NULL), 1);
        CHECK_EQ("from McBSP1", port, 1);
        CHECK_EQ("the first word", w, 0x00022222u);
        c5509_sync(p, 2100 + 32 * 34 * 3);
        c5509_mcbsp_take(p, &port, &w, NULL);
        CHECK_EQ("the second, by DMA", w, 0x00033333u);
    }

    /* the receiver: words on DR to DRR1, REVT1 for channel 0 */
    dma_reset(p);
    c5509_write(p, 0x2C12, 0x4905, 0, why, 160);
    c5509_write(p, 0x2C0B, 0x001C, 0, why, 160); /* CLKGDV 28 */
    c5509_write(p, 0x2C0A, 0x2000, 0, why, 160); /* CLKSM */
    c5509_write(p, 0x2C04, 0x00C0, 0, why, 160); /* generators */
    CHECK_EQ("no receive clock in reset", c5509_mcbsp_rclk(p, 1), 0);
    c5509_write(p, 0x2C05, 0x0001, 0, why, 160);
    CHECK_EQ("receive clock from the generator", c5509_mcbsp_rclk(p, 1), 29);
    dma_setup(p, 0, 0x000D, 0x0020, 0x5802, 0x20000, 2, 1, 0x4085, 0, why);
    c5509_mcbsp_receive(p, 1, 100, 0xFFFF);
    c5509_mcbsp_receive(p, 1, 200, 0x0000);
    CHECK_EQ("next: the first word", c5509_sync(p, 10), 90);
    c5509_sync(p, 300);
    CHECK_EQ("words to RAM by DMA", mem[0x10000] == 0xFFFF && mem[0x10001] == 0, 1);
    CHECK_EQ("RINT1 and the block interrupt", c5509_take_irqs(p), (1u << 6) | (1u << 18));

    /* a dropped event: channel 3 on timer 0, which fires every cycle */
    dma_reset(p);
    mem[0x10000] = 0xBEEF;
    dma_setup(p, 3, 0x0001, 0x0002, 0x20000, 0x20200, 4, 1, 0x008D, 300, why);
    c5509_write(p, 0x1001, 0, 300, why, 160);
    c5509_write(p, 0x1002, 0x0430, 300, why, 160);
    c5509_write(p, 0x1002, 0x0020, 300, why, 160);
    c5509_sync(p, 301);
    c5509_sync(p, 302);
    c5509_sync(p, 303);
    CHECK_EQ("the element before the drop", mem[0x10100], 0xBEEF);
    c5509_read(p, 0x0C61, 303, &v, why, 160);
    CHECK_EQ("drop stops the channel", v & 0x80, 0);
    c5509_read(p, 0x0C63, 303, &v, why, 160);
    CHECK_EQ("DMA_CSR: DROP", v & 0x02, 0x02);
    CHECK_EQ("DMAC3 is vector 21", (c5509_take_irqs(p) >> 21) & 1, 1);

    /* refused: 8-bit elements */
    dma_reset(p);
    CHECK_EQ("8-bit elements refused",
             dma_setup(p, 0, 0x0000, 0, 0x20000, 0x20100, 1, 1, 0x0080, 0, why), C5509_UNMODELLED);
}

static void test_watchdog(NgC5509 *p, char *why)
{
    u16 v = 0;

    /* direct mode: TDDR = 2, one count every 3 cycles; WDOUT to WDTINT */
    c5509_reset(p);
    c5509_write(p, 0x4001, 4, 0, why, 160);      /* WDPRD */
    c5509_write(p, 0x4002, 0x0002, 0, why, 160); /* WDTCR */
    CHECK_EQ("first key", c5509_write(p, 0x4003, 0x05C6, 100, why, 160), C5509_OK);
    CHECK_EQ("second key with WDEN", c5509_write(p, 0x4003, 0x4A7E, 100, why, 160), C5509_OK);
    CHECK_EQ("time-out due in 4 counts", c5509_sync(p, 100), 12);
    c5509_read(p, 0x4000, 105, &v, why, 160);
    CHECK_EQ("WDTIM counts down", v, 3);
    c5509_write(p, 0x4001, 9, 105, why, 160);
    c5509_read(p, 0x4001, 105, &v, why, 160);
    CHECK_EQ("WDPRD write protected", v, 4);
    c5509_write(p, 0x4003, 0x05C6, 110, why, 160);
    c5509_write(p, 0x4003, 0x0A7E, 110, why, 160);
    CHECK_EQ("serviced: reloaded", c5509_sync(p, 110), 12);
    CHECK_EQ("no WDTINT yet", c5509_take_irqs(p), 0);
    c5509_sync(p, 122);
    CHECK_EQ("time-out: WDTINT is vector 11", c5509_take_irqs(p), 1u << 11);
    c5509_read(p, 0x4003, 122, &v, why, 160);
    CHECK_EQ("WDFLAG set, WDEN clear", v & 0xC000, 0x8000);

    /* a wrong key times it out at once */
    c5509_reset(p);
    c5509_write(p, 0x4001, 100, 0, why, 160);
    c5509_write(p, 0x4003, 0x05C6, 0, why, 160);
    c5509_write(p, 0x4003, 0x4A7E, 0, why, 160);
    c5509_write(p, 0x4003, 0x0123, 10, why, 160);
    CHECK_EQ("wrong key: WDTINT", c5509_take_irqs(p), 1u << 11);

    /* a time-out to reset is refused */
    c5509_reset(p);
    c5509_write(p, 0x4001, 100, 0, why, 160);
    c5509_write(p, 0x4002, 0x2002, 0, why, 160);
    c5509_write(p, 0x4003, 0x05C6, 0, why, 160);
    c5509_write(p, 0x4003, 0x4A7E, 0, why, 160);
    CHECK_EQ("time-out to reset refused", c5509_write(p, 0x4003, 0x0123, 10, why, 160),
             C5509_UNMODELLED);
}

/* The I2C device: acknowledges address 1Ah and logs what it gets. */
static int i2c_log[8], i2c_n;

static int i2c_dev(void *ctx, u16 sar, int byte)
{
    (void)ctx;
    if (sar != 0x1A) {
        return 0;
    }
    if (i2c_n < 8) {
        i2c_log[i2c_n++] = byte;
    }
    return 1;
}

static void test_i2c(NgC5509 *p, char *why)
{
    u16 v = 0;

    /* two bytes to 1Ah as the firmware sends a codec register: bits of
     * 10 + 7 + 10 + 7 = 34 cycles */
    c5509_reset(p);
    p->i2c_byte = i2c_dev;
    i2c_n = 0;
    c5509_write(p, 0x3C09, 0x0020, 0, why, 160); /* IRS */
    c5509_write(p, 0x3C03, 10, 0, why, 160);     /* I2CCLKL */
    c5509_write(p, 0x3C04, 10, 0, why, 160);     /* I2CCLKH */
    c5509_write(p, 0x3C07, 0x1A, 0, why, 160);   /* I2CSAR */
    c5509_write(p, 0x3C05, 2, 0, why, 160);      /* I2CCNT */
    CHECK_EQ("START as master transmitter", c5509_write(p, 0x3C09, 0x6620, 1000, why, 160), C5509_OK);
    c5509_read(p, 0x3C09, 1000, &v, why, 160);
    CHECK_EQ("STT reads 0", v, 0x4620);
    c5509_read(p, 0x3C02, 1000, &v, why, 160);
    CHECK_EQ("bus busy", (v >> 12) & 1, 1);
    c5509_write(p, 0x3C08, 0x04, 1000, why, 160);
    CHECK_EQ("START and address: 10 bits", c5509_sync(p, 1000), 340);
    c5509_sync(p, 1340);
    CHECK_EQ("address acknowledged", i2c_n == 1 && i2c_log[0] == -1, 1);
    c5509_read(p, 0x3C02, 1340, &v, why, 160);
    CHECK_EQ("XRDY: first byte in the shift register", (v >> 4) & 1, 1);
    c5509_write(p, 0x3C08, 0x80, 1340, why, 160);
    CHECK_EQ("a byte: 9 bits", c5509_sync(p, 1340), 306);
    c5509_sync(p, 1952);
    CHECK_EQ("both bytes", i2c_n == 3 && i2c_log[1] == 0x04 && i2c_log[2] == 0x80, 1);
    c5509_read(p, 0x3C02, 1952, &v, why, 160);
    CHECK_EQ("count done: ARDY, bus held", v & 0x1004, 0x1004);
    c5509_write(p, 0x3C09, 0x4E20, 1952, why, 160); /* STP */
    c5509_sync(p, 1986);
    c5509_read(p, 0x3C09, 1986, &v, why, 160);
    CHECK_EQ("STOP: STP and MST clear", v, 0x4220);
    c5509_read(p, 0x3C02, 1986, &v, why, 160);
    CHECK_EQ("bus free", (v >> 12) & 1, 0);

    /* no device at 22h: NACK, with its interrupt */
    c5509_write(p, 0x3C07, 0x22, 2000, why, 160);
    c5509_write(p, 0x3C01, 0x0002, 2000, why, 160); /* I2CIER: NACK */
    c5509_write(p, 0x3C09, 0x6620, 2000, why, 160);
    c5509_sync(p, 2340);
    CHECK_EQ("NACK: IIC is vector 23", c5509_take_irqs(p), 1u << 23);
    c5509_read(p, 0x3C0A, 2340, &v, why, 160);
    CHECK_EQ("I2CISRC: NACK", v & 7, 2);
    c5509_read(p, 0x3C02, 2340, &v, why, 160);
    CHECK_EQ("reading I2CISRC clears NACK", (v >> 1) & 1, 0);
    c5509_write(p, 0x3C09, 0x4E20, 2340, why, 160);
    c5509_sync(p, 2374);

    CHECK_EQ("receiver refused", c5509_write(p, 0x3C09, 0x2420, 2400, why, 160), C5509_UNMODELLED);
    p->i2c_byte = 0;
}

/* McBSP0 on frame syncs from the codec, as the audio DSP's firmware
 * sets it up: CLKX/FSX from outside (PCR 0003h), frames of two 16-bit
 * words (XCR1/RCR1 0140h), no data delay; a 12 MHz bit clock (5 cycles
 * at 60 MHz) and 272 bit clocks a frame, from cycle 3000. */
static void test_frames(NgC5509 *p, char *why)
{
    u16 v = 0;
    int port = -1, slot = -1;
    u32 w = 0;
    c5509_reset(p);
    c5509_write(p, 0x1C00, 0x0290, 0, why, 160);
    c5509_sync(p, 2000); /* the PLL locks: 60 MHz */
    c5509_write(p, 0x2812, 0x0003, 2000, why, 160);
    c5509_write(p, 0x2809, 0x0140, 2000, why, 160);
    c5509_write(p, 0x2808, 0x0040, 2000, why, 160);
    c5509_write(p, 0x2807, 0x0140, 2000, why, 160);
    c5509_write(p, 0x2806, 0x0040, 2000, why, 160);
    c5509_mcbsp_frames(p, 0, 12000000u, 272, 3000);
    c5509_write(p, 0x2804, 0x0001, 3000, why, 160);
    c5509_write(p, 0x2803, 0x1111, 3000, why, 160);
    c5509_write(p, 0x2803, 0x2222, 3001, why, 160);
    CHECK_EQ("the first word: slot 0, 16 bit clocks", c5509_sync(p, 3001), 79);
    c5509_sync(p, 3080);
    CHECK_EQ("sent", c5509_mcbsp_take(p, &port, &w, &slot), 1);
    CHECK_EQ("McBSP0", port, 0);
    CHECK_EQ("the first word", w, 0x1111);
    CHECK_EQ("the left slot", slot, 0);
    CHECK_EQ("the second follows in slot 1", c5509_sync(p, 3080), 80);
    c5509_write(p, 0x2803, 0x3333, 3100, why, 160);
    c5509_sync(p, 3160);
    c5509_mcbsp_take(p, &port, &w, &slot);
    CHECK_EQ("the second word", w, 0x2222);
    CHECK_EQ("the right slot", slot, 1);
    CHECK_EQ("the third waits for the next frame", c5509_sync(p, 3160), 4440 - 3160);
    c5509_sync(p, 4440);
    c5509_mcbsp_take(p, &port, &w, &slot);
    CHECK_EQ("the third word", w, 0x3333);
    CHECK_EQ("the next frame's left slot", slot, 0);
    c5509_take_irqs(p);

    /* the receiver: a word at the end of each slot, from the first slot
     * after it is out of reset (frame 2 starts at bit clock 544) */
    c5509_write(p, 0x2805, 0x0001, 5000, why, 160);
    CHECK_EQ("the first word received", c5509_sync(p, 5000), 800);
    c5509_sync(p, 5800);
    c5509_read(p, 0x2805, 5800, &v, why, 160);
    CHECK_EQ("RRDY", v & 2, 2);
    CHECK_EQ("RINT0 is vector 5", c5509_take_irqs(p) & (1u << 5), 1u << 5);
    CHECK_EQ("the next one 16 bit clocks on", c5509_sync(p, 5800), 80);
}

/* A card on MMC/SD2: answers CMD1 (R3) and CMD17 (R1) and then sends
 * the bytes of card_bytes. */
static const u8 card_bytes[4] = { 0x12, 0x34, 0x56, 0x78 };
static int card_i;

static int card_cmd(void *ctx, int n, unsigned idx, u32 arg, u8 resp[17])
{
    static const u8 r3[6] = { 0x3F, 0x80, 0xFF, 0x80, 0x00, 0xFF };
    static const u8 r1[6] = { 0x11, 0x00, 0x00, 0x09, 0x00, 0x01 };
    (void)ctx;
    (void)arg;
    if (n != 1 || (idx != 1 && idx != 17)) {
        return 0;
    }
    memcpy(resp, idx == 1 ? r3 : r1, 6);
    card_i = 0;
    return 6;
}

static int card_data(void *ctx, int n, u8 *buf, int len)
{
    int i;
    (void)ctx;
    (void)n;
    for (i = 0; i < len && card_i < 4; i++) {
        buf[i] = card_bytes[card_i++];
    }
    return i;
}

static void test_mmc_ctl(NgC5509 *p, char *why)
{
    u16 v = 0;
    u64 t;

    /* MMC/SD2, a CLK bit every 2 cycles (FDIV 0, CDIV 0) */
    c5509_reset(p);
    p->mmc_cmd = card_cmd;
    p->mmc_data = card_data;
    c5509_write(p, 0x6C00, 0x0013, 0, why, 160); /* EBSR: serial port 2 to MMC */
    c5509_write(p, 0x4C00, 0x0000, 0, why, 160); /* MMCFCLK */
    c5509_write(p, 0x4C02, 0x0100, 0, why, 160); /* MMCCLK: CLKEN */
    c5509_write(p, 0x4C06, 0x0010, 0, why, 160); /* MMCTOR: 16 clocks */
    c5509_read(p, 0x4C03, 0, &v, why, 160);
    CHECK_EQ("MMCST0 after reset: DXRDY", v, 0x0200);

    /* CMD0, no response: RSPDNE once the 48 bits are out */
    CHECK_EQ("CMD0", c5509_write(p, 0x4C0D, 0x0000, 0, why, 160), C5509_OK);
    CHECK_EQ("done in 48 clocks", c5509_sync(p, 0), 96);
    c5509_sync(p, 96);
    c5509_read(p, 0x4C03, 96, &v, why, 160);
    CHECK_EQ("RSPDNE", v & 0x0004, 0x0004);
    c5509_read(p, 0x4C03, 96, &v, why, 160);
    CHECK_EQ("MMCST0 clears on reading", v & 0x0004, 0);

    /* no card answers CMD5: TOUTRS MMCTOR clocks later */
    c5509_write(p, 0x4C0D, 0x0205, 100, why, 160);
    CHECK_EQ("time-out after 48 + 16 clocks", c5509_sync(p, 100), 128);
    c5509_sync(p, 228);
    c5509_read(p, 0x4C03, 228, &v, why, 160);
    CHECK_EQ("TOUTRS", v & 0x0014, 0x0010);

    /* CMD1, R3: the response in MMCCIDX and MMCRSP7-5 */
    c5509_write(p, 0x4C0D, 0x0601, 300, why, 160);
    CHECK_EQ("response after Ncr", c5509_sync(p, 300), 2 * (48 + 2 + 48));
    c5509_sync(p, 496);
    c5509_read(p, 0x4C1A, 496, &v, why, 160);
    CHECK_EQ("MMCCIDX", v, 0x3F);
    c5509_read(p, 0x4C17, 496, &v, why, 160);
    CHECK_EQ("MMCRSP7", v, 0x80FF);
    c5509_read(p, 0x4C16, 496, &v, why, 160);
    CHECK_EQ("MMCRSP6", v, 0x8000);
    c5509_read(p, 0x4C15, 496, &v, why, 160);
    CHECK_EQ("MMCRSP5: bits 7-0", v, 0x00FF);

    /* CMD17 with DATA, a 4-byte block: DRRDY per word, the first byte high */
    c5509_take_irqs(p);
    c5509_write(p, 0x4C08, 4, 500, why, 160);      /* MMCBLEN */
    c5509_write(p, 0x4C09, 1, 500, why, 160);      /* MMCNBLK */
    c5509_write(p, 0x4C05, 0x0401, 500, why, 160); /* MMCIE: DRRDY, DATDNE */
    CHECK_EQ("read command", c5509_write(p, 0x4C0D, 0x2211, 500, why, 160), C5509_OK);
    t = 500 + 2 * (48 + 2 + 48) + 2 * (3 + 16);
    c5509_sync(p, t - 1);
    c5509_read(p, 0x4C03, t - 1, &v, why, 160);
    CHECK_EQ("response first", v & 0x0404, 0x0004);
    c5509_sync(p, t);
    CHECK_EQ("DRRDY raises MMC2's interrupt", c5509_take_irqs(p), 1u << 13);
    c5509_read(p, 0x4C0A, t, &v, why, 160);
    CHECK_EQ("MMCNBLC", v, 1);
    c5509_sync(p, t + 100);
    c5509_read(p, 0x4C04, t + 100, &v, why, 160);
    CHECK_EQ("DRFUL while MMCDRR waits", v & 0x0008, 0x0008);
    c5509_read(p, 0x4C0B, t + 100, &v, why, 160);
    CHECK_EQ("MMCDRR: first byte high", v, 0x1234);
    CHECK_EQ("next word 16 clocks on", c5509_sync(p, t + 100), 32);
    c5509_sync(p, t + 132);
    c5509_read(p, 0x4C0B, t + 132, &v, why, 160);
    CHECK_EQ("second word", v, 0x5678);
    c5509_sync(p, t + 132 + 34);
    c5509_read(p, 0x4C03, t + 166, &v, why, 160);
    CHECK_EQ("DATDNE after the CRC", v & 0x0001, 0x0001);
    c5509_read(p, 0x4C0A, t + 166, &v, why, 160);
    CHECK_EQ("MMCNBLC counted down", v, 0);

    /* writes are not modelled */
    CHECK_EQ("MMC write refused", c5509_write(p, 0x4C0D, 0x2A18, 1000, why, 160), C5509_UNMODELLED);
}

void test_c5509(void)
{
    NgC5509 *p = (NgC5509 *)malloc(sizeof *p);
    char why[160];
    u16 v = 0;
    if (!p) {
        CHECK_EQ("allocates", 0, 1);
        return;
    }
    c5509_reset(p);

    /* reset values from the data manual */
    CHECK_EQ("CLKMD reset", c5509_read(p, 0x1C00, 0, &v, why, sizeof why), C5509_OK);
    CHECK_EQ("CLKMD = 2002h", v, 0x2002);
    c5509_read(p, 0x1002, 0, &v, why, sizeof why);
    CHECK_EQ("TCR0 = 0010h (stopped)", v, 0x0010);
    c5509_read(p, 0x3C02, 0, &v, why, sizeof why);
    CHECK_EQ("I2CSTR = 0100h", v, 0x0100);
    c5509_read(p, 0x6C00, 0, &v, why, sizeof why);
    CHECK_EQ("EBSR = 0003h", v, 0x0003);
    CHECK_EQ("register name", c5509_name(0x0C01)[4], 'C'); /* DMA_CCR0 */
    p->reg[0x1C00] = 0x2013;                               /* locked, multiplier 0 */
    CHECK_EQ("a multiplier of 0 does not stop the clock", c5509_cpu_hz(p) != 0, 1);
    c5509_reset(p);
    CHECK_EQ("no register", c5509_read(p, 0x5000, 0, &v, why, sizeof why), C5509_NO_REGISTER);

    /* the PLL: x5 from 12 MHz, locked 100 us of the 12 MHz input later */
    CHECK_EQ("CLKMD write", c5509_write(p, 0x1C00, 0x0290, 100, why, sizeof why), C5509_OK);
    c5509_read(p, 0x1C00, 1299, &v, why, sizeof why);
    CHECK_EQ("locking: LOCK 0, BREAKLN kept", v, 0x0292);
    CHECK_EQ("bypass clock while locking", c5509_cpu_hz(p), 12000000u);
    c5509_read(p, 0x1C00, 1300, &v, why, sizeof why);
    CHECK_EQ("locked", v, 0x0293);
    CHECK_EQ("PLL clock", c5509_cpu_hz(p), 60000000u);

    /* timer 0: TDDR 1, PRD 9: TINT every 20 cycles, auto-reloaded */
    c5509_write(p, 0x1003, 0x0001, 0, why, sizeof why);
    c5509_write(p, 0x1001, 9, 0, why, sizeof why);
    c5509_write(p, 0x1002, 0x0430, 0, why, sizeof why); /* TLB, ARB, stopped */
    c5509_read(p, 0x1000, 0, &v, why, sizeof why);
    CHECK_EQ("TLB loads TIM", v, 9);
    CHECK_EQ("start", c5509_write(p, 0x1002, 0x0020, 0, why, sizeof why), C5509_OK);
    CHECK_EQ("first TINT in 20", c5509_sync(p, 0), 20);
    c5509_sync(p, 19);
    CHECK_EQ("no TINT yet", c5509_take_irqs(p), 0);
    c5509_sync(p, 20);
    CHECK_EQ("TINT0 is vector 4", c5509_take_irqs(p), 1u << 4);
    c5509_read(p, 0x1000, 23, &v, why, sizeof why);
    CHECK_EQ("TIM counts after the reload", v, 8);
    c5509_read(p, 0x1003, 23, &v, why, sizeof why);
    CHECK_EQ("PSC counts", (v >> 6) & 15, 0);
    CHECK_EQ("next TINT", c5509_sync(p, 23), 17);
    c5509_sync(p, 23 + 17 + 40);
    CHECK_EQ("several periods: one flag", c5509_take_irqs(p), 1u << 4);
    CHECK_EQ("TIM is read only", c5509_write(p, 0x1000, 3, 80, why, sizeof why), C5509_OK);
    c5509_read(p, 0x1000, 80, &v, why, sizeof why);
    CHECK_EQ("TIM kept", v, 9);
    CHECK_EQ("timer without auto-reload refused", c5509_write(p, 0x2402, 0x0000, 80, why, sizeof why),
             C5509_UNMODELLED);

    /* McBSP: the receiver waits for a clock */
    CHECK_EQ("McBSP receiver", c5509_write(p, 0x2C05, 0x0001, 80, why, sizeof why), C5509_OK);

    /* peripherals not modelled yet */
    CHECK_EQ("RTC refused", c5509_read(p, 0x1800, 80, &v, why, sizeof why), C5509_UNMODELLED);
    CHECK_EQ("USB clock refused", c5509_write(p, 0x1E00, 0, 80, why, sizeof why), C5509_UNMODELLED);

    test_watchdog(p, why);
    test_i2c(p, why);
    test_frames(p, why);
    test_dma(p, why);
    test_mmc_ctl(p, why);
    free(p);
}
