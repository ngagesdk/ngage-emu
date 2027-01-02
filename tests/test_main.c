#include "log.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

int g_failures;
int g_checks;

void check_eq(const char *file, int line, const char *name, u32 got, u32 want)
{
    g_checks++;
    if (got != want) {
        g_failures++;
        printf("FAIL %s:%d %s: got %08X, want %08X\n", file, line, name, got, want);
    }
}

void rig_run(TestRig *t, const unsigned char *prog, size_t size)
{
    int steps;
    memset(t, 0, sizeof *t);
    memcpy(t->ram, prog, size);
    ng_bus_init(&t->bus);
    ng_bus_map(&t->bus, "ram", 0, TEST_RAM_SIZE, t->ram, 1, 1, 1);
    arm_init(&t->cpu, &t->bus);
    for (steps = 0; steps < 100000; steps++) {
        ArmStop s = arm_run(&t->cpu, 1);
        if (s != ARM_STOP_BUDGET) {
            printf("FAIL cpu stopped (%d) at %08X\n", (int)s, t->cpu.pc);
            g_failures++;
            return;
        }
        if (t->cpu.next_pc == t->cpu.pc && t->cpu.branched) {
            return; /* b . */
        }
    }
    printf("FAIL program did not finish\n");
    g_failures++;
}

u32 rig_word(TestRig *t, u32 addr)
{
    return ng_rd32le(t->ram + addr);
}

int main(void)
{
    ng_log_set_level(NG_LOG_ERROR);
    test_cpu();
    test_mmu();
    test_mem();
    test_imei();
    test_mmccid();
    test_mmc();
    test_nokiafw();
    test_flash();
    test_simcard();
    test_asic();
    test_c55x();
    test_c5509();
    test_pcm();
    test_cell();
    test_gsm();
    test_gprs();
    test_btmod();
    test_calc();
    test_fatcheck();
    test_pksave();
    test_sis();
    test_nga();
    test_offer();
    test_upnames();
    test_words();
    test_notes();
    test_image();
    test_term();
    test_date();
    test_alarms();
    test_mp3();
    test_small();
    test_gdb();
    test_monitor();
    test_fault();
    test_battery();
    test_model();
    test_jit();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
