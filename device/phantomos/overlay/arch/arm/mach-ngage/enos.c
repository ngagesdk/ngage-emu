// SPDX-License-Identifier: GPL-2.0
/*
 * ENOS, Nokia's phone software, beside Linux: docs/LINUX.md in ngage-emu.
 *
 * ENOS is an extension of the Symbian kernel in the phone's flash. It has a
 * scheduler of its own, for which everything it interrupts is its idle task;
 * here that is Linux. This maps what ENOS knows by address, puts functions of
 * our own behind the imports that need a Symbian kernel, and starts it.
 *
 * ENOS's tasks run on top of whatever they interrupted, at any time. So
 * nothing called from there may take a lock of Linux's or sleep.
 */
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq_work.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/sched.h>
#include <linux/string.h>

#include <asm/cacheflush.h>
#include <asm/mach/map.h>
#include <asm/pgalloc.h>
#include <asm/proc-fns.h>
#include <asm/ptrace.h>
#include <asm/tlbflush.h>

#include "enos.h"
#include "notes.h"
#include "sound.h"

/* Firmware V4.03 */
#define ENOS_ENTRY     0x5149d284
#define ENOS_HEADER    0x5149d220
#define ENOS_UID       0x1000afaf
#define ENOS_DATA_ROM  0x51711138
#define ENOS_DATA      0x80006ef0
#define ENOS_DATA_SIZE 0x5790
#define SOUND_GONE     0x8000b0a4
#define ENOS_BSS_SIZE  0xc27a8

/* ENOS's bytes in the on-chip RAM (0x514C1E90, 0x514C21D0, 0x514C59C0) */
#define START_COUNT ((void __iomem *)0x58004200)
#define START_STATE ((void __iomem *)0x58004206)
#define START_VALID ((void __iomem *)0x5800420c)

#define RAM_PHYS   0x0af00000 /* the last MB */
#define RAM_VIRT   0x80000000
#define PAGES      (RAM_VIRT + 0xf8000) /* six pages of pointers, two of code */
#define PAGES_PHYS (RAM_PHYS + 0xf8000)
#define COPY       (RAM_VIRT + 0xe8000) /* of its settings, see store_write() */
#define COPY_PHYS  (RAM_PHYS + 0xe8000)
#define STORE_SIZE 0x10000

/*
 * ENOS shows the flash at address 0 while it calls the chip's boot ROM, by way
 * of Symbian's page tables. These three pages stand in for them; tools/edit.py
 * has Linux show the flash there for good. ENOS reads through null pointers,
 * too.
 */
#define TABLES         (RAM_VIRT + 0xe5000)
#define TABLES_PHYS    (RAM_PHYS + 0xe5000)
#define SYM_DIRECTORY  0x41000000
#define SYM_TABLE_INFO 0x41080000
#define SYM_TABLES     0x42000000

/* The exports of kernel and user library, as ENOS and as other drivers see them */
#define ENOS_KERNEL    0x5146e018
#define ROM_KERNEL     0x50347f48
#define ENOS_ALLOC     0x51470544 /* User::Alloc */
#define ENOS_NEW       0x51471d70 /* CBase's operator new: cleared */
#define ROM_NEW        0x503cc430
#define ENOS_NEW_PLAIN 0x51471c3c /* operator new */
#define ENOS_FREE      0x51471c38 /* operator delete */
#define ENOS_DELETE    0x51471870 /* CBase's destructor */
#define ENOS_LOCALE    0x51471aac /* TLocale's constructor */
#define ENOS_TRAP      0x514716a8 /* TTrap::Trap */
#define ENOS_UNTRAP    0x514716e8 /* TTrap::UnTrap */

/* Variables of the Symbian kernel that its own code in the flash uses */
#define KERN_VARIANT    (*(void **)0x8000038c)
#define KERN_HOOK_ENTER (*(void (**)(void))0x80005e78)
#define KERN_HOOK_LEAVE (*(int (**)(void))0x80005e7c)
#define KERN_HOOK_SCHED (*(int (**)(void))0x80005e80)

#define FLASH(virt, end, phys) \
	{ virt, __phys_to_pfn(phys), (end) - (virt), MT_MEMORY_RWX }

static struct map_desc enos_map[] __initdata = {
	/* What is in the flash, with eight pages of it from RAM */
	FLASH(0x50000000, 0x50010000, 0),
	FLASH(0x50010000, 0x50100000, 0x510000),
	FLASH(0x50100000, 0x50180000, 0x600000), /* in parts, for page tables: */
	FLASH(0x50180000, 0x50280000, 0x680000), /* 2 MB cannot be half sections */
	FLASH(0x50280000, 0x50300000, 0x780000),
	FLASH(0x50300000, 0x50347000, 0x300000),
	FLASH(0x50347000, 0x50349000, PAGES_PHYS),
	FLASH(0x50349000, 0x503cc000, 0x349000),
	FLASH(0x503cc000, 0x503cd000, PAGES_PHYS + 0x2000),
	FLASH(0x503cd000, 0x50700000, 0x3cd000),
	FLASH(0x50700000, 0x50b00000, 0x02000000), /* only for Symbian's programs, */
	FLASH(0x50b00000, 0x51300000, 0x04000000), /* see rom_for_programs() */
	FLASH(0x51400000, 0x5146e000, 0),
	FLASH(0x5146e000, 0x5146f000, PAGES_PHYS + 0x3000),
	FLASH(0x5146f000, 0x51470000, 0x6f000),
	FLASH(0x51470000, 0x51472000, PAGES_PHYS + 0x4000),
	FLASH(0x51472000, 0x514bd000, 0x72000),
	FLASH(0x514be000, 0x514c1000, 0xbe000),
	FLASH(0x514c3000, 0x5167e000, 0xc3000),
	FLASH(0x5167e000, 0x51680000, PAGES_PHYS + 0x6000),
	FLASH(0x51680000, 0x51900000, 0x280000),
	FLASH(RAM_VIRT, RAM_VIRT + 0x100000, RAM_PHYS),
	FLASH(SYM_DIRECTORY, SYM_DIRECTORY + 0x1000, TABLES_PHYS),
	FLASH(SYM_TABLE_INFO, SYM_TABLE_INFO + 0x1000, TABLES_PHYS + 0x1000),
	FLASH(SYM_TABLES, SYM_TABLES + 0x1000, TABLES_PHYS + 0x2000),
	{ 0x58000000, __phys_to_pfn(0x0c000000), 0x200000, MT_DEVICE },
	{ 0x58200000, __phys_to_pfn(0x0d000000), 0x1000000, MT_DEVICE }, /* DSP */
	{ 0x59200000, __phys_to_pfn(0x02400000), 0x600000, MT_DEVICE },  /* the second flash chip */
	FLASH(0x59800000, 0x59e00000, 0x02400000),
	FLASH(0x5a0f0000, 0x5a100000, COPY_PHYS), /* STORE */
	{ 0x59e00000, __phys_to_pfn(0x08000000), 0x1000, MT_DEVICE },
};

static bool running;

/*
 * Symbian's programs (device/phantomos/symbian/epoc.c in ngage-emu) use the
 * libraries in the flash, at their addresses there. Those are the kernel's
 * here, so it lets every program read them. The page of euser.dll with the
 * kernel calls is a copy, in which each one goes to ROM_CALL in the program,
 * with its number in r12.
 * This does not need ENOS and works with every firmware that has its libraries
 * where V4.03 has them, give or take: the calls are found by what they are, one
 * SWI after the other, 229 of them in V4.03. Nothing else has more than 8.
 */
#define ROM_CALL    0x003f0000
#define ROM_FIRST   0x50349000 /* where to look, all of it in single pages */
#define ROM_PAGES   0x50400000
#define ROM_LAST    0x51300000
#define CALLS_LEAST 200
#define CALLS_MOST  ((PAGE_SIZE - 32) / 16) /* that STUBS has room for */
#define STUBS       0x51a00000 /* not in the same 2 MB as sections */
static u32 rom_pages[6][PAGE_SIZE / 4] __page_aligned_bss;

/*
 * The pages with the routines by which ENOS restarts the phone and switches it
 * off, and with the one that would write its log: see enos_restart()
 */
#define RESTART_PAGE 0x514c1000
#define RESTART      0x514c1138
#define SWITCH_OFF   0x514c214c
#define LOG_PAGE     0x514bd000
#define LOG          0x514bd538

static void __init rom_readable(u32 at, u32 end)
{
	while (at < end) {
		pmd_t *pmd = pmd_off_k(at);

		if (at & SECTION_SIZE)
			pmd++;
		if ((pmd_val(*pmd) & PMD_TYPE_MASK) == PMD_TYPE_SECT) {
			*pmd = __pmd((pmd_val(*pmd) & ~PMD_SECT_AP_WRITE) | PMD_SECT_AP_READ);
			flush_pmd_entry(pmd);
			at += SECTION_SIZE;
		} else {
			pte_t *pte = pte_offset_kernel(pmd_off_k(at), at);

			set_pte_ext(pte, __pte(pte_val(*pte) | L_PTE_USER | L_PTE_RDONLY), 0);
			at += PAGE_SIZE;
		}
	}
}

static void __init rom_map(void)
{
	struct map_desc pages[] = {
		FLASH(STUBS, STUBS + PAGE_SIZE, __pa(rom_pages[1])),
		FLASH(RESTART_PAGE, RESTART_PAGE + 2 * PAGE_SIZE, __pa(rom_pages[2])),
		FLASH(LOG_PAGE, LOG_PAGE + PAGE_SIZE, __pa(rom_pages[4])),
	};

	iotable_init(pages, ARRAY_SIZE(pages));
	rom_readable(0x50000000, 0x50001000);
	rom_readable(0x50300000, ROM_LAST);
	rom_readable(STUBS, STUBS + PAGE_SIZE);
}

/* Drivers in the flash call "new" by way of this pointer, and so do programs. */
static u32 __init rom_new(u32 programs, void *function)
{
	u32 *stub = &rom_pages[1][PAGE_SIZE / 4 - 8];

	stub[0] = 0xe10fc000;  /* mrs r12, cpsr */
	stub[1] = 0xe31c000f;  /* tst r12, #15: user mode? */
	stub[2] = 0x059fc008;  /* ldreq r12, programs */
	stub[3] = 0x012fff1c;  /* bxeq r12 */
	stub[4] = 0xe59ff004;  /* ldr pc, function */
	stub[6] = programs;
	stub[7] = (u32)function;
	return STUBS + PAGE_SIZE - 32;
}

/* Another page of memory at an address in the ROM */
static void __init rom_page(u32 at, const u32 *page)
{
	pte_t *pte = pte_offset_kernel(pmd_off_k(at), at);

	set_pte_ext(pte, __pte((pte_val(*pte) & ~PAGE_MASK) | __pa(page)), 0);
}

static bool __init is_call(const u32 *at)
{
	return *at >> 24 == 0xef;
}

static bool calls_found;

static void __init rom_for_programs(void)
{
	const u32 *rom = (const u32 *)ROM_FIRST, *end = (const u32 *)ROM_PAGES, *first, *last;
	u32 *stub = rom_pages[1], page, i, n;

	for (;; rom = last) {
		while (rom < end && !is_call(rom))
			rom += CALLS_LEAST / 2;
		if (rom >= end) {
			pr_err("enos: no kernel calls in the flash, so no Symbian programs\n");
			return;
		}
		for (first = rom; first > (const u32 *)ROM_FIRST && is_call(first - 1); first--)
			;
		for (last = rom + 1; last < end && is_call(last); last++)
			;
		n = last - first;
		if (n >= CALLS_LEAST && n <= CALLS_MOST)
			break;
	}
	page = (u32)first & PAGE_MASK;
	memcpy(rom_pages[0], (const void *)page, PAGE_SIZE);
	memcpy(rom_pages[5], (const void *)(page + PAGE_SIZE), PAGE_SIZE);
	for (i = 0; i < n; i++, stub += 4) {
		u32 from = (u32)(first + i), to = STUBS + i * 16;
		u32 *copy = rom_pages[from >= page + PAGE_SIZE ? 5 : 0] + offset_in_page(from) / 4;

		stub[0] = 0xe59fc000; /* ldr r12, the number */
		stub[1] = 0xe59ff000; /* ldr pc, ROM_CALL */
		stub[2] = *copy & 0xffffff;
		stub[3] = ROM_CALL;
		*copy = 0xea000000 | ((to - from - 8) >> 2 & 0xffffff);
	}
	flush_cache_all();
	rom_page(page, rom_pages[0]);
	if ((u32)(last - 1) >= page + PAGE_SIZE)
		rom_page(page + PAGE_SIZE, rom_pages[5]);
	local_flush_tlb_all();
	calls_found = true;
	pr_info("enos: %u kernel calls at %08x\n", n, (u32)first);
}

/*
 * On Symbian the kernel's page with the vectors is at address 0, twice, and any
 * program may read it. Worms World Party does, through null pointers, and goes on
 * with what it finds. A program gets it there by writing to this parameter; the
 * others keep the start of the flash, which only the kernel can read. ENOS needs
 * that one for its call of the chip's ROM, and puts it there itself, for that
 * time: enos_tables() gives it the program's own page table for this.
 * That page is 0x50321000 in V4.03, and begins with seven times the same instruction.
 */
#define VECTORS_FIRST 0x50310000
#define VECTORS_LAST  0x50340000
#define VECTORS       0xe59ff028 /* ldr pc, [pc, #40] */
#define PROGRAM_TABLE (SYM_TABLES + PAGE_SIZE)

static phys_addr_t program_table; /* the processor's one, for the first MB */
static unsigned long vectors_pfn;

static void __init vectors_find(void)
{
	u32 at, i;

	for (at = VECTORS_FIRST; at < VECTORS_LAST; at += PAGE_SIZE) {
		for (i = 0; i < 7 && ((const u32 *)at)[i] == VECTORS; i++)
			;
		if (i == 7) {
			vectors_pfn = __phys_to_pfn(at - 0x50000000);
			return;
		}
	}
	pr_warn("enos: no page for address 0 in the flash\n");
}

static int symbian_set(const char *text, const struct kernel_param *kp)
{
	const pgprot_t prot = __pgprot(L_PTE_PRESENT | L_PTE_YOUNG | L_PTE_USER | L_PTE_RDONLY | L_PTE_MT_UNCACHED);
	const pgprot_t kernel = __pgprot(L_PTE_PRESENT | L_PTE_YOUNG | L_PTE_DIRTY | L_PTE_XN | L_PTE_MT_UNCACHED);
	pmd_t *pmd = pmd_off(current->mm, 0);
	pte_t *pte = pte_offset_kernel(pmd, 0);
	phys_addr_t table = __pa(pte) + PTE_HWTABLE_OFF;
	unsigned long flags;

	if (!calls_found)
		return -ENODEV;
	if (!vectors_pfn)
		return 0;
	local_irq_save(flags);
	set_pte_ext(pte, pfn_pte(vectors_pfn, prot), 0);
	set_pte_ext(pte + 1, pfn_pte(vectors_pfn, prot), 0);
	set_pte_ext(pte_offset_kernel(pmd_off_k(PROGRAM_TABLE), PROGRAM_TABLE),
	            pfn_pte(__phys_to_pfn(table), kernel), 0);
	program_table = table;
	flush_cache_all(); /* the flash may be in there */
	local_flush_tlb_all();
	local_irq_restore(flags);
	return 0;
}

static const struct kernel_param_ops symbian_ops = { .set = symbian_set };
module_param_cb(symbian, &symbian_ops, NULL, 0200);

/* Before a task of ENOS's runs, with interrupts off: which table is number.. */
static void enos_tables(void)
{
	u32 table = pmd_val(*(pmd_t *)cpu_get_pgd()) & ~0x3ff, number = 0;

	if (program_table && table == program_table)
		number = (PROGRAM_TABLE - SYM_TABLES + offset_in_page(table)) >> 10;
	((u16 *)SYM_TABLE_INFO)[1] = number;
}

void __init enos_map_io(void)
{
	pmd_t *to = pmd_off_k(0x0c000000), *from = pmd_off_k(0x58000000);

	iotable_init(enos_map, ARRAY_SIZE(enos_map));
	rom_map();
	/*
	 * The routines in the chip's ROM that ENOS calls take some registers at
	 * their physical address (0x0c14c02a [DEV]); Symbian has them there, too.
	 * For the kernel only, like the others; pgd_alloc copies it.
	 */
	to[0] = from[0];
	to[1] = from[1];
	flush_pmd_entry(to);
}

void __init enos_reserve(void)
{
	memblock_remove(RAM_PHYS, 0x100000);
}

/* Imports that nobody has written yet, and faults */

asmlinkage u32 enos_missing(u32 *r, u32 what, u32 lr)
{
	pr_warn("enos: missing %s %u: %08x %08x %08x %08x from %08x\n",
	        what >> 16 ? "method of object" : "import", what & 0xffff ?: what >> 16,
	        r[0], r[1], r[2], r[3], lr);
	return 0;
}

static void enos_fault(const u32 *category, u32 reason)
{
	u32 length = min(category[0] & 0xfffffff, 80u);
	const u16 *text;
	char name[81] = "";
	u32 i;

	/* The top 4 bits say where a Symbian descriptor has its text. */
	switch (category[0] >> 28) {
	case 0:
		text = (const u16 *)&category[1];
		break;
	case 1:
		text = (const u16 *)category[1];
		break;
	case 2:
		text = (const u16 *)category[2];
		break;
	default:
		text = (const u16 *)&category[2];
		break;
	}
	for (i = 0; i < length; i++)
		name[i] = text[i];
	local_irq_disable();
	panic("enos: %s: %u", name, reason);
}

/* The DSP: +2 runs it (bit 0), +4 stops it; its clock and its PLL; what opens
 * its memory to us, and its first word of what ENOS loads. */
#define DSP_START      ((void __iomem *)0x58150002)
#define DSP_STOP       ((void __iomem *)0x58150004)
#define DSP_CLOCK_ON   ((void __iomem *)0x58120008)
#define DSP_CLOCK      0x1000
#define DSP_PLL        ((void __iomem *)0x58148000)
#define DSP_PLL_SET    0x2492
#define DSP_PLL_LOCKED 1
#define DSP_OPEN       ((void __iomem *)0x5814b002) /* 2 here, then 0x2a to the next */
#define DSP_PROGRAM    ((void __iomem *)0x58030100)
#define DSP_EVENTS     ((void __iomem *)0x58150100)

static u16 dsp_opened; /* what its memory kept in dsp_stop() */

/*
 * Did it get its program? +14B004 says how far its loader got: 0x5911 is before
 * its first read from the flash, 0x5980 at the end.
 */
static void dsp_report(void)
{
	u16 open = readw(DSP_OPEN + 2), pll = readw(DSP_PLL);

	writew(2, DSP_OPEN);
	writew(0x2a, DSP_OPEN + 2);
	panic("24 %04x %04x %04x %04x", pll, open, dsp_opened, readw(DSP_PROGRAM));
}

/*
 * ENOS wants to restart the phone. Its routine does not come back, and nothing
 * would tell why; the panic leaves a note (uem.c) and restarts, too.
 */
static void enos_restart(u32 reason)
{
	local_irq_disable();
	/*
	 * 24: the parts of ENOS in this mask have not started in time; 1 is the
	 * DSP. The note has room for 31 characters.
	 */
	if ((reason & 0xff) == 24 && *(u8 *)0x8001df52 == 1)
		dsp_report();
	panic("restart %u %08lx %02x", reason & 0xff,
	      (unsigned long)__builtin_return_address(0), *(u8 *)0x8001df52);
}

static void enos_switch_off(u32 how)
{
	local_irq_disable();
	/* the state it was to start in, whether that was valid, and two more, see enos_start() */
	panic("off %u %08lx %02x%02x%02x%02x%02x", how & 0xff,
	      (unsigned long)__builtin_return_address(0), *(u8 *)0x8000ceb5,
	      readb(START_STATE), readb(START_VALID), readb(START_VALID - 4),
	      readb(START_VALID + 2));
}

/* What ENOS would log. The message that asks to switch the phone off or to restart it: */
#define LOG_REQUEST 0xd000d  /* data: its byte 9 */

static void enos_log(u32 size, u32 what, const u8 *data)
{
	if (what == LOG_REQUEST && (*data == 5 || *data == 6)) {
		local_irq_disable();
		panic("off %*phN", 13, data - 9);
	}
}

/* ENOS's Thumb function at this address, in a copy of its page, becomes ours */
static void __init enos_replace(u32 *copy, u32 at, void *function)
{
	copy += (at & ~PAGE_MASK) / 4;
	copy[0] = 0x46c04778;  /* bx pc; nop */
	copy[1] = 0xe51ff004;  /* ldr pc, the next word */
	copy[2] = (u32)function;
}

/* Memory */

/*
 * Memory for ENOS's few objects: what is left of its MB. The first block that
 * is large enough is taken.
 */
#define HEAP 0x800cf000
struct block {
	u32 size; /* with this header */
	u32 used;
};

static void *enos_alloc(u32 size)
{
	struct block *b, *n;
	unsigned long flags;
	void *result = NULL;

	size = ALIGN(size, 8) + sizeof(*b);
	local_irq_save(flags);
	for (b = (void *)HEAP; (u32)b < TABLES; b = (void *)b + b->size) {
		if (b->used)
			continue;
		while ((u32)(n = (void *)b + b->size) < TABLES && !n->used)
			b->size += n->size;
		if (b->size < size)
			continue;
		if (b->size > size) {
			n = (void *)b + size;
			n->size = b->size - size;
			n->used = 0;
			b->size = size;
		}
		b->used = 1;
		result = b + 1;
		memset(result, 0, size - sizeof(*b));
		break;
	}
	local_irq_restore(flags);
	return result;
}

static void enos_free(void *p)
{
	if (p)
		((struct block *)p - 1)->used = 0;
}

/* CBase's destructor. Bit 0: free the memory, too. */
static void enos_delete(void *p, u32 flags)
{
	if (flags & 1)
		enos_free(p);
}

struct hw_chunk { /* the kernel's DPlatChunkHw, as far as ENOS has it */
	u32 base[5];
	u32 phys;
	u32 virt;
	u32 size;
};

/*
 * The one thing ENOS maps this way is where it keeps its settings, at the end
 * of the first flash chip. The address matters: ENOS looks a block up in a
 * table with an index past its end, finds the address of a register there, and
 * goes on as it should only if the block is above that (0x58004428).
 */
#define STORE      0x5a0f0000
#define STORE_PHYS 0x007f0000

static void enos_chunk_new(struct hw_chunk *c, u32 phys, u32 size, u32 attributes)
{
	c->phys = phys;
	c->size = size;
	c->virt = phys - STORE_PHYS + STORE;
	if (phys < STORE_PHYS || phys + size > STORE_PHYS + STORE_SIZE)
		panic("enos: no mapping for %08x+%x", phys, size);
}

/*
 * ENOS writes its settings now and then. Under Linux they go to a copy in RAM,
 * which is gone after a restart: the flash stays as Symbian left it, whatever
 * happens here. These functions take the place of the ones that write to it.
 */
static u32 store_write(u32 chip, u16 *to, const u16 *from, u16 count)
{
	if ((u32)to < STORE || (u32)(to + count) > STORE + STORE_SIZE) {
		pr_warn("enos: %u words for the flash at %px\n", count, to);
		return 0;
	}
	while (count--)
		*to++ &= *from++; /* as the flash does: from 1 to 0 only */
	return 0;
}

static u32 store_erase(u32 chip, u16 *at)
{
	if ((u32)at < STORE || (u32)at >= STORE + STORE_SIZE)
		pr_warn("enos: erases the flash at %px\n", at);
	else
		memset((void *)((u32)at & ~0x3fff), 0xff, 0x4000); /* a sector */
	return 0;
}

static u32 store_lock(void)
{
	return 0;
}

/*
 * Sets a PLL and waits until it has locked. The DSP's does not while the DSP
 * sleeps, as Symbian leaves it: a phone reads 0x2492 there before and after
 * [DEV], which is what ENOS sets. After power-on the DSP runs at this point.
 */
static void pll_set(u16 __iomem *pll, u32 factor, u32 divider)
{
	int us;

	writew(0x2000, pll);
	udelay(5);
	writew(0x2010 | (factor & 0x1f) << 7 | (divider & 3) << 5, pll);
	for (us = 0; us < 1000 && !(readw(pll) & 1); us++)
		udelay(1);
	if (us == 1000)
		pr_info("enos: the PLL at %px has not locked, %04x\n", pll, readw(pll));
}

/* Those for each kind of flash; ENOS takes them by what the chip answers. */
static const struct {
	u32 at;
	void *function;
} store_functions[] __initconst = {
	{ 0x5167eb74, store_write },
	{ 0x5167ec78, store_erase },
	{ 0x5167edd8, store_lock },
	{ 0x5167ee6c, store_write },
	{ 0x5167ef28, store_erase },
	{ 0x5167f064, store_lock },
	{ 0x5167f094, store_write },
	{ 0x5167f1c4, store_erase },
	{ 0x5167f2f0, store_write },
	{ 0x5167f4a8, store_erase },
	{ 0x5167f688, store_write },
	{ 0x5167f768, store_erase },
	{ 0x5167f82c, store_erase },
	{ 0x5167f92c, store_lock },
	{ 0x5167f9f0, pll_set }, /* also from this page */
};

#define STORE_CODE 0x5167e000

/*
 * Symbian's offline profile is a setting of ENOS's: number 1 of group 0x32, whose
 * second byte is 1 then. With it ENOS reads the SIM card but never listens for
 * a network. Linux has no such profile, so the copy says 0.
 */
static void __init store_online(u8 *store)
{
	/* valid, group, number, 0, 0x55, three free bytes */
	static const u8 head[] __initconst = { 0xf4, 0x32, 0x01, 0, 0x55, 0xff, 0xff, 0xff };
	int i;

	for (i = 0; i + 14 <= STORE_SIZE; i++)
		if (!memcmp(store + i, head, sizeof(head)) && store[i + 13] == 1) {
			store[i + 13] = 0;
			pr_info("enos: Symbian was offline\n");
		}
}

static void __init store_start(void)
{
	void __iomem *settings = ioremap(STORE_PHYS, STORE_SIZE);
	u32 *p;
	int i;

	if (!settings)
		panic("enos: no memory for its settings");
	memcpy_fromio((void *)COPY, settings, STORE_SIZE);
	iounmap(settings);
	store_online((u8 *)COPY);
	for (i = 0; i < ARRAY_SIZE(store_functions); i++) {
		p = (void *)PAGES + 0x6000 + store_functions[i].at - STORE_CODE;
		p[0] = 0x46c04778; /* Thumb: bx pc, nop */
		p[1] = 0xe51ff004; /* ARM: ldr pc, the next word */
		p[2] = (u32)store_functions[i].function;
	}
}

/* Interrupts: FIQ sources are 0 up, IRQ sources 93 up, as the kernel has it */

#define INTC      0x58120100
#define FIQ_BANKS 0xc0
#define ID_IRQ    93
#define IDS       (ID_IRQ + 96)

struct enos_int { /* the kernel's TInterrupt */
	u32 id;
	u32 enabled;
	u32 shared;
	struct enos_int *next;
	u32 *vtable;
};

static struct enos_int *handlers[IDS];
u32 enos_irqs[3]; /* the sources that are ENOS's, for irq.c */

static u32 source(u32 id)
{
	return id >= ID_IRQ ? id - ID_IRQ : id;
}

struct enos_name { /* a Symbian text descriptor */
	u32 length; /* and its kind in the top 4 bits */
	const char *text;
};

static int enos_id(const struct enos_name *name)
{
	static const struct {
		const char *name;
		int id;
	} ids[] = {
		{ "FiqCTSI_FIQ", 26 },  /* groups 0 and 1 */
		{ "IrqTimer4", ID_IRQ + 4 },
		{ "IrqCTSI_IRQ", ID_IRQ + 25 }, /* groups 2 to 6 */
		{ "IrqGPIO8High", ID_IRQ + 46 },
		{ "IrqGPIO11Low", ID_IRQ + 51 },
		{ "IrqGPIO11High", ID_IRQ + 52 },
	};
	u32 length = name->length & 0xfffffff;
	int i;

	for (i = 0; i < ARRAY_SIZE(ids); i++)
		if (strlen(ids[i].name) == length && !memcmp(ids[i].name, name->text, length))
			return ids[i].id;
	return -1;
}

static int enos_bind(struct enos_int *i, const struct enos_name *name)
{
	int id = enos_id(name);
	unsigned long flags;

	pr_info("enos: interrupt %.*s is %d\n", name->length & 0xff, name->text, id);
	if (id < 0)
		return -1;
	local_irq_save(flags);
	i->id = id;
	i->enabled = 0;
	i->next = handlers[id];
	handlers[id] = i;
	enos_irqs[source(id) / 32] |= BIT(source(id) % 32);
	local_irq_restore(flags);
	return 0;
}

static void enos_enable(struct enos_int *i)
{
	u32 s = source(i->id);

	i->enabled = 1;
	/* FIQ sources come as IRQs here */
	writel(BIT(s % 32), (void __iomem *)(INTC + s / 32 * 0x40 + 0x08));
}

static void enos_disable(struct enos_int *i)
{
	u32 s = source(i->id);

	i->enabled = 0;
	writel(BIT(s % 32), (void __iomem *)(INTC + s / 32 * 0x40 + 0x0c));
}

/* From irq.c, with interrupts off */
void enos_irq(u32 s)
{
	struct enos_int *i;
	u32 id;

	for (id = s; id < IDS; id += ID_IRQ)
		for (i = handlers[id]; i; i = i->next)
			if (i->enabled)
				enos_in_mode((void *)i->vtable[2], i, id < ID_IRQ ? FIQ_MODE : IRQ_MODE);
}

/*
 * On a phone ENOS may wait for something that does not come, and Linux gets no
 * further: then the phone would stand still until the UEM's watchdog switches
 * it off. This says where that is instead, and restarts.
 */
#define PATIENCE 8 /* seconds */

static time64_t deadline; /* 0: ENOS does not run */

static void enos_alive(struct timer_list *t)
{
	deadline = ktime_get_seconds() + PATIENCE;
	mod_timer(t, jiffies + HZ);
}
static DEFINE_TIMER(alive, enos_alive);

static void enos_check(u32 pc, u32 lr, u32 cpsr)
{
	if (deadline && ktime_get_seconds() > deadline) {
		deadline = 0;
		panic("enos %08x %08x %02x", pc, lr, cpsr & 0xff);
	}
}

void enos_irq_enter(struct pt_regs *regs)
{
	enos_check(regs->ARM_pc, regs->ARM_lr, regs->ARM_cpsr);
	if (running)
		enos_in_mode(KERN_HOOK_ENTER, NULL, IRQ_MODE);
}

/*
 * What ENOS's idle loop asks before the 26 MHz clock goes off, with interrupts
 * off: counts of those who forbid any sleep and a deep one, its drivers, and
 * whether its next timer and the radio's next time to listen are far enough.
 */
#define NO_SLEEP      (*(volatile u8 *)0x800ca1b0)
#define NO_DEEP_SLEEP (*(volatile u8 *)0x800ca1b4)
#define DRIVERS_SLEEP ((u32 (*)(void))0x514bd011)
#define TIME_TO_SLEEP ((u32 (*)(void))0x514add90)

bool enos_may_sleep(void)
{
	return running && !NO_SLEEP && !NO_DEEP_SLEEP && (DRIVERS_SLEEP() & 0xff) == 1 && TIME_TO_SLEEP();
}

static void enos_calls(void);

/* From the end of every interrupt, on the stack it came on (entry-armv.S) */
asmlinkage void enos_irq_leave(void)
{
	static bool inside; /* what was interrupted is a task of ENOS's */

	enos_calls();
	if (!running || enos_in_mode(KERN_HOOK_LEAVE, NULL, IRQ_MODE) != 1)
		return;
	enos_tables();
	if (inside) {
		/* Comes back when ENOS goes on with that task, maybe much later. */
		KERN_HOOK_SCHED();
		local_irq_disable();
		return;
	}
	/*
	 * Linux's softirqs would run with interrupts on, and ENOS could start
	 * another task on top of them. They wait until it has nothing to do.
	 */
	inside = true;
	__local_bh_disable_ip(_THIS_IP_, SOFTIRQ_DISABLE_OFFSET);
	KERN_HOOK_SCHED();
	local_irq_disable();
	_local_bh_enable();
	inside = false;
	enos_calls();
	if (!in_interrupt() && local_softirq_pending())
		do_softirq();
}

/* Calls that Symbian's kernel makes for ENOS from a thread */

struct enos_dfc {
	struct enos_dfc *next, *prev;
	void (*call)(void *);
	void *arg;
};

static struct enos_dfc *dfcs, **dfcs_end = &dfcs;

static void enos_run_dfcs(struct kthread_work *w)
{
	struct enos_dfc *d;
	unsigned long flags;

	for (;;) {
		local_irq_save(flags);
		d = dfcs;
		if (d) {
			dfcs = d->prev;  /* ours goes by prev */
			if (!dfcs)
				dfcs_end = &dfcs;
			d->next = NULL;
		}
		local_irq_restore(flags);
		if (!d)
			break;
		preempt_disable();
		d->call(d->arg);
		preempt_enable();
	}
}
static DEFINE_KTHREAD_WORK(dfc_work, enos_run_dfcs);

/*
 * At the end of an interrupt, where most of them come from: the irq_work below
 * waits for the next tick, but the DSP wants its next samples within 4 ms. A
 * thread that comes before all programs: in a work queue it was later than that
 * for one block of 16 while a game ran, and each time there was a gap.
 */
struct kthread_worker *enos_worker;

static void enos_calls(void)
{
	if (dfcs && enos_worker)
		kthread_queue_work(enos_worker, &dfc_work);
}

static int __init enos_worker_init(void)
{
	struct kthread_worker *w = kthread_run_worker(0, "enos");

	if (IS_ERR(w))
		return PTR_ERR(w);
	sched_set_fifo(w->task);
	enos_worker = w;
	enos_calls(); /* what there is from before */
	return 0;
}
core_initcall(enos_worker_init);

static void enos_kick_dfcs(struct irq_work *w)
{
	enos_calls();
}
static DEFINE_IRQ_WORK(dfc_kick, enos_kick_dfcs);

static void enos_queue(struct enos_dfc *d)
{
	unsigned long flags;

	local_irq_save(flags);
	if (!d->next) {
		d->next = d;
		d->prev = NULL;
		*dfcs_end = d;
		dfcs_end = &d->prev;
		irq_work_queue(&dfc_kick);
	}
	local_irq_restore(flags);
}

/* Nothing here leaves, so there is nothing to catch. */
static int enos_trap(void *trap, int *result)
{
	*result = 0;
	return 0;
}

static void enos_untrap(void)
{
}

static void enos_wait(void)
{
	udelay(2);
	if (irqs_disabled())
		enos_check((u32)__builtin_return_address(0), 0, 0);
}

/* The object that Arch::Variant returns: a list of drivers */

#define VARIANT_ADD     (0xfc / 4)
#define VARIANT_GET     (0x100 / 4)
#define VARIANT_ONE     (0xc4 / 4) /* asked once at the start, 1 on the phone */
#define VARIANT_STATE   (0xd0 / 4)
#define VARIANT_VERSION (0x10c / 4) /* 4, 4, 4 on the phone */
#define VARIANT_CLOCK   (0x104 / 4)
#define VARIANT_NOTE    (0x128 / 4)
#define VARIANT_PRODUCT (0x138 / 4)
#define VARIANT_FLASH   (0x118 / 4) /* the start of the flash, for its commands */

#define METHODS 96
#define OBJECTS 9
struct enos_object {
	u32 *vtable;
	void *driver[OBJECTS];
};

extern u32 enos_method_stubs[], enos_import_stubs[];

static u32 vtables[2][METHODS];
static struct enos_object variant = { vtables[0] };
static struct enos_object other = { vtables[1] };

/* Symbian's driver for the bus to the UEM works as it is, from the flash. */
#define BUS_NEW   0x50381d98 /* its constructor */
#define BUS_START 0x50381e5c
static u32 bus[0x210 / 4];
/*
 * Its copies of the UEM's registers that cannot be read, in the on-chip RAM.
 * ngboot's list of pages goes over them when the image is larger than 1.7 MB,
 * and ENOS would write that to the UEM. They start as the phone's bootstrap
 * leaves them. Without bits 3 and 5 of UEM 0x1B the SIM card has no supply.
 */
#define BUS_COPIES      ((void __iomem *)0x58004720)
#define BUS_COPIES_SIZE 0x28
#define BUS_COPY(n)     (BUS_COPIES + (n) * 2)

static u32 variant_add(struct enos_object *o, u32 n, void *driver)
{
	pr_info("enos: driver %u is %px\n", n, driver);
	if (n >= OBJECTS || o->driver[n])
		return 0;
	o->driver[n] = driver;
	return 1;
}

static void *variant_get(struct enos_object *o, u32 n)
{
	return n < OBJECTS ? o->driver[n] : NULL;
}

static u32 variant_one(void)
{
	return 1;
}

/*
 * The state ENOS is to start in: it makes 1 of 0 here, 3 of 1 and so on
 * (0x514c235c). After a restart it switches the phone off unless this gives
 * the one its start before had, and Symbian's was that.
 */
static u32 variant_state(void)
{
	static const u8 before[] = { 1, 0, 4, 1, 5, 6 };
	u8 state = readb(START_STATE);

	return state < ARRAY_SIZE(before) ? before[state] : 1;
}

static void __iomem *flash;

static void __iomem *variant_flash(void)
{
	return flash;
}

static u32 *variant_version(u32 *result)
{
	result[0] = result[1] = result[2] = 4;
	return result;
}

/* What the phone is, as text descriptors: name, name in 16 bits, type, firmware */
static const u32 product[] = { 0x101f8c19, 0x50418bcc, 0x50418b98, 0x50418be0, 0x50418b70 };

static const u32 *variant_product(void)
{
	return product;
}

/* The kernel notes a number of ENOS's, for a driver that is not here. */
static void variant_note(void)
{
}

/*
 * Driver 1 is told something once while ENOS starts (0x514a4d64): the number 1
 * and the addresses of three times 8 bytes. Nothing comes of it here.
 */
#define OTHER_TOLD (0x20 / 4)

static void other_told(void)
{
}

/*
 * The settings of Symbian's language. ENOS takes the seconds to universal time
 * from them when it asks for the time (0x514a50f4), and the library's own
 * constructor makes a kernel call. Linux has no time zone here.
 */
static u32 *enos_locale(u32 *settings)
{
	settings[0] = 0; /* the country */
	settings[1] = 0; /* the seconds */
	return settings;
}

/* Start */

static const struct {
	u32 number;
	void *function;
} own[] __initconst = {
	{ 7, enos_queue },
	{ 29, enos_bind },
	{ 30, enos_bind },
	{ 64, enos_complete },
	{ 84, enos_disable },
	{ 103, enos_chunk_new },
	{ 112, enos_enable },
	{ 144, enos_thread_max_length },
	{ 262, enos_fault },
	{ 474, enos_wait },
	{ 478, enos_thread_write },
	{ 479, enos_thread_write_number },
	{ 480, enos_thread_write_number },
};

/* These have no replacement yet. */
static const u16 missing[] __initconst = { 8, 261, 434, 459 };

/* The kernel counts here who needs which clock. All of them run anyway. */
static void variant_clock(void *this, u32 clock, u32 on)
{
}

static void __init import(int n, void *function)
{
	((void **)ENOS_KERNEL)[n - 1] = function;
	((void **)ROM_KERNEL)[n - 1] = function;
}

/*
 * The DSP. Symbian has started it, and it sleeps most of the time, without a
 * clock. Writing its start bit to +4 stops it, and ENOS can start it as after
 * power-on. But ENOS copies the DSP's loader before it sets the DSP's clock,
 * and without that the memory keeps nothing.
 */
#define EVENTS_PENDING(g) ((void __iomem *)(0x581500b8 + (g) * 2))

static void __init dsp_stop(void)
{
	int i;

	writew(1, DSP_STOP);
	writel(DSP_CLOCK, DSP_CLOCK_ON);
	writew(DSP_PLL_SET, DSP_PLL);
	for (i = 0; i < 1000 && !(readw(DSP_PLL) & DSP_PLL_LOCKED); i++)
		udelay(10);
	writew(2, DSP_OPEN);
	writew(0x2a, DSP_OPEN + 2);
	writew(0x5afe, DSP_PROGRAM);
	dsp_opened = readw(DSP_PROGRAM);
	pr_info("enos: the DSP is stopped, %04x %04x %04x\n", readw(DSP_START),
	        readw(DSP_PLL), dsp_opened);
	/* What Symbian has not seen to yet is not for ENOS. */
	for (i = 0; i < 2; i++)
		writew(0xffff, EVENTS_PENDING(i));
	writew(0xffff, DSP_EVENTS);
}

/*
 * What its start does to pins that are not its own. The driver for the bus
 * leaves only two bits of the pins' configuration, without which the rocker's
 * lines are not seen most of the time, and ENOS switches the card's supply off,
 * and the light.
 * On Symbian the drivers of those start later. Here the card's does, too
 * (mmc.c).
 */
#define PINS_SET    ((void __iomem *)0x58150202) /* GENIO 0-15, write ones */
#define PINS_CONFIG ((void __iomem *)0x5815021a)
#define CARD_SUPPLY BIT(12)

static int __init enos_start(void)
{
	u16 pins = readw(PINS_CONFIG);
	static const u32 pages[] __initconst = { 0x347000, 0x348000, 0x3cc000, 0x6e000, 0x70000, 0x71000,
	                                         0x27e000, 0x27f000 };
	const u32 *header = (const u32 *)ENOS_HEADER;
	unsigned long flags;
	void __iomem *rom;
	int i, k;

	/* Symbian's programs need three of these pages, too, with any firmware. */
	for (i = 0; i < ARRAY_SIZE(pages); i++) {
		rom = ioremap(pages[i], PAGE_SIZE);
		if (!rom)
			return -ENOMEM;
		memcpy_fromio((void *)PAGES + i * PAGE_SIZE, rom, PAGE_SIZE);
		iounmap(rom);
	}
	flush_cache_all();
	rom_for_programs();
	vectors_find();
	if (header[1] != ENOS_UID || header[4] != ENOS_ENTRY) {
		pr_err("enos: not V4.03, so no telephone and no sound\n");
		return -ENODEV;
	}
	memset((void *)RAM_VIRT, 0, PAGES - RAM_VIRT);
	((struct block *)HEAP)->size = TABLES - HEAP;
	*(u32 *)SYM_DIRECTORY = 1; /* a page table, number 0 */
	for (i = 0; i < ARRAY_SIZE(missing); i++)
		import(missing[i], &enos_import_stubs[2 * missing[i]]);
	for (i = 0; i < ARRAY_SIZE(own); i++)
		import(own[i].number, own[i].function);
	*(void **)ENOS_ALLOC = enos_alloc;
	*(void **)ENOS_NEW = enos_alloc;
	*(void **)ENOS_NEW_PLAIN = enos_alloc;
	*(void **)ENOS_FREE = enos_free;
	*(void **)ENOS_DELETE = enos_delete;
	*(void **)ENOS_LOCALE = enos_locale;
	*(void **)ENOS_TRAP = enos_trap;
	*(void **)ENOS_UNTRAP = enos_untrap;
	rom = ioremap(LOG_PAGE - 0x51400000, 6 * PAGE_SIZE);
	if (!rom)
		return -ENOMEM;
	memcpy_fromio(rom_pages[4], rom, PAGE_SIZE);
	memcpy_fromio(rom_pages[2], rom + RESTART_PAGE - LOG_PAGE, 2 * PAGE_SIZE);
	iounmap(rom);
	enos_replace(rom_pages[2], RESTART, enos_restart);
	enos_replace(rom_pages[3], SWITCH_OFF, enos_switch_off);
	enos_replace(rom_pages[4], LOG, enos_log);
	*(u32 *)ROM_NEW = rom_new(*(u32 *)ROM_NEW, enos_alloc);
	dsp_stop();
	store_start();
	/* The pages were written at another address than they are read at. */
	flush_cache_all();
	for (k = 0; k < 2; k++)
		for (i = 0; i < METHODS; i++)
			vtables[k][i] = (u32)&enos_method_stubs[2 * (k * METHODS + i)];
	vtables[0][VARIANT_ADD] = (u32)variant_add;
	vtables[0][VARIANT_GET] = (u32)variant_get;
	vtables[0][VARIANT_ONE] = (u32)variant_one;
	vtables[0][VARIANT_CLOCK] = (u32)variant_clock;
	vtables[0][VARIANT_NOTE] = (u32)variant_note;
	vtables[0][VARIANT_PRODUCT] = (u32)variant_product;
	vtables[0][VARIANT_STATE] = (u32)variant_state;
	flash = ioremap(0, 0x10000);
	vtables[0][VARIANT_FLASH] = (u32)variant_flash;
	vtables[0][VARIANT_VERSION] = (u32)variant_version;
	vtables[1][OTHER_TOLD] = (u32)other_told;
	variant.driver[1] = &other;
	KERN_VARIANT = &variant;

	memcpy((void *)ENOS_DATA, (void *)ENOS_DATA_ROM, ENOS_DATA_SIZE);
	/*
	 * Its Audio_sos_proxy.c keeps what it has for Symbian's sound driver and
	 * tries again every 10 ms until that has opened its channel, so the first
	 * message would end all deep sleep. This says that the driver was there and
	 * has gone: ENOS then drops them.
	 */
	*(volatile u8 *)SOUND_GONE = 1;
	flush_cache_all();
	memset_io(BUS_COPIES, 0, BUS_COPIES_SIZE);
	writew(0x0f, BUS_COPY(7)); /* UEM 0x0f */
	writew(0x04, BUS_COPY(8)); /* UEM 0x10 */
	writew(0x28, BUS_COPY(16)); /* UEM 0x1b */
	((void *(*)(void *))BUS_NEW)(bus);
	variant.driver[0] = bus;
	((void (*)(void *))BUS_START)(bus);
	writew(pins, PINS_CONFIG);
	/*
	 * After a restart ENOS takes the state it is to start in from the on-chip
	 * RAM, where its last start after power-on put it, but only once: Symbian's
	 * start was that. Without it ENOS switches the phone off, and also at the
	 * fourth start in a row. Getting here is good enough to count anew.
	 */
	pr_info("enos: starting, state %u, valid %u, count %u\n", readb(START_STATE),
	        readb(START_VALID), readb(START_COUNT));
	writeb(1, START_VALID);
	writeb(0, START_COUNT);
	deadline = ktime_get_seconds() + PATIENCE;
	i = ((int (*)(int))ENOS_ENTRY)(-1);
	writew(CARD_SUPPLY, PINS_SET);
	ngage_light_again();
	pr_info("enos: started, %d; hooks %px %px %px\n", i, KERN_HOOK_ENTER,
	        KERN_HOOK_LEAVE, KERN_HOOK_SCHED);
	local_irq_save(flags);
	running = KERN_HOOK_ENTER && KERN_HOOK_LEAVE && KERN_HOOK_SCHED;
	mod_timer(&alive, jiffies + 1);
	local_irq_restore(flags);
	i = sound_init(enos_worker);
	return i ? i : enos_phonet_init();
}
late_initcall(enos_start);
