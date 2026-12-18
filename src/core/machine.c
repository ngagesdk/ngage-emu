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

#include <stdlib.h>
#include <string.h>

/* [ROM] Flash: three 8 MB AMD chips at physical 0x00000000, 0x02000000
 * and 0x04000000, the addresses Nokia's firmware files write to (see
 * nokiafw.h); the bootstrap also probes 0x06000000, which has no chip.
 * The Symbian ROM image (linked at 0x50000000) is spread over them: its
 * first 7 MB in the chip at 0, the next 4 MB at 0x02000000 and the rest at
 * 0x04000000; the MMU joins them. The language pack fills the top of the
 * chip at 0x04000000. Wait states are placeholders [CAL]. */
#define FLASH_COST_N 4
#define FLASH_COST_S 2

/* [ROM] RAM: kind-2 region at 0x0A000000, 16 MB, the size of the NEM-4's
 * 128 Mbit SDRAM. The bootstrap probes it with test patterns. */
#define SDRAM_PA     0x0A000000u
#define ENOS_IDLE_PC 0x514AF5C8u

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
 * [HYP] Stand-in until the PMM area is understood or dumped: while C: is
 * still erased, that default reads 105, so the phone's own code formats
 * C: as a phone does after a service format of its user area. */
#define AUX_START_PC     0x516689FCu /* movs r0, #100 (Thumb) */
#define AUX_START_INSN   0x2064u
#define AUX_START_FORMAT 105u
#define CDRIVE_CHIP      1
#define CDRIVE_OFFSET    0x00400000u
#define CDRIVE_SIZE      0x00400000u

static int aux_start_hook(ArmCpu *c, void *ctx)
{
    (void)ctx;
    if (!(c->cpsr & PSR_T)) {
        return 0;
    }
    c->r[0] = AUX_START_FORMAT;
    c->next_pc = c->pc + 2u;
    ng_log(NG_LOG_INFO, "C: is erased: AUX start-up reason %u, so the phone formats C: [HYP]",
           AUX_START_FORMAT);
    return 1;
}

/* Installs the stand-in above when C: is erased and the firmware has the
 * expected instruction there. */
static void cdrive_first_boot(NgMachine *m)
{
    const u8 *c = m->rom + (size_t)CDRIVE_CHIP * NG_FLASH_CHIP_SIZE + CDRIVE_OFFSET;
    const u8 *insn = m->rom + (AUX_START_PC - 0x51400000u);
    u32 i;
    for (i = 0; i < CDRIVE_SIZE; i++) {
        if (c[i] != 0xFF) {
            return;
        }
    }
    if ((u16)(insn[0] | (insn[1] << 8)) != AUX_START_INSN) {
        return;
    }
    m->cpu.fw_hook_pc = AUX_START_PC;
    m->cpu.fw_hook = aux_start_hook;
    m->cpu.fw_hook_ctx = m;
}
#define SDRAM_SIZE   0x01000000u
#define SDRAM_COST_N 4
#define SDRAM_COST_S 1

int ng_machine_init(NgMachine *m, const u8 *flash)
{
    static const char *names[NG_FLASH_CHIPS] = { "flash0", "flash1", "flash2" };
    char err[160];
    int i;
    memset(m, 0, sizeof *m);
    memcpy(m->imei, NG_IMEI_DEFAULT, sizeof m->imei);
    memcpy(m->mmc_cid, ng_cid_default, sizeof m->mmc_cid);
    if (!ng_rom_parse_header(flash, NG_FLASH_CHIP_SIZE, &m->rom_info, err, sizeof err)) {
        ng_log(NG_LOG_ERROR, "flash: %s", err);
        return 0;
    }
    m->rom = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    if (!m->rom) {
        return 0;
    }
    memcpy(m->rom, flash, NG_FLASH_IMAGE_SIZE);

    ng_bus_init(&m->bus);
    m->sdram = (u8 *)calloc(1, SDRAM_SIZE);
    if (!m->sdram) {
        free(m->rom);
        return 0;
    }
    for (i = 0; i < NG_FLASH_CHIPS; i++) {
        ng_flash_map(&m->flash[i], &m->bus, names[i], (u32)i * NG_FLASH_CHIP_STRIDE,
                     m->rom + (size_t)i * NG_FLASH_CHIP_SIZE, NG_FLASH_CHIP_SIZE,
                     FLASH_COST_N, FLASH_COST_S);
    }
    ng_bus_map(&m->bus, "sdram", SDRAM_PA, SDRAM_SIZE, m->sdram, 1, SDRAM_COST_N, SDRAM_COST_S);

    arm_init(&m->cpu, &m->bus);
    /* [ROM] ENOS's idle loop (0x514AF5C8-0x514AF620) reads +14 of the
     * interrupt controller's three IRQ and three FIQ banks until one has
     * something pending. Its passes are counted instead of run while
     * nothing is (arm920t.c: the skip is exact, so this only says where
     * to look for it). */
    m->cpu.idle_pc = ENOS_IDLE_PC;
    ng_asic_init(&m->asic, &m->bus, &m->cpu);
    for (i = 0; i < NG_FLASH_CHIPS; i++) {
        ng_flash_set_clock(&m->flash[i], &m->cpu.cycles, &m->asic.cpu_hz);
    }
    m->asic.lcd_fb = m->framebuffer;
    m->asic.lcd_pixels = NG_LCD_W * NG_LCD_H;
    cdrive_first_boot(m);
    ng_machine_reset(m);
    return 1;
}

void ng_machine_free(NgMachine *m)
{
    int i;
    for (i = 0; i < NG_FLASH_CHIPS; i++) {
        ng_flash_free(&m->flash[i]);
    }
    ng_adsp_free(&m->adsp);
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
    for (i = 0; i < NG_FLASH_CHIPS; i++) {
        ng_flash_reset(&m->flash[i]);
    }
    m->cpu_hz = NG_SYSCLK_HZ;
    m->adsp_running = 0;
    memset(m->framebuffer, 0, sizeof m->framebuffer);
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
        m->adsp_running = 0;
        return ARM_STOP_UNSUPPORTED;
    }
    return ARM_STOP_NONE;
}

ArmStop ng_machine_run(NgMachine *m, u64 cycles)
{
    /* The CPU runs up to the next timer event at most, then the timers
     * catch up (and may raise an interrupt) before it goes on. */
    u64 end = m->cpu.cycles + cycles;
    ArmStop stop;
    m->asic.adsp_real = (u8)(m->adsp_real != 0);
    for (;;) {
        u64 next = ng_asic_next_event(&m->asic), now = m->cpu.cycles;
        u64 until = next < end ? next : end;
        if (m->adsp_running) {
            u64 cap = now + (u64)m->asic.cpu_hz / 1000000u * ADSP_SLICE_US;
            until = until < cap ? until : cap;
        }
        stop = arm_run(&m->cpu, until > now ? until - now : 1);
        ng_asic_advance(&m->asic, m->cpu.cycles);
        if (m->adsp_real) {
            ArmStop ds = adsp_follow(m);
            if (ds != ARM_STOP_NONE) {
                stop = ds;
                break;
            }
        }
        if (stop != ARM_STOP_BUDGET || m->cpu.cycles >= end) {
            break;
        }
    }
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
    ng_asic_set_keys(&m->asic, keys);
}

const char *ng_key_name(NgKey k)
{
    static const char *const names[NG_KEY_COUNT] = {
        "up", "down", "left", "right", "select",
        "left softkey", "right softkey", "send", "end", "menu", "C", "edit", "power",
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "#"
    };
    return (unsigned)k < NG_KEY_COUNT ? names[k] : "?";
}

/* The key tones (asic.c) and, with the audio DSP's firmware running, its
 * codec's DAC (adsp.c), mixed. Both run in step with the CPU's cycles
 * (the DSP within a slice of them); the DAC's samples are added to the
 * tones' in the order they come. */
int ng_machine_audio(NgMachine *m, s16 *out, int max)
{
    s16 dac[1024];
    int n, done = 0;
    ng_tone_run(&m->asic.tone, m->cpu.cycles, m->asic.cpu_hz);
    n = ng_tone_take(&m->asic.tone, out, max);
    while (m->adsp_running && done < n) {
        int want = n - done < 1024 ? n - done : 1024, k, i;
        k = ng_adsp_audio(&m->adsp, dac, want);
        for (i = 0; i < k; i++) {
            s32 v = (s32)out[done + i] + dac[i];
            out[done + i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768
                                                                 : v);
        }
        done += k;
        if (k < want) {
            break;
        }
    }
    return n;
}
