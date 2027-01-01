/* ngage-emu: N-Gage physical memory map and device wiring.
 *
 * The N-Gage's Nokia ASIC is undocumented, so this map is built from the
 * ROM itself: anything the bootstrap touches that is not mapped below
 * stops the machine (strict mode) with the address and PC, and is then
 * identified and added here. Every entry records its provenance:
 *   [ROM]   derived from the ROM image or its bootstrap code
 *   [HYP]   working hypothesis, to be confirmed by tracing / hardware
 */
#include "machine.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* [ROM] Flash (model.c). The NEM-4 has three 8 MB AMD chips at 0x00000000, 0x02000000
 * and 0x04000000, the addresses Nokia's firmware files write to (see
 * nokiafw.h); the bootstrap also probes 0x06000000, which has no chip.
 * The Symbian ROM image (linked at 0x50000000) is spread over them: its
 * first 7 MB in the chip at 0, the next 4 MB at 0x02000000 and the rest at
 * 0x04000000; the MMU joins them. The language pack fills the top of the
 * chip at 0x04000000. Line fills are timed (arm915t.c); an uncached read
 * [HYP] costs about half a line fill, 8 when it follows the last one. */
#define FLASH_COST_N 23
#define FLASH_COST_S 8

/* [ROM] RAM: kind-2 region at 0x0A000000, 16 MB, the size of the NEM-4's
 * 128 Mbit SDRAM. The bootstrap probes it with test patterns. */
#define SDRAM_PA 0x0A000000u

/* --- first boot: C: drive -------------------------------------------------
 *
 * [ROM] C: is a Lffs file system in the upper half of the chip at
 * 0x02000000 (flash 0x400000-0x7FFFFF of that chip, medint.pdd). The
 * service files do not fill it, so an installed image has it erased.
 * EStart (0x503EEB40) mounts Lffs on C:; when that fails it asks ENOS for
 * the "AUX start-up reason" and formats C: (0x503EE990) only for 105;
 * for any other value it puts a RAM drive on C:, and Starter then stops
 * because C: is not flash (0x5096D24C). ENOS keeps the reason in its
 * permanent memory (PMM, item 0xD4/3, read at 0x516689D4) and, when the
 * item is missing ("EKIF: AUX startup reason not found from PMM"), uses
 * 100 (0x516689FC: movs r0, #100, after the lookup answered 0x11).
 *
 * [EMU] 105 is a one-shot request: given a PMM that holds only the
 * catalogue header and the record 0xD4/3 = 105, ENOS reads it itself
 * ("auxstart 105"), EStart formats C:, the phone starts to its first-boot
 * time dialog, and ENOS marks the record deleted (status 0xF4 -> 0xA4)
 * and writes 0xD4/3 = 100. [DEV] Phone C's PMM (docs/FLASHING.md 12.6)
 * has no 0xD4/3: with an erased C: it gets 100 and starts to a white
 * screen, also after `ngflash format`.
 * [HYP] A new phone leaves the factory with C: prepared, which the
 * firmware files do not hold. So a fresh install, whose PMM and C: are
 * both erased, gets a PMM with the request alone, as if the factory had
 * asked for a format; the phone's own code does the rest. A PMM that
 * already exists is never touched, so an erased C: under it ends as on
 * phone C.
 *
 * The PMM: ENOS's 16 KB boot sectors at the end of chip 0 [ROM]. Each
 * starts with a header (bytes as ENOS writes them in the emulator [EMU]),
 * records from +0x20: status 0xF4, item, sub-index (u16), 55 FF FF FF,
 * length (u16), the offset of the next record (u16), the data [DEV]. */
#define PMM_SIZE         0x00010000u
#define PMM_SECTOR       0x4000u
#define PMM_RECORDS      0x20u
#define AUX_START_ITEM   0xD4u
#define AUX_START_SUB    3u
#define AUX_START_FORMAT 105u
#define CDRIVE_SIZE      0x00400000u

static const u8 pmm_head_active[16] = { 0xF0, 0xF0, 0xF8, 0xFF, 0x02, 0x00, 'P', 'M',
                                        'M', 'C', 'A', 'T', 0x01, 0x00, 0x00, 0x00 };
static const u8 pmm_head_area0[12] = { 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x02, 0x00, 0xFF, 0xFF };
static const u8 pmm_head_spare[16] = { 0xF0, 0xF0, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                       0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00, 0x00, 0x00 };

static int all_erased(const u8 *p, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) {
        if (p[i] != 0xFF) {
            return 0;
        }
    }
    return 1;
}

/* On a fresh install, writes the PMM with the AUX start-up reason 105, so
 * that the phone formats C: on its first boot (see above). */
static void cdrive_first_boot(NgMachine *m)
{
    u8 *pmm = m->rom + m->model->pmm;
    u8 *rec = pmm + PMM_RECORDS;
    u32 next = PMM_RECORDS + 12u + 2u;
    if (!all_erased(m->rom + m->model->cdrive, CDRIVE_SIZE) ||
        !all_erased(pmm, PMM_SIZE)) {
        return;
    }
    memcpy(pmm, pmm_head_active, sizeof pmm_head_active);
    memcpy(pmm + 16, pmm_head_area0, sizeof pmm_head_area0);
    memcpy(pmm + PMM_SECTOR, pmm_head_spare, sizeof pmm_head_spare);
    rec[0] = 0xF4u;
    rec[1] = AUX_START_ITEM;
    rec[2] = AUX_START_SUB;
    rec[3] = 0;
    rec[4] = 0x55u;
    rec[8] = 2u; /* length */
    rec[9] = 0;
    rec[10] = (u8)next;
    rec[11] = (u8)(next >> 8);
    rec[12] = AUX_START_FORMAT;
    rec[13] = 0;
    ng_log(NG_LOG_INFO, "fresh install: the PMM asks for a format of C: (AUX start-up reason %u) [HYP]",
           AUX_START_FORMAT);
}

static int mmcif_hook(ArmCpu *c, void *ctx);
#define SDRAM_SIZE 0x01000000u
/* For accesses other than the CPU's, which arm915t.c times itself
 * (NG_MEM_SDRAM): an uncached word read [DEV]. */
#define SDRAM_COST_N 13
#define SDRAM_COST_S 13

/* GD1DRV.ldd's DoControl(channel, function, a1, a2): its start, up to the
 * bounds check of its jump table (functions 0-6), and its one exit. */
static const u32 mmcif_entry_code[8] = { 0xE92D4070u, 0xE24DD004u, 0xE1A04000u, 0xE1A05002u,
                                         0xE1A06003u, 0xE3E00004u, 0xE3510006u, 0x979FF101u };
#define MMCIF_EXIT_OFF 0x1E8u /* add sp, sp, #4; ldmfd sp!, {r4-r6, pc} */
#define MMCIF_ROM_VA   0x50000000u
#define MMCIF_ROM_SPAN 0x00700000u /* where flash offset + 0x50000000 is the address */

static int mmcif_hook(ArmCpu *c, void *ctx)
{
    NgMachine *m = (NgMachine *)ctx;
    if (c->pc == m->mmcif.entry) {
        m->mmcif.fn = c->r[1];
        m->mmcif.a1 = c->r[2];
        m->mmcif.a2 = c->r[3];
        c->fw_hook_pc = m->mmcif.exit_;
        return 0;
    }
    /* At the exit: r0 the result, r5/r6 still a1/a2. */
    c->fw_hook_pc = m->mmcif.entry;
    {
        char line[200];
        int n = snprintf(line, sizeof line, "MmcIf: DoControl(%u, a1 %08X, a2 %08X) = %d at cycle %llu",
                         (unsigned)m->mmcif.fn, (unsigned)m->mmcif.a1, (unsigned)m->mmcif.a2, (int)c->r[0],
                         (unsigned long long)c->cycles);
        u32 v;
        int i;
        if (m->mmcif.fn == 6u && c->r[0] == 0u) {
            /* The card information: the CID reversed, then the CSD's
             * command classes. */
            n += snprintf(line + n, sizeof line - (size_t)n, ": ");
            for (i = 0; i < 20 && n < (int)sizeof line - 3; i++) {
                n += arm_peek(c, m->mmcif.a1 + (u32)i, 1, &v)
                         ? snprintf(line + n, sizeof line - (size_t)n, "%02X", (unsigned)v)
                         : snprintf(line + n, sizeof line - (size_t)n, "??");
            }
        } else if (m->mmcif.fn == 5u && c->r[0] == 0u && arm_peek(c, m->mmcif.a1, 4, &v)) {
            snprintf(line + n, sizeof line - (size_t)n, ": cards present %X", (unsigned)v);
        }
        ng_log(NG_LOG_INFO, "%s", line);
    }
    return 0;
}

int ng_machine_trace_mmcif(NgMachine *m, char *err, int errlen)
{
    u32 off, k, exit_code[2] = { 0xE28DD004u, 0xE8BD8070u };
    for (off = 0; off + 32u <= MMCIF_ROM_SPAN; off += 4u) {
        for (k = 0; k < 8u && ng_rd32le(m->rom + off + 4u * k) == mmcif_entry_code[k]; k++) {
        }
        if (k == 8u && ng_rd32le(m->rom + off + MMCIF_EXIT_OFF) == exit_code[0] &&
            ng_rd32le(m->rom + off + MMCIF_EXIT_OFF + 4u) == exit_code[1]) {
            m->mmcif.entry = MMCIF_ROM_VA + off;
            m->mmcif.exit_ = m->mmcif.entry + MMCIF_EXIT_OFF;
            m->cpu.fw_hook_pc = m->mmcif.entry;
            m->cpu.fw_hook = mmcif_hook;
            m->cpu.fw_hook_ctx = m;
            ng_log(NG_LOG_INFO, "MmcIf: tracing the card driver's DoControl at %08X", (unsigned)m->mmcif.entry);
            return 1;
        }
    }
    snprintf(err, (size_t)errlen, "this firmware's card driver (GD1DRV.ldd) is not the one known");
    return 0;
}

/* A flash chip select without a chip. [ROM] The RH-29's bootstrap looks for a
 * third chip at 0x04000000 (0x50005D44) and goes on without one when no ID
 * that it knows comes back. [HYP] Nothing drives the multiplexed address and
 * data lines then, and they keep the halfword's address. */
#define EMPTY_CS_PA   0x04000000u
#define EMPTY_CS_SIZE 0x02000000u

static u32 empty_read(void *ctx, u32 off, int size)
{
    u32 v = (off >> 1) & 0xFFFFu;
    (void)ctx;
    if (size == 4) {
        return v | ((v + 1u) & 0xFFFFu) << 16;
    }
    return size == 2 ? v : (v >> (8u * (off & 1u))) & 0xFFu;
}

static void empty_write(void *ctx, u32 off, u32 v, int size)
{
    (void)ctx;
    (void)off;
    (void)v;
    (void)size;
}

/* [ROM] ENOS's idle loop starts with this read of its interrupt controller
 * (0x514AF5C8 in V4.03, 0x514B0868 in the RH-29's V4.60): argument, call and
 * result six times, then the ORs. The calls' targets differ. */
#define ENOS_VA     0x51400000u /* flash 0 there */
#define ENOS_SPAN   0x00300000u
#define IDLE_CALL   0xEB000000u
#define IDLE_LENGTH 22u
static const u32 idle_code[IDLE_LENGTH] = {
    0xE3A00080u, IDLE_CALL, 0xE1A04000u, 0xE3A00040u, IDLE_CALL, 0xE1A08000u, 0xE3A00000u, IDLE_CALL,
    0xE1A07000u, 0xE3A00080u, IDLE_CALL, 0xE1A06000u, 0xE3A00040u, IDLE_CALL, 0xE1A05000u, 0xE3A00000u,
    IDLE_CALL, 0xE1844008u, 0xE1844007u, 0xE1844006u, 0xE1844005u, 0xE1944000u
};

static u32 find_idle_loop(const u8 *flash)
{
    u32 off, k;
    for (off = 0; off + 4u * IDLE_LENGTH <= ENOS_SPAN; off += 4u) {
        for (k = 0; k < IDLE_LENGTH; k++) {
            u32 v = ng_rd32le(flash + off + 4u * k);
            if (idle_code[k] == IDLE_CALL ? (v & 0xFF000000u) != IDLE_CALL : v != idle_code[k]) {
                break;
            }
        }
        if (k == IDLE_LENGTH) {
            return ENOS_VA + off;
        }
    }
    return 0;
}

static int init(NgMachine *m, const u8 *flash, const NgModel *model)
{
    char err[160];
    int i;
    memset(m, 0, sizeof *m);
    m->model = model;
    memcpy(m->imei, NG_IMEI_DEFAULT, sizeof m->imei);
    memcpy(m->mmc_cid, ng_cid_default, sizeof m->mmc_cid);
    ng_battery_init(&m->battery, m->model);
    if (flash && !ng_rom_parse_header(flash, NG_FLASH_IMAGE_SIZE, &m->rom_info, err, sizeof err)) {
        ng_log(NG_LOG_ERROR, "flash: %s", err);
        return 0;
    }
    m->rom = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    if (!m->rom) {
        return 0;
    }
    if (flash) {
        memcpy(m->rom, flash, NG_FLASH_IMAGE_SIZE);
    } else {
        memset(m->rom, 0xFF, NG_FLASH_IMAGE_SIZE);
    }

    ng_bus_init(&m->bus);
    m->sdram = (u8 *)calloc(1, SDRAM_SIZE);
    if (!m->sdram) {
        free(m->rom);
        m->rom = NULL;
        return 0;
    }
    for (i = 0; i < m->model->chips; i++) {
        const NgFlashPart *part = &m->model->chip[i];
        ng_flash_map_part(&m->flash[i], &m->bus, part, part->name, part->base, m->rom + part->image, part->size,
                          FLASH_COST_N, FLASH_COST_S);
    }
    if (m->model->chips < NG_FLASH_CHIPS) {
        ng_bus_map_io(&m->bus, "no-chip", EMPTY_CS_PA, EMPTY_CS_SIZE, empty_read, empty_write, NULL,
                      FLASH_COST_N, FLASH_COST_S);
    }
    /* [DEV] The 8 MB chips decode 23 address bits, so chip 0 shows again at
     * 0x00800000: the bootstrap maps ROM 0x50300000 there (docs/HARDWARE.md,
     * "Bootstrap sequence", step 9), which a phone's page tables showed
     * [DEV]. User code that reads the ROM's directory pages from
     * 0x50300000 (device/ngromdump) stopped the emulator without it. The
     * mirrors further up each chip select's 32 MB are not mapped [HYP]. */
    if (m->model->chip[0].mirrors) {
        ng_flash_map_mirror(&m->flash[0], "flash0-mirror", m->model->chip[0].size, FLASH_COST_N, FLASH_COST_S);
    }
    {
        NgRegion *r = ng_bus_map(&m->bus, "sdram", SDRAM_PA, SDRAM_SIZE, m->sdram, 1, SDRAM_COST_N, SDRAM_COST_S);
        if (r) {
            r->kind = NG_MEM_SDRAM;
        }
    }

    arm_init(&m->cpu, &m->bus);
    /* [ROM] ENOS's idle loop reads +14 of the interrupt controller's three
     * IRQ and three FIQ banks until one has something pending. Its passes are counted instead of run while
     * nothing is (arm915t.c: the skip is exact, so this only says where
     * to look for it). */
    m->cpu.idle_pc = find_idle_loop(m->rom);
    m->asic.model = m->model;
    ng_asic_init(&m->asic, &m->bus, &m->cpu);
    for (i = 0; i < m->model->chips; i++) {
        ng_flash_set_clock(&m->flash[i], &m->cpu.cycles, &m->asic.cpu_hz);
    }
    m->asic.imei = m->imei;
    m->asic.lcd_fb = m->framebuffer;
    m->asic.lcd_pixels = NG_LCD_W * NG_LCD_H;
    if (flash) {
        cdrive_first_boot(m);
    }
    ng_machine_reset(m);
    return 1;
}

int ng_machine_init(NgMachine *m, const u8 *flash)
{
    return init(m, flash, flash ? ng_model_of_image(flash) : ng_model(NG_MODEL_NEM4));
}

int ng_machine_init_empty(NgMachine *m, const NgModel *model) { return init(m, NULL, model); }

int ng_machine_boot(NgMachine *m, const u8 *image, u32 size)
{
    if (!size || size > NG_BOOT_MAX) {
        return 0;
    }
    m->boot = image;
    m->boot_size = size;
    ng_machine_reset(m);
    return 1;
}

void ng_machine_free(NgMachine *m)
{
    int i;
    for (i = 0; i < m->model->chips; i++) {
        ng_flash_free(&m->flash[i]);
    }
    ng_adsp_free(&m->adsp);
    ng_cdsp_free(&m->cdsp);
    arm_set_engine(&m->cpu, ARM_ENGINE_INTERPRETER);
    free(m->rom);
    free(m->sdram);
    m->rom = NULL;
    m->sdram = NULL;
}

void ng_machine_reset(NgMachine *m)
{
    int i;
    arm_reset(&m->cpu);
    ng_asic_reset(&m->asic);
    if (m->card) {
        ng_mmc_insert(&m->asic.mmc, m->card, m->card_blocks, m->mmc_cid, m->card_read_only);
        ng_mmc_card_registers(&m->asic.mmc, m->card_has_csd ? m->card_csd : NULL, m->card_ocr, m->card_read_only);
    }
    for (i = 0; i < m->model->chips; i++) {
        ng_flash_reset(&m->flash[i]);
    }
    m->cpu_hz = NG_SYSCLK_HZ;
    m->adsp_running = 0;
    m->asic.cdsp = NULL;
    m->asic.cdsp_start = 0;
    memset(m->framebuffer, 0, sizeof m->framebuffer);
    if (m->boot) {
        memcpy(m->sdram + (NG_BOOT_PA - SDRAM_PA), m->boot, m->boot_size);
        m->cpu.r[1] = 0xFFFFFFFFu;
        m->cpu.next_pc = NG_BOOT_PA;
        ng_asic_boot_state(&m->asic);
    }
    ng_asic_card_supply(&m->asic);
    ng_fault_apply(m);
}

void ng_machine_power_cut(NgMachine *m, int again)
{
    int i;
    for (i = 0; i < m->model->chips; i++) {
        ng_flash_power_loss(&m->flash[i]);
    }
    m->asic.power_off = 1;
    if (again) {
        /* [HYP] zeros, as at the emulator's start: what SDRAM powers up with
         * is not known */
        memset(m->sdram, 0, SDRAM_SIZE);
        ng_asic_power_on(&m->asic);
        ng_machine_reset(m);
    }
}

/* The audio DSP's firmware (adsp.c) next to the MCU: the MCU leads, and
 * after each of its slices the DSP runs up to the same moment, its own
 * clock's worth of cycles. Bytes the phone sends on the serial port reach
 * the DSP's McBSP1 at the cycle their start bit begins; bytes the DSP
 * sends reach the port at the end of the slice, so slices are kept short
 * while it runs [HYP: 50 us of lag at most]. The UEM lets it run (asic.c,
 * adsp_power); it boots from its flash each time. */
#define ADSP_SLICE_US 50u

static ArmStop adsp_follow(NgMachine *m)
{
    NgAsic *a = &m->asic;
    NgAdsp *d = &m->adsp;
    u64 now = m->cpu.cycles, num, budget, at;
    u32 dsp_hz, mcu_hz = a->cpu_hz;
    char err[200];
    C55xStop s;
    u8 b;
    if (a->adsp_on && !m->adsp_running) {
        if (!ng_adsp_boot(d, err, (int)sizeof err)) {
            ng_log(NG_LOG_ERROR, "the audio DSP does not boot: %s", err);
            return ARM_STOP_UNSUPPORTED;
        }
        ng_adsp_link_clock(d, NG_ADSP_LINK_CLKX_HZ);
        m->adsp_running = 1;
        m->adsp_mcu_at = now;
        m->adsp_frac = 0;
        ng_log(NG_LOG_INFO, "adsp: started (its firmware)");
        return ARM_STOP_NONE;
    }
    if (!a->adsp_on && m->adsp_running) {
        m->adsp_running = 0;
        ng_log(NG_LOG_INFO, "adsp: held");
    }
    if (!m->adsp_running || now <= m->adsp_mcu_at) {
        return ARM_STOP_NONE;
    }
    dsp_hz = c5509_cpu_hz(d->io);
    while (ng_asic_link_take(a, now, &b, &at)) {
        u64 ahead = at > m->adsp_mcu_at ? (at - m->adsp_mcu_at) * dsp_hz / mcu_hz : 0;
        ng_adsp_link_send(d, b, d->cpu.cycles + ahead);
    }
    num = (now - m->adsp_mcu_at) * dsp_hz + m->adsp_frac;
    budget = num / mcu_hz;
    m->adsp_frac = num % mcu_hz;
    m->adsp_mcu_at = now;
    d->card = &a->mmc;
    d->card_now = now;
    s = ng_adsp_run(d, budget);
    while (ng_adsp_link_take(d, &b)) {
        ng_asic_link_put(a, b);
    }
    if (s != C55X_STOP_BUDGET) {
        ng_log(NG_LOG_ERROR, "the audio DSP stopped after %llu cycles: %s",
               (unsigned long long)d->cpu.cycles, d->cpu.why);
        ng_log(NG_LOG_INFO, "its last changes of flow:");
        c55x_log_jumps(&d->cpu);
        ng_log(NG_LOG_INFO, "--adsp-stand-in runs the phone without the audio DSP's firmware");
        m->adsp_running = 0;
        return ARM_STOP_UNSUPPORTED;
    }
    return ARM_STOP_NONE;
}

/* The cellular DSP next to the MCU, the same way (cdsp.c). ENOS starts it
 * once its program is in place. Its clock [HYP]: the DPLL at 0x0C148000,
 * which ENOS sets to 9 x 26 MHz, halved. */
#define CDSP_HZ 117000000u

static ArmStop cdsp_follow(NgMachine *m)
{
    NgAsic *a = &m->asic;
    NgCdsp *d = &m->cdsp;
    u64 now = m->cpu.cycles, num;
    C55xStop s;
    if (a->cdsp_start) {
        a->cdsp_start = 0;
        a->cdsp = NULL;
        if (!ng_cdsp_start(d, a->dspmem, NG_DSPMEM_SIZE, m->rom, NG_FLASH_IMAGE_SIZE, CDSP_HZ)) {
            ng_log(NG_LOG_ERROR, "the cellular DSP does not start: out of memory");
            return ARM_STOP_UNSUPPORTED;
        }
        d->chip_rev = m->model->chip_rev; /* [HYP] on the RH-29, as the MCU reads it */
        ng_cell_start(&a->cell);
        ng_air_start(&m->air, &a->cell, CDSP_HZ);
        d->no_flash = &a->dma_stuck;
        d->sdram = m->sdram;
        d->sdram_size = SDRAM_SIZE;
        d->air = &m->air;
        d->rx = ng_air_rx;
        d->tx = ng_air_tx;
        d->io[NG_CDSP_MEM_PORT] = a->cdsp_mem;
        a->cdsp = d;
        a->cdsp_seen = 0;
        m->cdsp_mcu_at = now;
        m->cdsp_frac = 0;
        ng_log(NG_LOG_INFO, "cdsp: started (its own program)");
    }
    if (!a->cdsp || now <= m->cdsp_mcu_at) {
        return ARM_STOP_NONE;
    }
    d->gain = ng_asic_sound_gain(a);
    num = (now - m->cdsp_mcu_at) * d->hz + m->cdsp_frac;
    m->cdsp_frac = num % a->cpu_hz;
    m->cdsp_mcu_at = now;
    s = ng_cdsp_run(d, num / a->cpu_hz);
    if (d->to_mcu) {
        ng_asic_cdsp_signal(a, d->to_mcu);
        d->to_mcu = 0;
    }
    if (s != C55X_STOP_BUDGET) {
        ng_log(NG_LOG_ERROR, "the cellular DSP stopped after %llu cycles: %s",
               (unsigned long long)d->cpu.cycles, d->cpu.why);
        ng_log(NG_LOG_INFO, "its last changes of flow:");
        c55x_log_jumps(&d->cpu);
        a->cdsp = NULL;
        return ARM_STOP_UNSUPPORTED;
    }
    return ARM_STOP_NONE;
}

ArmStop ng_machine_run(NgMachine *m, u64 cycles)
{
    /* The CPU runs up to the next timer event at most, then the timers
     * catch up (and may raise an interrupt) before it goes on. */
    u64 end = m->cpu.cycles + cycles;
    ArmStop stop, ds;
    m->asic.adsp_real = (u8)(m->adsp_real != 0);
    if (m->asic.power_off) {
        return ARM_STOP_POWER_OFF;
    }
    for (;;) {
        u64 next = ng_asic_next_event(&m->asic), now = m->cpu.cycles;
        u64 until = next < end ? next : end, fault = ng_fault_next(m);
        if (fault <= now) {
            ng_fault_advance(m);
            if (m->asic.power_off) {
                stop = ARM_STOP_POWER_OFF;
                break;
            }
            continue;
        }
        until = until < fault ? until : fault;
        if (m->adsp_running || m->asic.cdsp) {
            u64 cap = now + (u64)m->asic.cpu_hz / 1000000u * ADSP_SLICE_US;
            until = until < cap ? until : cap;
        }
        m->asic.run_end = until;
        stop = arm_run(&m->cpu, until > now ? until - now : 1);
        ng_asic_advance(&m->asic, m->cpu.cycles);
        if (m->battery.on) {
            NgPowerUse use = { m->asic.clock32k, m->asic.osc_ticks, m->cpu.cycles, m->cpu.idle_skipped,
                               ng_asic_light(&m->asic) };
            ng_battery_advance(&m->battery, &m->asic.sense, &use);
        }
        ds = cdsp_follow(m);
        if (ds != ARM_STOP_NONE) {
            stop = ds;
            break;
        }
        if (m->adsp_real) {
            ds = adsp_follow(m);
            if (ds != ARM_STOP_NONE) {
                stop = ds;
                break;
            }
        }
        if (m->asic.power_off) {
            stop = ARM_STOP_POWER_OFF;
            break;
        }
        if (m->asic.restart && stop == ARM_STOP_BUDGET) {
            stop = ARM_STOP_RESET;
        }
        if (stop == ARM_STOP_RESET) {
            /* [HYP] The phone starts again as from power-on, except that
             * the reset register (0x0C150000) tells what caused it.
             * What the reset keeps: the flash, SDRAM, the on-chip RAM, the
             * memory card, the UEM's clock and battery, the held keys. */
            ng_log(NG_LOG_INFO, "the phone restarts");
            ng_machine_reset(m);
            stop = ARM_STOP_BUDGET;
        }
        if (stop != ARM_STOP_BUDGET || m->cpu.cycles >= end) {
            break;
        }
    }
    ng_fault_advance(m); /* a glitch that has happened leaves the list */
    m->cpu_hz = m->asic.cpu_hz;
    return stop;
}

void ng_machine_set_keys(NgMachine *m, u32 keys)
{
    u32 changed = m->keys ^ keys;
    int k;
    for (k = 0; k < NG_KEY_COUNT; k++) {
        if (changed & NG_KEY_BIT(k)) {
            ng_log(NG_LOG_DEBUG, "key %s %s", ng_key_name((NgKey)k),
                   (keys & NG_KEY_BIT(k)) ? "down" : "up");
        }
    }
    m->keys = keys;
    ng_asic_set_keys(&m->asic, (keys | m->keys_stuck) & ~m->keys_dead);
}

const char *ng_key_name(NgKey k)
{
    static const char *const names[NG_KEY_COUNT] = {
        "up", "down", "left", "right", "select",
        "left softkey", "right softkey", "send", "end", "menu", "C", "edit", "power",
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "#",
        "radio", "music"
    };
    return (unsigned)k < NG_KEY_COUNT ? names[k] : "?";
}

/* Adds up to n samples of p to out. */
static void mix(s16 *out, int n, NgPcm *p)
{
    s16 in[1024];
    int done = 0, k, i;
    do {
        k = ng_pcm_take(p, in, n - done < 1024 ? n - done : 1024);
        for (i = 0; i < k; i++) {
            s32 v = (s32)out[done + i] + in[i];
            out[done + i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768
                                                                 : v);
        }
        done += k;
    } while (k && done < n);
}

/* The cellular DSP's sound and, with the audio DSP's firmware running, its
 * codec's DAC (adsp.c), mixed; silence where there is none. All run in step
 * with the CPU's cycles (the DSPs within a slice of them); their samples are
 * added in the order they come. */
int ng_machine_audio(NgMachine *m, s16 *out, int max)
{
    int n;
    ng_pcm_clock_run(&m->asic.sound, m->cpu.cycles, m->asic.cpu_hz);
    n = ng_pcm_clock_take(&m->asic.sound, max);
    memset(out, 0, (size_t)n * sizeof *out);
    if (m->adsp_running) {
        mix(out, n, &m->adsp.dac);
    }
    if (m->asic.cdsp) {
        mix(out, n, &m->cdsp.pcm);
    }
    return n;
}
