/* ngbootk.dll: kernel side of ngboot. Takes the processor away from Symbian
 * and starts the image; it never returns if that works.
 *
 * It runs in supervisor mode, called by the stub driver's factory function
 * (see device/ngpeek). The image lies in a global chunk: contiguous in
 * virtual memory, scattered over physical pages. Where it has to go is
 * SDRAM that Symbian uses, page tables included, so the last part runs from
 * the on-chip RAM with the MMU off:
 *   1. interrupts off, also at their controller (a kernel may let FIQs in
 *      before it is ready for them, as Linux does), every domain open, DMA
 *      stopped;
 *   2. the code below (ngboot_tramp) is copied to the on-chip RAM and mapped
 *      at its own physical address;
 *   3. it cleans the D-cache, turns MMU and caches off, finds the physical
 *      page of every page of the chunk in the page tables, and sorts the
 *      pages into place by swapping, so no page is lost that is still needed;
 *   4. it jumps to the image as the ARM Linux boot protocol says: r0 = 0,
 *      r1 = all ones, r2 = 0 (the device tree is appended to the kernel).
 *
 * Nothing is written to flash. */
#include "ngboot_shared.h"

typedef unsigned int u32;
typedef volatile unsigned int vu32;

/* The 2 KB repeat from 0x0C004000 to 0x0C007FFF. At +204 to +297 the phone's
 * software keeps what it wants to know after a restart, such as how many came
 * in a row (it switches off after five); from +2A0 the code and the page list
 * end, repeated, at +160 or before. */
#define ONCHIP_VA  0x580042A0u
#define ONCHIP_PA  0x0C0042A0u
#define NOTE_VA    0x58004300u
#define LEVEL1_VA  0x41000000u /* the level 1 table [DEV: docs/HARDWARE.md] */
#define DMA_VA     0x58120300u
#define DMA_STEP   0x40u
#define DMA_COUNT  7u
#define INTC_VA    0x58120100u /* three banks for IRQ, three for FIQ */
#define INTC_STEP  0x40u
#define INTC_COUNT 6u
#define WATCHDOG   (*(volatile unsigned short *)0x58150006u) /* the ASIC's; Symbian writes 0x28 every 2.9 s */
#define SECTION_RW 0x00000C02u                               /* section, domain 0, all may read and write, not cached */

extern const u32 ngboot_tramp[], ngboot_tramp_end[];

/* r0 chunk VA, r1 pages, r2 page table base, r3 load address. Runs at its
 * physical address; the page list is the 16-bit words from ngboot_tramp_end on. */
__asm__(
    ".text\n"
    ".arm\n"
    ".align 2\n"
    ".global ngboot_tramp\n"
    ".global ngboot_tramp_end\n"
    "ngboot_tramp:\n"
    "    mov   r4, #0\n"
    "    mrc   p15, 0, r5, c1, c0, 0\n"
    "    bic   r5, r5, #0x1000\n"        /* I-cache */
    "    bic   r5, r5, #0x000D\n"        /* MMU, D-cache, write buffer */
    "    mcr   p15, 0, r4, c7, c10, 0\n" /* clean the whole D-cache (TI) [DEV] */
    "    mcr   p15, 0, r4, c7, c10, 4\n" /* drain the write buffer */
    "    mcr   p15, 0, r5, c1, c0, 0\n"
    "    nop\n"
    "    nop\n"
    "    nop\n"
    "    mcr   p15, 0, r4, c7, c7, 0\n" /* forget both caches */
    "    mcr   p15, 0, r4, c8, c7, 0\n" /* and both TLBs */
    "    adr   r12, ngboot_tramp_end\n"
    /* the page list */
    "    mov   r5, #0\n"
    "1:  add   r6, r0, r5, lsl #12\n"
    "    mov   r7, r6, lsr #20\n"
    "    ldr   r8, [r2, r7, lsl #2]\n"
    "    and   r9, r8, #3\n"
    "    cmp   r9, #2\n" /* a 1 MB section */
    "    moveq r8, r8, lsr #20\n"
    "    moveq r8, r8, lsl #20\n"
    "    biceq r7, r6, #0xFF000000\n"
    "    biceq r7, r7, #0x00F00000\n"
    "    orreq r8, r8, r7\n"
    "    beq   2f\n"
    "    cmp   r9, #1\n" /* a table of 4 and 64 KB pages */
    "    bne   9f\n"
    "    bic   r8, r8, #0xFF\n"
    "    bic   r8, r8, #0x300\n"
    "    mov   r7, r6, lsr #12\n"
    "    and   r7, r7, #0xFF\n"
    "    ldr   r8, [r8, r7, lsl #2]\n"
    "    and   r9, r8, #3\n"
    "    cmp   r9, #1\n"
    "    moveq r8, r8, lsr #16\n"
    "    moveq r8, r8, lsl #16\n"
    "    andeq r7, r6, #0xF000\n"
    "    orreq r8, r8, r7\n"
    "    beq   2f\n"
    "    cmp   r9, #2\n"
    "    bne   9f\n"
    "2:  mov   r8, r8, lsr #12\n"
    "    mov   r7, r5, lsl #1\n"
    "    strh  r8, [r12, r7]\n"
    "    add   r5, r5, #1\n"
    "    cmp   r5, r1\n"
    "    blo   1b\n"
    /* swap every page into its place; the list has bits 12 to 27 */
    "    mov   r5, #0\n"
    "3:  mov   r7, r5, lsl #1\n"
    "    ldrh  r8, [r12, r7]\n" /* where page r5 is */
    "    mov   r9, r3, lsr #12\n"
    "    add   r9, r9, r5\n" /* where it goes */
    "    cmp   r8, r9\n"
    "    beq   7f\n"
    "    mov   r6, r8, lsl #12\n"
    "    mov   r7, r9, lsl #12\n"
    "    add   r10, r7, #0x1000\n"
    "4:  ldr   r11, [r6]\n"
    "    ldr   lr, [r7]\n"
    "    str   lr, [r6], #4\n"
    "    str   r11, [r7], #4\n"
    "    cmp   r7, r10\n"
    "    blo   4b\n"
    "    add   r6, r5, #1\n" /* whichever page was there is now where r5 was */
    "5:  cmp   r6, r1\n"
    "    bhs   7f\n"
    "    mov   r7, r6, lsl #1\n"
    "    ldrh  r10, [r12, r7]\n"
    "    cmp   r10, r9\n"
    "    strheq r8, [r12, r7]\n"
    "    add   r6, r6, #1\n"
    "    b     5b\n"
    "7:  add   r5, r5, #1\n"
    "    cmp   r5, r1\n"
    "    blo   3b\n"
    "    mov   r5, r3\n"
    "    mov   r0, #0\n"
    "    mvn   r1, #0\n"
    "    mov   r2, #0\n"
    "    mcr   p15, 0, r0, c7, c7, 0\n"
    "    mov   pc, r5\n"
    "9:  b     9b\n" /* not mapped as expected: the watchdog switches off */
    "    .align 2\n"
    "ngboot_tramp_end:\n");

void *ngboot_kernel(const volatile NgBootRequest *req);

/* The key matrix (docs/HARDWARE.md): the columns are port D 0-4 and a GPIO,
 * the rows port E 0-5. With all columns low any key pulls a row down. The
 * keyboard driver leaves them so, or sets them at its next scan. */
#define KEY_DRIVE    (*(volatile unsigned short *)0x58150402u) /* low byte sets, high byte clears */
#define KEY_ROWS     (*(volatile unsigned short *)0x5815040Cu)
#define KEY_GPIO_CLR (*(vu32 *)0x58120C10u)
#define KEY_GPIO_IN  (*(vu32 *)0x58120C14u)
#define KEY_GPIO     (1u << 19)

/* The ASIC's revision: 1081 on an N-Gage QD, 0082 on a NEM-4 [DEV] */
#define CHIP_REVISION (*(volatile unsigned short *)0x5814B000u)
#define IS_QD()       ((CHIP_REVISION & 0xF000u) == 0x1000u)

/* The QD has no key at the GPIO, whose use there is not known. */
static int key_held(int qd)
{
    u32 i, rows = 0x3Fu;

    KEY_DRIVE = 0x1F;
    if (!qd) {
        KEY_GPIO_CLR = KEY_GPIO;
        KEY_GPIO_IN &= ~KEY_GPIO;
    }
    for (i = 0; i < 100u; i++) { /* some 10 us for the lines to settle */
        rows = KEY_ROWS;
    }
    return (rows & 0x3Fu) != 0x3Fu;
}

/* Export 1. Returns NULL (the load then ends with KErrNoMemory) only if it
 * refuses, or if a key is held and the request says not to start then. */
void *ngboot_kernel(const volatile NgBootRequest *req)
{
    vu32 *l1 = (vu32 *)LEVEL1_VA, *to = (vu32 *)ONCHIP_VA;
    u32 chunk = req->chunk, pages = req->pages, note_at = NGBOOT_NOTE_AT(req->flags), ttb, i, cpsr;

    if (req->magic != NGBOOT_SLOT_MAGIC || !pages || pages > NGBOOT_MAX_PAGES || (chunk & (NGBOOT_PAGE - 1u))) {
        return 0;
    }
    if ((req->flags & NGBOOT_QD) && !IS_QD()) {
        return 0;
    }
    if (req->flags & NGBOOT_NOT_IF_KEY) {
        int held;

        __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
        __asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr | 0xC0u));
        held = key_held((req->flags & NGBOOT_QD) != 0);
        __asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr));
        if (held) {
            return 0;
        }
    }
    /* No way back from here. */
    /* Supervisor, IRQ and FIQ off; no stack use follows. The mode before may be
     * another one, with an lr of its own, so nothing may be kept in that. */
    __asm__ volatile("msr cpsr_c, #0xD3" : : : "lr");
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(ttb));
    for (i = 0; i < INTC_COUNT; i++) {
        *(vu32 *)(INTC_VA + i * INTC_STEP + 0x0Cu) = 0xFFFFFFFFu; /* none enabled */
    }
    for (i = 0; i < DMA_COUNT; i++) {
        vu32 *ch = (vu32 *)(DMA_VA + i * DMA_STEP);
        ch[2] = 0; /* stop */
        ch[1] = 0; /* off */
    }
    if (note_at) {
        vu32 *note = (vu32 *)(chunk + note_at);
        for (i = 0; i < NGBOOT_NOTE_WORDS; i++) {
            note[i] = ((vu32 *)NOTE_VA)[i];
        }
    }
    WATCHDOG = 0x28; /* the image has the whole time to take over the feeding */
    for (i = 0; ngboot_tramp + i < ngboot_tramp_end; i++) {
        to[i] = ngboot_tramp[i];
    }
    l1[ONCHIP_PA >> 20] = (ONCHIP_PA & 0xFFF00000u) | SECTION_RW;
    {
        register u32 r0 __asm__("r0") = chunk;
        register u32 r1 __asm__("r1") = pages;
        register u32 r2 __asm__("r2") = ttb & 0xFFFFC000u;
        register u32 r3 __asm__("r3") = NGBOOT_LOAD_PA;
        register u32 r4 __asm__("r4") = ONCHIP_PA;
        register u32 r5 __asm__("r5") = 0;
        __asm__ volatile("mcr p15, 0, r5, c7, c10, 0\n" /* the new entry and the code to memory */
                         "mcr p15, 0, r5, c7, c10, 4\n"
                         "mcr p15, 0, r5, c7, c5, 0\n"
                         "mcr p15, 0, r5, c8, c7, 0\n"
                         "mov pc, r4\n"
                         : : "r"(r0), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
    }
    for (;;) {
    }
}
