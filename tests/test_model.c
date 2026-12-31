/* Tests for what sets the N-Gage QD (RH-29) apart: model.c, its flash chips,
 * its display panel and its keypad. */
#include "arm915t.h"
#include "asic.h"
#include "bus.h"
#include "flash.h"
#include "keys.h"
#include "machine.h"
#include "model.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define LCD_CFG  0x0C121200u
#define LCD_DATA 0x0C121208u
#define LCD_W    176u
#define PORT_D   0x0C150400u
#define PORT_E   0x0C15040Cu

static NgBus bus;
static ArmCpu cpu;
static NgAsic asic;
static u16 screen[LCD_W * 208];

static void test_layout(void)
{
    const NgModel *nem = ng_model(NG_MODEL_NEM4), *qd = ng_model(NG_MODEL_RH29);
    u8 *image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    u32 in = 0;
    CHECK_EQ("model: the NEM-4's third chip", (u32)ng_model_offset(nem, 0x04000000u), 0x01000000u);
    CHECK_EQ("model: the RH-29 has none", ng_model_offset(qd, 0x04000000u) < 0, 1);
    CHECK_EQ("model: its first chip has 16 MB", (u32)ng_model_offset(qd, 0x00FFFFFFu), 0x00FFFFFFu);
    CHECK_EQ("model: its second", (u32)ng_model_offset(qd, 0x02400000u), qd->cdrive);
    CHECK_EQ("model: chip of an offset", ng_model_chip(qd, 0x01000010u, &in), 1);
    CHECK_EQ("model: and the place in it", in, 0x10u);
    CHECK_EQ("model: 0x00800000 is the RH-29's", ng_model_of_address(0x00800000u) == qd, 1);
    CHECK_EQ("model: 0x04000000 the NEM-4's", ng_model_of_address(0x04000000u) == nem, 1);
    CHECK_EQ("model: 0x02000000 is no one's", ng_model_of_address(0x02000000u) == NULL, 1);
    if (!image) {
        CHECK_EQ("24 MB for the model test", 0, 1);
        return;
    }
    memset(image, 0xFF, NG_FLASH_IMAGE_SIZE);
    CHECK_EQ("model: an empty flash is a NEM-4", ng_model_of_image(image)->id, NG_MODEL_NEM4);
    memcpy(image + 0x0041B2AFu, "V SLSW_4_60\n18-10-2005\nRH-29\n(c) NMP.", 38);
    CHECK_EQ("model: the version text names the RH-29", ng_model_of_image(image)->id, NG_MODEL_RH29);
    free(image);
}

static void cmd(u32 word, u16 v) { ng_bus_write(&bus, word * 2u, v, 2, NULL); }

static void unlock(void)
{
    cmd(0x555, 0xAA);
    cmd(0x2AA, 0x55);
}

static void program(u32 addr, u16 v)
{
    unlock();
    cmd(0x555, 0xA0);
    ng_bus_write(&bus, addr, v, 2, NULL);
}

static void erase(u32 addr)
{
    unlock();
    cmd(0x555, 0x80);
    unlock();
    ng_bus_write(&bus, addr, 0x30, 2, NULL);
}

/* Opens the sector at addr (A6 high) or protects it (A6 low). */
static void protect(u32 addr, int open)
{
    cmd(0, 0x60);
    cmd(0, 0x60);
    ng_bus_write(&bus, addr + (open ? 0x84u : 0u), 0x60, 2, NULL);
    cmd(0, 0xF0);
}

/* [DS] K8S2815ET: 64 KB sectors, the top 64 KB in 8 KB ones, all protected
 * at power-on. */
static void test_flash_rh29(void)
{
    const NgFlashPart *part = &ng_model(NG_MODEL_RH29)->chip[0];
    u8 *array = (u8 *)malloc(part->size);
    NgFlash f;
    u64 now = 0;
    u32 hz = 1000000u;
    if (!array) {
        CHECK_EQ("16 MB for the flash test", 0, 1);
        return;
    }
    memset(array, 0xFF, part->size);
    memset(&f, 0, sizeof f);
    ng_bus_init(&bus);
    ng_flash_map_part(&f, &bus, part, "flash", 0, array, part->size, 1, 1);
    unlock();
    cmd(0x555, 0x90);
    CHECK_EQ("samsung: maker", ng_bus_read(&bus, 0, 2, NULL), 0x00ECu);
    CHECK_EQ("samsung: device", ng_bus_read(&bus, 2, 2, NULL), 0x22F8u);
    CHECK_EQ("samsung: a burst repeats the maker", ng_bus_read(&bus, 0x10, 4, NULL), 0x00EC00ECu);
    CHECK_EQ("samsung: another bank gives its contents", ng_bus_read(&bus, part->bank, 4, NULL), 0xFFFFFFFFu);
    cmd(0, 0xF0);

    program(0x00FF2000u, 0x1234);
    cmd(0, 0xF0);
    CHECK_EQ("samsung: protected at power-on", ng_bus_read(&bus, 0x00FF2000u, 2, NULL), 0xFFFFu);
    protect(0x00FF2000u, 1);
    program(0x00FF2000u, 0x1234);
    CHECK_EQ("samsung: opened", ng_bus_read(&bus, 0x00FF2000u, 2, NULL), 0x1234u);
    program(0x00FF4000u, 0x1234);
    cmd(0, 0xF0);
    CHECK_EQ("samsung: the next 8 KB are not", ng_bus_read(&bus, 0x00FF4000u, 2, NULL), 0xFFFFu);
    protect(0x00FF4000u, 1);
    program(0x00FF4000u, 0x5678);
    protect(0x00FF4000u, 0);
    erase(0x00FF4000u);
    cmd(0, 0xF0);
    CHECK_EQ("samsung: protected again", ng_bus_read(&bus, 0x00FF4000u, 2, NULL), 0x5678u);

    ng_flash_set_clock(&f, &now, &hz);
    erase(0x00FF2000u);
    now = 190000u;
    CHECK_EQ("samsung: 8 KB still erasing at 0.19 s", ng_bus_read(&bus, 0x00FF2000u, 2, NULL) & 0x80u, 0u);
    now = 210000u;
    CHECK_EQ("samsung: erased at 0.21 s", ng_bus_read(&bus, 0x00FF2000u, 2, NULL), 0xFFFFu);
    CHECK_EQ("samsung: the next sector kept", ng_bus_read(&bus, 0x00FF4000u, 2, NULL), 0x5678u);
    ng_flash_free(&f);
    free(array);
}

static void lcd(u32 mode, u32 count, u32 v)
{
    ng_bus_write(&bus, LCD_CFG, mode << 16 | (count - 1u), 4, NULL);
    ng_bus_write(&bus, LCD_DATA, v, 4, NULL);
}

static void lcd_window(u32 cmd_, u32 first, u32 last)
{
    lcd(0x920u, 1, cmd_);
    lcd(0x92Cu, 4, first >> 8 | (first & 0xFFu) << 8 | (last >> 8) << 16 | (last & 0xFFu) << 24);
}

static void test_panel(void)
{
    u32 id = 0;
    int i;
    lcd(0x920u, 1, 0x04u);
    for (i = 0; i < 5; i++) {
        id = id << 8 | (ng_bus_read(&bus, LCD_DATA, 4, NULL) & 0xFFu);
    }
    CHECK_EQ("panel: identification", id >> 8, 0x00290000u);
    lcd(0x920u, 1, 0x36u); /* scan directions as lcd.ldd sets them */
    lcd(0x92Cu, 1, 0xD4u);
    lcd(0x920u, 1, 0x3Au);
    lcd(0x92Cu, 1, 5u);
    lcd_window(0x2Au, 10, 11);
    lcd_window(0x2Bu, 20, 21);
    lcd(0x920u, 1, 0x2Cu);
    ng_bus_write(&bus, LCD_CFG, 0x80000000u | 0x92Cu << 16 | 1u, 4, NULL);
    ng_bus_write(&bus, LCD_DATA, 0x07E0F800u, 4, NULL);
    ng_bus_write(&bus, LCD_DATA, 0x1234001Fu, 4, NULL);
    CHECK_EQ("panel: first pixel", screen[20 * LCD_W + 10], 0xF800u);
    CHECK_EQ("panel: second pixel", screen[20 * LCD_W + 11], 0x07E0u);
    CHECK_EQ("panel: next row", screen[21 * LCD_W + 10], 0x001Fu);
    CHECK_EQ("panel: last pixel", screen[21 * LCD_W + 11], 0x1234u);
}

/* A key joins a row (port E) and a column (port D). */
static void test_keypad(void)
{
    ng_bus_write(&bus, PORT_E + 2u, 0x3Fu, 2, NULL);          /* rows driven */
    ng_bus_write(&bus, PORT_E + 0u, 0x3Fu & ~0x04u, 2, NULL); /* row 2 low */
    CHECK_EQ("keypad: no key", ng_bus_read(&bus, PORT_D, 2, NULL) & 0x1Fu, 0x1Fu);
    ng_asic_set_keys(&asic, NG_KEY_BIT(NG_KEY_1));
    CHECK_EQ("keypad: 1 is E2-D2", ng_bus_read(&bus, PORT_D, 2, NULL) & 0x1Fu, 0x1Bu);
    ng_asic_set_keys(&asic, NG_KEY_BIT(NG_KEY_LSOFT));
    CHECK_EQ("keypad: left softkey is E2-D0", ng_bus_read(&bus, PORT_D, 2, NULL) & 0x1Fu, 0x1Eu);
    ng_asic_set_keys(&asic, NG_KEY_BIT(NG_KEY_UP));
    CHECK_EQ("keypad: up is on another row", ng_bus_read(&bus, PORT_D, 2, NULL) & 0x1Fu, 0x1Fu);
    ng_asic_set_keys(&asic, 0);
}

/* CPU cycles of a copy of 32 units with the bus at a third. */
static u32 dma_time(u32 from, u32 src_bits, u32 step)
{
    const u32 ch = 0x0C120300u + 5 * 0x40;
    u32 n = 0;
    ng_bus_write(&bus, ch + 0x04, 1, 4, NULL);
    ng_bus_write(&bus, ch + 0x14, from, 4, NULL);
    ng_bus_write(&bus, ch + 0x18, step, 4, NULL);
    ng_bus_write(&bus, ch + 0x1C, src_bits, 4, NULL);
    ng_bus_write(&bus, ch + 0x20, 0x0A002000u, 4, NULL);
    ng_bus_write(&bus, ch + 0x24, 4, 4, NULL);
    ng_bus_write(&bus, ch + 0x28, 0x20, 4, NULL);
    ng_bus_write(&bus, ch + 0x2C, 0x1F, 4, NULL);
    ng_bus_write(&bus, ch + 0x08, 1, 4, NULL);
    while (ng_bus_read(&bus, ch + 0x08, 4, NULL) && n < 100000u) {
        cpu.cycles += 3;
        n += 3;
        ng_asic_advance(&asic, cpu.cycles);
    }
    return n;
}

static int near_ticks(u32 cycles, u32 ticks) /* within 3 %, of ngbench's ticks less its own 20 */
{
    const u32 want = (ticks - 20u) * 3u;
    return cycles * 100u > want * 97u && cycles * 100u < want * 103u;
}

/* [DEV] dma4.txt: the ticks an N-Gage QD took. */
static void test_dma_speed(void)
{
    static u8 ram[0x4000];
    ng_bus_map(&bus, "ram", 0x0A000000u, sizeof ram, ram, 1, 1, 1);
    ng_bus_map(&bus, "rom", 0, sizeof ram, ram, 1, 1, 0);
    ng_bus_write(&bus, 0x0C120018u, 0x000F8000u, 4, NULL);
    ng_bus_write(&bus, 0x0C120014u, 0x00010000u, 4, NULL);
    CHECK_EQ("dma speed: words", near_ticks(dma_time(0x0A001000u, 0x20, 4), 1393), 1);
    CHECK_EQ("dma speed: halfwords, step 4", near_ticks(dma_time(0x0A001000u, 0x10, 4), 863), 1);
    CHECK_EQ("dma speed: halfwords, step 8", near_ticks(dma_time(0x0A001000u, 0x10, 8), 1023), 1);
    CHECK_EQ("dma speed: halfwords standing still", near_ticks(dma_time(0x0A001000u, 0x10, 0), 1193), 1);
    CHECK_EQ("dma speed: halfwords going back", near_ticks(dma_time(0x0A001000u, 0x10, 0x3C), 1199), 1);
    CHECK_EQ("dma speed: bytes standing still", near_ticks(dma_time(0x0A001000u, 8, 0), 1093), 1);
    CHECK_EQ("dma speed: flash halfwords", near_ticks(dma_time(0, 0x10, 4), 976), 1);
    CHECK_EQ("dma speed: flash bytes standing still", near_ticks(dma_time(0, 8, 0), 1326), 1);
    dma_time(0x0A001000u, 0x20, 0x40);
    CHECK_EQ("dma: a step of 0x40 stands still", ng_bus_read(&bus, 0x0C120454u, 4, NULL), 0x0A001000u);
    dma_time(0x0A001000u, 0x20, 0x20);
    CHECK_EQ("dma: a step of 0x20 goes back", ng_bus_read(&bus, 0x0C120454u, 4, NULL), 0x0A000C00u);
    ng_bus_write(&bus, 0x0C120454u, 0x0A001003u, 4, NULL);
    CHECK_EQ("dma: an address drops its low bits", ng_bus_read(&bus, 0x0C120454u, 4, NULL), 0x0A001000u);

    /* dma3.txt on a NEM-4: halfwords take the same standing still */
    asic.model = ng_model(NG_MODEL_NEM4);
    CHECK_EQ("dma speed: not on the NEM-4", dma_time(0x0A001000u, 0x10, 0), dma_time(0x0A001000u, 0x10, 4));
}

/* A system started in place of a firmware: ng_machine_boot. */
static void test_boot(void)
{
    static const u8 image[8] = { 0x01, 0x20, 0x82, 0xE2, 0xFD, 0xFF, 0xFF, 0xEA }; /* 1: add r2, r2, #1; b 1b */
    NgMachine *m = (NgMachine *)malloc(sizeof *m);
    if (!m || !ng_machine_init(m, NULL)) {
        CHECK_EQ("boot: a phone with an empty flash", 0, 1);
        free(m);
        return;
    }
    CHECK_EQ("boot: its flash is erased", ng_bus_read(&m->bus, 0, 4, NULL), 0xFFFFFFFFu);
    CHECK_EQ("boot: too large", ng_machine_boot(m, image, NG_BOOT_MAX + 1u), 0);
    CHECK_EQ("boot: started", ng_machine_boot(m, image, sizeof image), 1);
    CHECK_EQ("boot: runs", ng_machine_run(m, 100000), ARM_STOP_BUDGET);
    CHECK_EQ("boot: the image counts", m->cpu.r[2] > 100u, 1);
    CHECK_EQ("boot: r0 and r1", m->cpu.r[0] == 0 && m->cpu.r[1] == 0xFFFFFFFFu, 1);
    CHECK_EQ("boot: at 104 MHz", m->asic.cpu_hz, 104000000u);
    ng_bus_write(&m->bus, NG_BOOT_PA, 0, 4, NULL);
    ng_machine_reset(m);
    CHECK_EQ("boot: a restart loads it again", ng_bus_read(&m->bus, NG_BOOT_PA, 4, NULL), 0xE2822001u);
    CHECK_EQ("boot: and starts it", m->cpu.next_pc, NG_BOOT_PA);
    ng_machine_free(m);
    free(m);
}

static void lcd_send(NgMachine *m, u32 config, u32 data)
{
    ng_bus_write(&m->bus, LCD_CFG, 0x49200000u, 4, NULL);
    ng_bus_write(&m->bus, LCD_CFG, config, 4, NULL);
    ng_bus_write(&m->bus, LCD_DATA, data, 4, NULL);
}

static u32 key_rows(NgMachine *m, u32 key, u32 column)
{
    m->asic.keys = key;
    ng_bus_write(&m->bus, PORT_D + 2u, 1u << column | (~(1u << column) & 0x1Fu) << 8, 2, NULL);
    return ~ng_bus_read(&m->bus, PORT_E, 2, NULL) & 0x3Fu;
}

/* A Linux image for the QD, and what PhantomOS's drivers do there (device/phantomos,
 * lcd.c and keypad.c): pixels of 4:4:4 as on the NEM-4, and no GPIO column. */
static void test_linux_qd(void)
{
    static u8 image[0x5000];
    NgMachine *m = (NgMachine *)malloc(sizeof *m);
    int i;
    CHECK_EQ("linux: an image without a name", ng_model_of_linux(image, sizeof image)->id, NG_MODEL_NEM4);
    memcpy(image + 0x100, "nokia,ngage-rh29", 17);
    CHECK_EQ("linux: not in its tree", ng_model_of_linux(image, sizeof image)->id, NG_MODEL_NEM4);
    memcpy(image + sizeof image - 17, "nokia,ngage-rh29", 17);
    CHECK_EQ("linux: for the QD", ng_model_of_linux(image, sizeof image)->id, NG_MODEL_RH29);
    CHECK_EQ("linux: shorter than the name", ng_model_of_linux(image, 3)->id, NG_MODEL_NEM4);
    if (!m || !ng_machine_init_empty(m, ng_model(NG_MODEL_RH29))) {
        CHECK_EQ("linux: an empty QD", 0, 1);
        free(m);
        return;
    }
    CHECK_EQ("linux: the QD's chip", ng_bus_read(&m->bus, 0x0C14B000u, 2, NULL), 0x1081u);
    lcd_send(m, 0x09200000u, 0x11);
    lcd_send(m, 0x09200000u, 0x36);
    lcd_send(m, 0x092C0000u, 0xD4);
    lcd_send(m, 0x09200000u, 0x3A);
    lcd_send(m, 0x092C0000u, 3);
    lcd_send(m, 0x09200000u, 0x29);
    lcd_send(m, 0x09200000u, 0x2A);
    lcd_send(m, 0x092C0003u, 175u << 24);
    lcd_send(m, 0x09200000u, 0x2B);
    lcd_send(m, 0x092C0003u, 207u << 24);
    lcd_send(m, 0x09200000u, 0x2C);
    ng_bus_write(&m->bus, LCD_CFG, 0x8924D67Fu, 4, NULL);
    for (i = 0; i < 176 * 208 / 2; i++) {
        ng_bus_write(&m->bus, LCD_DATA, i ? (i == 176 * 208 / 2 - 1 ? 0x0FFF0000u : 0) : 0x00F00F00u, 4, NULL);
    }
    CHECK_EQ("linux: the first pixel is red", m->framebuffer[0], 0xF800u);
    CHECK_EQ("linux: the next one green", m->framebuffer[1], 0x07E0u);
    CHECK_EQ("linux: then black", m->framebuffer[2], 0);
    CHECK_EQ("linux: the last one white", m->framebuffer[176 * 208 - 1], 0xFFFFu);
    ng_bus_write(&m->bus, PORT_D, ng_bus_read(&m->bus, PORT_D, 2, NULL) & ~0x1Fu, 2, NULL);
    ng_bus_write(&m->bus, PORT_E + 2u, 0x3F00, 2, NULL);
    CHECK_EQ("linux: up", key_rows(m, NG_KEY_BIT(NG_KEY_UP), 0), 1u << 0);
    CHECK_EQ("linux: right", key_rows(m, NG_KEY_BIT(NG_KEY_RIGHT), 1), 1u << 1);
    CHECK_EQ("linux: star", key_rows(m, NG_KEY_BIT(NG_KEY_STAR), 2), 1u << 5);
    CHECK_EQ("linux: 2", key_rows(m, NG_KEY_BIT(NG_KEY_2), 3), 1u << 5);
    CHECK_EQ("linux: 3", key_rows(m, NG_KEY_BIT(NG_KEY_3), 4), 1u << 4);
    CHECK_EQ("linux: not in another column", key_rows(m, NG_KEY_BIT(NG_KEY_3), 3), 0);
    ng_machine_free(m);
    free(m);
}

void test_model(void)
{
    test_boot();
    test_linux_qd();
    test_layout();
    test_flash_rh29();
    memset(&asic, 0, sizeof asic);
    memset(&cpu, 0, sizeof cpu);
    ng_bus_init(&bus);
    asic.model = ng_model(NG_MODEL_RH29);
    asic.lcd_fb = screen;
    asic.lcd_pixels = sizeof screen / sizeof screen[0];
    ng_asic_init(&asic, &bus, &cpu);
    CHECK_EQ("model: the RH-29's chip revision", ng_bus_read(&bus, 0x0C14B000u, 2, NULL), 0x1081u);
    CHECK_EQ("model: its pin functions", ng_bus_read(&bus, 0x0C14F000u, 2, NULL), 0x0A00u);
    CHECK_EQ("model: its GPIO +00", ng_bus_read(&bus, 0x0C120C00u, 4, NULL), 0xF0u);
    ng_bus_write(&bus, 0x0C120C0Cu, 0x00060000u, 4, NULL);
    CHECK_EQ("model: its GPIO outputs", ng_bus_read(&bus, 0x0C120C08u, 4, NULL), 0x00060000u);
    ng_bus_write(&bus, 0x0C120C10u, 0x00060000u, 4, NULL);
    ng_bus_write(&bus, 0x08000000u, 0x7037F800u, 4, NULL);
    ng_bus_write(&bus, 0x08000004u, 0xBAAA07C9u, 4, NULL);
    CHECK_EQ("model: SDRAM ready while +04 bit 6 is set", ng_bus_read(&bus, 0x08000000u, 4, NULL), 0x70371840u);
    ng_bus_write(&bus, 0x08000004u, 0xBAAA0D89u, 4, NULL);
    CHECK_EQ("model: and not after it", ng_bus_read(&bus, 0x08000000u, 4, NULL), 0x70371040u);
    CHECK_EQ("model: +04 reads back", ng_bus_read(&bus, 0x08000004u, 4, NULL), 0xBAAA0D89u);
    CHECK_EQ("model: +0C with a command", ng_bus_read(&bus, 0x0800000Cu, 4, NULL), 0xBABF7FFFu);
    ng_bus_write(&bus, 0x08000004u, 0xBAAA0589u, 4, NULL);
    CHECK_EQ("model: +0C after deep sleep", ng_bus_read(&bus, 0x0800000Cu, 4, NULL), 0xBABF77FFu);
    ng_bus_write(&bus, 0x08000018u, 0x01100000u, 4, NULL);
    CHECK_EQ("model: the empty chip select", ng_bus_read(&bus, 0x08000018u, 4, NULL), 0x00100000u);
    CHECK_EQ("model: +2C", ng_bus_read(&bus, 0x0800002Cu, 4, NULL), 0x001D52FFu);
    CHECK_EQ("model: +4C", ng_bus_read(&bus, 0x0800004Cu, 4, NULL), 0x003D73FFu);
    CHECK_EQ("model: its battery's BSI", asic.sense.adc[NG_ADC_BSI], 451u);
    test_panel();
    test_keypad();
    test_dma_speed();
}
