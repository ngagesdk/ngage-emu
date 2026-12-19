/* Tests for the ASIC's pins and the audio DSP stand-in (asic.c). */
#include "arm920t.h"
#include "asic.h"
#include "bus.h"
#include "test.h"

static NgBus a_bus;
static ArmCpu a_cpu;
static NgAsic a_asic;

#define SBUS      0x0C150420u
#define GPIO_IN   0x0C120C04u
#define GPIO_DIR  0x0C120C14u
#define PIN_USB   0x00000200u /* pin 9 */
#define UEM_ADSP  0x30u       /* UEM register 0x10 on the SBUS */
#define ADSP_RUNS 0x0020u
#define TIMER0    0x0C120A00u
#define DPLL_CPU  0x0C149000u

/* adspctrl.ldd takes GPIO pin 9 high for a USB cable: adspserver.exe then
 * tells the system one is attached, which shows the USB icon and keeps the
 * memory card unmounted. With no cable it stays low, also while the audio
 * DSP runs and after it has said it started. */
static void test_dpll_clock_transition(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    CHECK_EQ("dpll reset clock", a_asic.cpu_hz, 26000000u);

    ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
    CHECK_EQ("dpll stock clock", a_asic.cpu_hz, 104000000u);
    CHECK_EQ("dpll reports locked", ng_bus_read(&a_bus, DPLL_CPU, 2, NULL) & 1u, 1u);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2970u, 2, NULL);
    CHECK_EQ("dpll Pulse 117 MHz", a_asic.cpu_hz, 117000000u);

    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, TIMER0 + 0x04, 2, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x18, 26000, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x10, 26000, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 5 * 0x20 + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 5 * 0x20 + 0x10, 100000, 4, NULL);
    a_cpu.cycles = 13000;
    ng_bus_write(&a_bus, DPLL_CPU, 0x2A70u, 2, NULL);

    CHECK_EQ("dpll Pulse 130 MHz", a_asic.cpu_hz, 130000000u);
    CHECK_EQ("dpll transition accounted at old rate", a_asic.timer[0].counter, 13000u);
    CHECK_EQ("slow timer phase rebased", (u32)a_asic.timer[5].frac, 49920000u);
    CHECK_EQ("frame phase rebased", (u32)a_asic.frame_frac, 49920000u);
    CHECK_EQ("timer event retains wall-clock phase", ng_asic_next_event(&a_asic), 78000u);
}

static void test_usb_pin(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, GPIO_DIR, PIN_USB, 4, NULL);
    CHECK_EQ("usb: no cable", ng_bus_read(&a_bus, GPIO_IN, 4, NULL) & PIN_USB, 0);

    ng_bus_write(&a_bus, SBUS + 0x00, 15, 2, NULL); /* 16 bits */
    ng_bus_write(&a_bus, SBUS + 0x02, UEM_ADSP, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, ADSP_RUNS, 2, NULL);
    CHECK_EQ("usb: audio DSP runs", a_asic.adsp_on, 1);
    a_cpu.cycles += 2000000000u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("usb: the stand-in has started", a_asic.adsp_boot_at == 0 && a_asic.adsp_out_len > 0, 1);
    CHECK_EQ("usb: still no cable", ng_bus_read(&a_bus, GPIO_IN, 4, NULL) & PIN_USB, 0);
}

void test_asic(void)
{
    test_dpll_clock_transition();
    test_usb_pin();
}
