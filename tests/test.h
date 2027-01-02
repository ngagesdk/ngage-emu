#ifndef NG_TEST_H
#define NG_TEST_H

#include "arm915t.h"
#include "bus.h"

#define TEST_RAM_SIZE 0x10000u

typedef struct TestRig
{
    NgBus bus;
    ArmCpu cpu;
    u8 ram[TEST_RAM_SIZE];
} TestRig;

extern int g_failures;
extern int g_checks;

/* Loads prog at address 0 and runs until the CPU spins on "b ." */
void rig_run(TestRig *t, const unsigned char *prog, size_t size);
u32 rig_word(TestRig *t, u32 addr);

#define CHECK_EQ(name, got, want) check_eq(__FILE__, __LINE__, name, (u32)(got), (u32)(want))
void check_eq(const char *file, int line, const char *name, u32 got, u32 want);

void test_cpu(void);
void test_monitor(void);
void test_fault(void);
void test_battery(void);
void test_model(void);
void test_gprs(void);
void test_mmu(void);
void test_mem(void);
void test_imei(void);
void test_mmccid(void);
void test_mmc(void);
void test_nokiafw(void);
void test_flash(void);
void test_simcard(void);
void test_asic(void);
void test_c55x(void);
void test_c5509(void);
void test_pcm(void);
void test_cell(void);
void test_gsm(void);
void test_btmod(void);
void test_calc(void);
void test_fatcheck(void);
void test_pksave(void);
void test_sis(void);
void test_nga(void);
void test_offer(void);
void test_upnames(void);
void test_words(void);
void test_notes(void);
void test_image(void);
void test_term(void);
void test_date(void);
void test_alarms(void);
void test_mp3(void);
void test_small(void);
void test_gdb(void);
void test_jit(void);

#endif
