/* nglockstep: runs the whole phone twice, side by side, once with the plain
 * interpreter and once with a faster engine, and compares the two after
 * every slice. A slice ends after the same cycle in both, so any difference
 * in a result or in a single cycle shows at the end of the slice it
 * happened in. With --time it runs one engine alone and tells its speed.
 *
 * Needs the installed firmware (FLASH.BIN, and ADSP.USB if wanted), so it is
 * a tool and not one of the tests ctest runs. */
#include "log.h"
#include "machine.h"
#include "tasks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_PRESSES 64
#define PRESS_HOLD  10400000u /* 100 ms at 104 MHz */

typedef struct Press
{
    u64 at;
    int key;
} Press;

static Press presses[MAX_PRESSES];
static int npresses;

static NgTaskTimes times; /* --tasks: the faster engine's, or the only one's */

static FILE *open_file(const char *path, const char *mode)
{
#ifdef _MSC_VER
    FILE *f;
    return fopen_s(&f, path, mode) ? NULL : f;
#else
    return fopen(path, mode);
#endif
}

static u8 *read_file(const char *path, size_t *size)
{
    FILE *f = open_file(path, "rb");
    long n;
    u8 *data = NULL;
    if (!f) {
        return NULL;
    }
    if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) > 0 && !fseek(f, 0, SEEK_SET)) {
        data = (u8 *)malloc((size_t)n);
        if (data && fread(data, 1, (size_t)n, f) != (size_t)n) {
            free(data);
            data = NULL;
        }
        *size = (size_t)n;
    }
    fclose(f);
    return data;
}

static u64 hash(u64 h, const void *data, size_t n)
{
    const u8 *p = (const u8 *)data;
    size_t i;
    for (i = 0; i + 8u <= n; i += 8u) {
        u64 v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) {
        h = (h ^ p[i]) * 0x100000001B3ull;
    }
    return h;
}

/* Everything of the machine that software can see. */
static u64 machine_hash(const NgMachine *m)
{
    u64 h = 1;
    h = hash(h, m->cpu.r, 15 * sizeof m->cpu.r[0]);
    h = hash(h, &m->cpu.next_pc, sizeof m->cpu.next_pc);
    h = hash(h, &m->cpu.cpsr, sizeof m->cpu.cpsr);
    h = hash(h, &m->cpu.cycles, sizeof m->cpu.cycles);
    h = hash(h, m->sdram, 0x01000000u);
    h = hash(h, m->cpu.mem.ddata, sizeof m->cpu.mem.ddata);
    h = hash(h, m->framebuffer, sizeof m->framebuffer);
    if (m->adsp.ram) {
        h = hash(h, m->adsp.ram, C55X_RAM_WORDS * sizeof m->adsp.ram[0]);
        h = hash(h, m->adsp.cpu.mmr, sizeof m->adsp.cpu.mmr);
        h = hash(h, &m->adsp.cpu.cycles, sizeof m->adsp.cpu.cycles);
        h = hash(h, &m->adsp.dac_words, sizeof m->adsp.dac_words);
    }
    return hash(h, m->rom, NG_FLASH_IMAGE_SIZE);
}

static NgMachine *make(const u8 *flash, const u8 *adsp, size_t adsp_size, ArmEngine engine)
{
    NgMachine *m = (NgMachine *)calloc(1, sizeof *m);
    if (!m || !ng_machine_init(m, flash)) {
        free(m);
        return NULL;
    }
    m->asic.rtc_start = 1000000000u; /* the same clock in every run */
    if (!arm_set_engine(&m->cpu, engine)) {
        fprintf(stderr, "no JIT here: the interpreter runs\n");
    }
    if (adsp && !ng_adsp_load(&m->adsp, adsp, adsp_size)) {
        ng_machine_free(m);
        free(m);
        return NULL;
    }
    m->adsp_real = adsp != NULL;
    return m;
}

static u32 keys_at(u64 now)
{
    u32 keys = 0;
    int k;
    for (k = 0; k < npresses; k++) {
        if (now >= presses[k].at && now < presses[k].at + PRESS_HOLD) {
            keys |= NG_KEY_BIT(presses[k].key);
        }
    }
    return keys;
}

static ArmStop slice(NgMachine *m, u64 n)
{
    s16 sound[2048];
    u32 keys = keys_at(m->cpu.cycles);
    ArmStop s;
    if (keys != m->keys) {
        ng_machine_set_keys(m, keys);
    }
    s = ng_machine_run(m, n);
    while (ng_machine_audio(m, sound, 2048) == 2048) {
    }
    return s;
}

static u64 pending(u64 at, u64 now) { return at > now ? at - now : 0; }

/* For how long yet a load at next_pc loses a cycle to the store before it. */
static u64 store_before(const ArmCpu *c)
{
    return c->next_pc - c->st_pc == ((c->cpsr & PSR_T) ? 2u : 4u) ? pending(c->st_end + 9u, c->cycles) : 0u;
}

static int differ(const char *what, u64 a, u64 b)
{
    if (a != b) {
        printf("  %s: %llX and %llX\n", what, (unsigned long long)a, (unsigned long long)b);
        return 1;
    }
    return 0;
}

/* Compares the processors, memory timing included. */
static int compare_cpu(const ArmCpu *a, const ArmCpu *b)
{
    int bad = 0, i;
    char name[16];
    for (i = 0; i < 15; i++) {
        snprintf(name, sizeof name, "r%d", i);
        bad |= differ(name, a->r[i], b->r[i]);
        snprintf(name, sizeof name, "ready%d", i);
        bad |= differ(name, pending(a->reg_ready[i], a->cycles), pending(b->reg_ready[i], b->cycles));
    }
    bad |= differ("next pc", a->next_pc, b->next_pc);
    bad |= differ("cpsr", a->cpsr, b->cpsr);
    bad |= differ("spsr", a->spsr, b->spsr);
    bad |= differ("cycles", a->cycles, b->cycles);
    bad |= differ("interrupt lines", (u64)(a->irq_line * 2 + a->fiq_line), (u64)(b->irq_line * 2 + b->fiq_line));
    bad |= differ("write buffer", pending(a->mem.wb_last, a->cycles), pending(b->mem.wb_last, b->cycles));
    bad |= differ("peripheral bus", pending(a->mem.io_free, a->cycles), pending(b->mem.io_free, b->cycles));
    bad |= differ("dirty lines", (u64)a->mem.dirty, (u64)b->mem.dirty);
    bad |= differ("store before", store_before(a), store_before(b));
    return bad;
}

static int compare_mem(const ArmCpu *a, const ArmCpu *b)
{
    int bad = 0;
    bad |= memcmp(a->mem.dtag, b->mem.dtag, sizeof a->mem.dtag) != 0;
    bad |= (memcmp(a->mem.itag, b->mem.itag, sizeof a->mem.itag) != 0) << 1;
    bad |= (memcmp(a->mem.idata, b->mem.idata, sizeof a->mem.idata) != 0) << 2;
    bad |= (memcmp(a->mem.row, b->mem.row, sizeof a->mem.row) != 0) << 3;
    bad |= (memcmp(a->mem.ddata, b->mem.ddata, sizeof a->mem.ddata) != 0) << 5;
    bad |= (memcmp(a->mem.dpa, b->mem.dpa, sizeof a->mem.dpa) != 0) << 6;
    bad |= (memcmp(&a->cp15, &b->cp15, sizeof a->cp15) != 0) << 4;
    if (bad) {
        printf("  caches, SDRAM rows or CP15 differ (%X)\n", (unsigned)bad);
    }
    return bad;
}

static u32 rng = 0x12345678u;

static u32 random32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static void usage(void)
{
    fprintf(stderr, "nglockstep FLASH.BIN [options]\n"
                    "  --adsp FILE     run the audio DSP's firmware too\n"
                    "  --cycles N      stop after N cycles (default 2000000000)\n"
                    "  --from N        compare from cycle N on (default 0)\n"
                    "  --slice N       slices of 1 to N cycles, at random (default 20000)\n"
                    "  --press C KEY   hold the key with that number (keys.h) for 100 ms from C\n"
                    "  --engine NAME   interpreter or jit (default)\n"
                    "  --tasks         count the threads' CPU time meanwhile (tasks.h), in the\n"
                    "                  second phone only, or in the one of --time\n"
                    "  --time          run alone, print the speed and the state's hash\n"
                    "  --screen FILE   write the screen as a PPM file at the end\n");
}

static void save_screen(const NgMachine *m, const char *path)
{
    FILE *f = open_file(path, "wb");
    int i;
    if (!f) {
        return;
    }
    fprintf(f, "P6 %d %d 15\n", NG_LCD_W, NG_LCD_H);
    for (i = 0; i < NG_LCD_W * NG_LCD_H; i++) {
        const u16 p = m->framebuffer[i];
        const int deep = m->model->lcd_bits == 16; /* RGB565 */
        fputc((p >> (deep ? 12 : 8)) & 15, f);
        fputc((p >> (deep ? 7 : 4)) & 15, f);
        fputc((p >> (deep ? 1 : 0)) & 15, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *flash_path = NULL, *adsp_path = NULL, *screen = NULL;
    u64 cycles = 2000000000u, from = 0, max_slice = 20000, checked = 0;
    int i, alone = 0, code = 0, count = 0;
    size_t size = 0, adsp_size = 0;
    u8 *flash, *adsp = NULL;
    NgMachine *a, *b = NULL;
    ArmEngine engine = ARM_ENGINE_JIT;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--adsp") && i + 1 < argc) {
            adsp_path = argv[++i];
        } else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) {
            cycles = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--from") && i + 1 < argc) {
            from = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--slice") && i + 1 < argc) {
            max_slice = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--press") && i + 2 < argc && npresses < MAX_PRESSES) {
            presses[npresses].at = strtoull(argv[++i], NULL, 0);
            presses[npresses++].key = (int)strtoul(argv[++i], NULL, 0) % NG_KEY_COUNT;
        } else if (!strcmp(argv[i], "--engine") && i + 1 < argc) {
            i++;
            engine = !strcmp(argv[i], "interpreter") ? ARM_ENGINE_INTERPRETER : ARM_ENGINE_JIT;
        } else if (!strcmp(argv[i], "--tasks")) {
            count = 1;
        } else if (!strcmp(argv[i], "--time")) {
            alone = 1;
        } else if (!strcmp(argv[i], "--screen") && i + 1 < argc) {
            screen = argv[++i];
        } else if (argv[i][0] != '-' && !flash_path) {
            flash_path = argv[i];
        } else {
            usage();
            return 1;
        }
    }
    flash = flash_path ? read_file(flash_path, &size) : NULL;
    if (!flash || size != NG_FLASH_IMAGE_SIZE || max_slice == 0) {
        usage();
        return 1;
    }
    if (adsp_path) {
        NgAdspInfo info;
        char err[160];
        adsp = read_file(adsp_path, &adsp_size);
        if (!adsp || !ng_adsp_check(adsp, adsp_size, &info, err, (int)sizeof err)) {
            fprintf(stderr, "%s: %s\n", adsp_path, adsp ? err : "cannot be read");
            free(adsp);
            free(flash);
            return 1;
        }
    }
    ng_log_set_level(NG_LOG_ERROR);
    a = make(flash, adsp, adsp_size, alone ? engine : ARM_ENGINE_INTERPRETER);
    if (!alone) {
        b = make(flash, adsp, adsp_size, engine);
    }
    if (!a || (!alone && !b)) {
        fprintf(stderr, "cannot make the machine\n");
        return 1;
    }
    if (alone) {
        clock_t t = clock(), last = t;
        u64 mark = 0;
        while (a->cpu.cycles < cycles && slice(a, 1000000u) == ARM_STOP_BUDGET) {
            if (count) {
                ng_task_times_start(&times, &a->cpu);
            }
            if (a->cpu.cycles - mark >= 500000000u) {
                clock_t now = clock();
                printf("%6llu M cycles: %.2f s for the last %llu M (idle so far %llu M)\n",
                       (unsigned long long)(a->cpu.cycles / 1000000u), (double)(now - last) / CLOCKS_PER_SEC,
                       (unsigned long long)((a->cpu.cycles - mark) / 1000000u),
                       (unsigned long long)(a->cpu.idle_skipped / 1000000u));
                fflush(stdout);
                mark = a->cpu.cycles;
                last = now;
            }
        }
        printf("%.2f s, pc %08X, state %016llX\n", (double)(clock() - t) / CLOCKS_PER_SEC, (unsigned)a->cpu.next_pc,
               (unsigned long long)machine_hash(a));
    } else {
        u64 mark = 0;
        while (a->cpu.cycles < cycles) {
            u64 at = a->cpu.cycles, n = at >= from ? 1u + random32() % max_slice : from - at < 1000000u ? from - at
                                                                                                        : 1000000u;
            ArmStop sa = slice(a, n), sb = slice(b, n);
            int bad = compare_cpu(&a->cpu, &b->cpu) | differ("stop", (u64)sa, (u64)sb);
            if (a->cpu.cycles - mark >= 1000000u) {
                mark = a->cpu.cycles;
                if (count) {
                    ng_task_times_start(&times, &b->cpu);
                }
                bad |= compare_mem(&a->cpu, &b->cpu);
                if (++checked % 100u == 0) {
                    bad |= differ("memory, flash or screen", machine_hash(a), machine_hash(b));
                }
            }
            if (bad) {
                printf("different after the slice of %llu cycles from cycle %llu\n", (unsigned long long)n,
                       (unsigned long long)at);
                code = 1;
                break;
            }
            if (sa != ARM_STOP_BUDGET) {
                break;
            }
        }
        if (!code && differ("memory, flash or screen", machine_hash(a), machine_hash(b))) {
            code = 1;
        }
        printf("%s up to cycle %llu, pc %08X\n", code ? "DIFFERENT" : "the same", (unsigned long long)a->cpu.cycles,
               (unsigned)a->cpu.next_pc);
    }
    if (adsp) {
        printf("the audio DSP ran %llu M cycles and sent %llu words to its DAC\n",
               (unsigned long long)(a->adsp.cpu.cycles / 1000000u), (unsigned long long)a->adsp.dac_words);
    }
    if (count) {
        static NgTasks tasks;
        u64 all = 0;
        ng_tasks_read(alone ? &a->cpu : &b->cpu, &tasks, &times);
        for (i = 0; i < tasks.n; i++) {
            all += tasks.task[i].cycles;
            if (tasks.task[i].cycles * 200u >= tasks.cycles && tasks.cycles) {
                printf("  %5.1f %%  %s\n", (double)tasks.task[i].cycles * 100.0 / (double)tasks.cycles, tasks.task[i].name);
            }
        }
        printf("counted %llu of %llu M cycles for threads that still exist\n", (unsigned long long)(all / 1000000u),
               (unsigned long long)(tasks.cycles / 1000000u));
    }
    if (screen) {
        save_screen(a, screen);
    }
    ng_machine_free(a);
    free(a);
    if (b) {
        ng_machine_free(b);
        free(b);
    }
    free(flash);
    free(adsp);
    return code;
}
