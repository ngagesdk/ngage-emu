"""Hooks the N-Gage into a kernel tree: edit.py <tree>. Does nothing twice."""
import sys

CLEAN = """	/*
	 * The N-Gage's ARM915T picks the way by bit 31. A line at a time, as
	 * Symbian does it: TI's operation for the whole cache (c7, c10, 0)
	 * and an invalidation after it lost data on a phone when interrupts
	 * were waiting, though they were off.
	 */
	mov	r3, #(CACHE_DENTRIES - 1) << 4
2:	mcr	p15, 0, r3, c7, c14, 2		@ clean+invalidate D index
	orr	r2x, r3, #1 << 31
	mcr	p15, 0, r2x, c7, c14, 2
	subs	r3, r3, #1 << 4
	bcs	2b				@ entries 255 to 0
"""


def edit(path, changes):
    with open(path) as f:
        s = before = f.read()
    for old, new in changes:
        if new in s:
            continue
        if s.count(old) != 1:
            sys.exit("%s: %r found %d times" % (path, old, s.count(old)))
        s = s.replace(old, new)
    if s != before:
        with open(path, "w") as f:
            f.write(s)


# The module has no Bluetooth Low Energy. Its pairing (smp.c) is the only one to need the
# kernel's elliptic curves, ciphers and random numbers.
t = sys.argv[1] + "/net/bluetooth/"
edit(t + "Makefile", [("bluetooth-y := af_bluetooth.o hci_core.o hci_conn.o hci_event.o mgmt.o \\\n	hci_sock.o hci_sysfs.o l2cap_core.o l2cap_sock.o smp.o lib.o \\\n	ecdh_helper.o mgmt_util.o",
                       "bluetooth-$(CONFIG_BT_LE) += smp.o ecdh_helper.o\nifndef CONFIG_BT_LE # NGAGE\nbluetooth-y += smp-none.o\nendif\n"
                       "bluetooth-y += af_bluetooth.o hci_core.o hci_conn.o hci_event.o mgmt.o \\\n	hci_sock.o hci_sysfs.o l2cap_core.o l2cap_sock.o lib.o \\\n	mgmt_util.o")])
edit(t + "Kconfig", [("	select CRYPTO\n	select CRYPTO_SKCIPHER\n	select CRYPTO_LIB_AES\n	imply CRYPTO_AES\n	select CRYPTO_CMAC\n	select CRYPTO_ECB\n	select CRYPTO_SHA256\n	select CRYPTO_ECDH\n",
                      "	select CRYPTO_LIB_UTILS # NGAGE\n" + "".join("	%s if BT_LE\n" % x for x in ("select CRYPTO", "select CRYPTO_SKCIPHER", "select CRYPTO_LIB_AES",
                      "imply CRYPTO_AES", "select CRYPTO_CMAC", "select CRYPTO_ECB", "select CRYPTO_SHA256", "select CRYPTO_ECDH")))])
# Settings of Ethernet cards
edit(sys.argv[1] + "/net/ethtool/Makefile", [("obj-y				+= ioctl.o common.o\n", "obj-y				+= none.o # NGAGE\n")])
# The tables that say who called whom, for the list of callers after a crash: 80 KB. There
# would be numbers only, as the kernel's names are not in it; the registers and the stack
# are still shown.
edit(sys.argv[1] + "/arch/arm/Kconfig.debug", [("	select ARM_UNWIND\n", "	select ARM_UNWIND if !ARCH_NGAGE\n")])
# Each has a device with files in /sys, some 5 KB; one for messages is enough
edit(sys.argv[1] + "/include/uapi/linux/vt.h", [("#define MAX_NR_CONSOLES	63	", "#define MAX_NR_CONSOLES	2	/* NGAGE */	")])
# Freed pages may wait in a list that does not count as free memory, here up to an
# eighth of it all: 1.6 MB. 1/128 is the least that it takes.
edit(sys.argv[1] + "/mm/page_alloc.c", [("static int percpu_pagelist_high_fraction;\n", "static int percpu_pagelist_high_fraction = 128; /* NGAGE */\n"),
      # What programs cannot have: 440 KB otherwise. This is the least that Linux takes.
      ("	new_min_free_kbytes = int_sqrt(lowmem_kbytes * 16);\n", "	new_min_free_kbytes = 128; /* NGAGE */\n")])
# The user interface lists warnings as problems, and this is none
edit(sys.argv[1] + "/init/main.c", [('pr_warn("Kernel memory protection not selected by kernel config.\\n")', 'pr_info("Kernel memory protection not selected by kernel config.\\n")')])
# What Linux sets aside at its start for many transfers at once: 256 KB of DMA memory
# for allocations that cannot wait (no driver here makes any), 192 KB for block
# transfers of file systems that are not here, and 64 requests for the card, 72 KB
edit(sys.argv[1] + "/arch/arm/mm/dma-mapping.c", [("#define DEFAULT_DMA_COHERENT_POOL_SIZE	SZ_256K\n", "#define DEFAULT_DMA_COHERENT_POOL_SIZE	SZ_16K /* NGAGE */\n")])
edit(sys.argv[1] + "/fs/iomap/ioend.c", [("const unsigned int nr_mempool_entries = 4 * (PAGE_SIZE / SECTOR_SIZE);", "const unsigned int nr_mempool_entries = 1; /* NGAGE */")])
edit(sys.argv[1] + "/drivers/mmc/core/queue.c", [("#define MMC_QUEUE_DEPTH 64\n", "#define MMC_QUEUE_DEPTH 4 /* NGAGE */\n")])
# Room for twice as many lines as the log holds: 24 KB
edit(sys.argv[1] + "/kernel/printk/printk.c", [("#define PRB_AVGBITS 5	", "#define PRB_AVGBITS 6	"),
      # A line that scrolls the screen takes up to 14 ms, too long for ENOS without
      # interrupts: it loses step with the SIM card. What others print meanwhile
      # waits in the log. ENOS's own tasks count as interrupts here.
      ("		printk_legacy_allow_spinlock_enter();\n		con->write(con, outbuf, pmsg.outbuf_len);\n"
       "		printk_legacy_allow_spinlock_exit();\n",
       "		printk_legacy_allow_spinlock_enter();\n"
       "		if (!irqs_disabled_flags(flags) && !in_interrupt()) {	/* NGAGE */\n"
       "			preempt_disable();\n			local_irq_enable();\n"
       "			con->write(con, outbuf, pmsg.outbuf_len);\n"
       "			local_irq_disable();\n			preempt_enable_no_resched();\n"
       "		} else {\n			con->write(con, outbuf, pmsg.outbuf_len);\n		}\n"
       "		printk_legacy_allow_spinlock_exit();\n")])
# A name in a folder is looked for from its start, so to list 1,200 files with their
# sizes takes 1,200 times half of it: over 8 s on a phone, and The Elder Scrolls does
# that three times before its first picture. Most names are asked for in the folder's
# order. So the search goes on after the last one, and begins at the start when it
# does not find it. What changes the folder forgets that place.
t = sys.argv[1] + "/fs/fat/"
edit(t + "fat.h", [("	loff_t i_pos;		/* on-disk position of directory entry or 0 */\n",
                    "	loff_t i_pos;		/* on-disk position of directory entry or 0 */\n"
                    "	loff_t i_found;		/* NGAGE: of a folder, after the last entry found */\n")])
edit(t + "inode.c", [("	ei->i_pos = 0;\n	ei->i_crtime.tv_sec = 0;\n", "	ei->i_pos = 0;\n	ei->i_found = 0; /* NGAGE */\n	ei->i_crtime.tv_sec = 0;\n")])
edit(t + "dir.c", [
    ("	loff_t cpos = 0;\n	int err, len;\n\n	err = -ENOENT;\n	while (1) {\n		if (fat_get_entry_eod(inode, &cpos, &bh, &de) == -1)\n			goto end_of_dir;\n",
     "	loff_t from = MSDOS_I(inode)->i_found, cpos = from; /* NGAGE */\n	bool again = false;\n	int err, len;\n\n	err = -ENOENT;\n	while (1) {\n"
     "		if (again && cpos >= from) {\n			brelse(bh);\n			goto end_of_dir;\n		}\n"
     "		if (fat_get_entry_eod(inode, &cpos, &bh, &de) == -1) {\nend_of_part:\n			if (again || !from)\n				goto end_of_dir;\n"
     "			again = true;\n			cpos = 0;\n			bh = NULL;\n			continue;\n		}\n"),
    ("			else if (status == PARSE_EOF)\n				goto end_of_dir;\n		}\n\n		/* Never prepend",
     "			else if (status == PARSE_EOF)\n				goto end_of_part;\n		}\n\n		/* Never prepend"),
    ("	nr_slots++;	/* include the de */\n	sinfo->slot_off = cpos", "	MSDOS_I(inode)->i_found = cpos;\n	nr_slots++;	/* include the de */\n	sinfo->slot_off = cpos"),
    ("	int err = 0, orig_slots;\n\n", "	int err = 0, orig_slots;\n\n	MSDOS_I(dir)->i_found = 0; /* NGAGE */\n"),
    ("	/* First stage: search free directory entries */\n", "	MSDOS_I(dir)->i_found = 0; /* NGAGE */\n	/* First stage: search free directory entries */\n")])
# Without CONFIG_SMP Linux had none of this until 6.17: how busy each task and queue was
# lately, to move tasks to other processors, the search for tasks to take from those, and a
# deadline task that lets others run beside real-time ones, of which ENOS is the only one.
# In games they took nearly 3 % of all the time.
t = sys.argv[1] + "/kernel/sched/"
UP = "	if (!IS_ENABLED(CONFIG_SMP)) /* NGAGE */\n		return%s;\n\n"
edit(t + "fair.c", [("static inline void update_load_avg(struct cfs_rq *cfs_rq, struct sched_entity *se, int flags)\n{\n	u64 now = cfs_rq_clock_pelt(cfs_rq);\n	int decayed;\n\n",
                     "static inline void update_load_avg(struct cfs_rq *cfs_rq, struct sched_entity *se, int flags)\n{\n	u64 now = cfs_rq_clock_pelt(cfs_rq);\n	int decayed;\n\n" + UP % ""),
                    ("	int pulled_task = 0;\n\n	update_misfit_status(NULL, this_rq);\n", "	int pulled_task = 0;\n\n" + UP % " 0" + "	update_misfit_status(NULL, this_rq);\n")])
edit(t + "pelt.c", [("int update_%s_rq_load_avg(u64 now, struct rq *rq, int running)\n{\n" % x, "int update_%s_rq_load_avg(u64 now, struct rq *rq, int running)\n{\n" % x + UP % " 0") for x in ("rt", "dl")])
edit(t + "deadline.c", [("	struct rq *rq = dl_se->rq;\n\n	dl_se->dl_defer_idle = 0;\n", "	struct rq *rq = dl_se->rq;\n\n" + UP % "" + "	dl_se->dl_defer_idle = 0;\n")])
# Each interrupt's time goes into the random numbers. Once those can be used, every
# 16th is enough.
edit(sys.argv[1] + "/drivers/char/random.c", [("	enum { MIX_INFLIGHT = 1U << 31 };\n	unsigned long entropy = random_get_entropy();\n	struct fast_pool *fast_pool = this_cpu_ptr(&irq_randomness);\n	struct pt_regs *regs = get_irq_regs();\n	unsigned int new_count;\n\n",
      "	enum { MIX_INFLIGHT = 1U << 31 };\n	static u8 skipped; /* NGAGE */\n	unsigned long entropy;\n	struct fast_pool *fast_pool;\n	struct pt_regs *regs = get_irq_regs();\n	unsigned int new_count;\n\n"
      "	if (crng_ready() && ++skipped & 15)\n		return;\n	entropy = random_get_entropy();\n	fast_pool = this_cpu_ptr(&irq_randomness);\n")])
# The kernel is made for its size. All of it for speed takes 338 KB more memory; these
# few files are where a game spends most of the kernel's time
for f, names in (("kernel/sched/Makefile", ("core", "fair")), ("kernel/irq/Makefile", ("handle", "chip", "irqdesc")),
                 ("kernel/time/Makefile", ("timekeeping", "hrtimer", "timer")), ("kernel/Makefile", ("workqueue", "softirq"))):
    with open(sys.argv[1] + "/" + f) as g:
        s = g.read()
    if "NGAGE" not in s:
        with open(sys.argv[1] + "/" + f, "a") as g:
            g.write("# NGAGE\n" + "".join("CFLAGS_%s.o += -O2\n" % n for n in names))
t = sys.argv[1] + "/arch/arm/"
edit(t + "Makefile", [("machine-$(CONFIG_ARCH_NOMADIK)", "machine-$(CONFIG_ARCH_NGAGE)\t\t+= ngage\nmachine-$(CONFIG_ARCH_NOMADIK)")])
edit(t + "Kconfig", [('source "arch/arm/mach-nomadik/Kconfig"', 'source "arch/arm/mach-ngage/Kconfig"\n\nsource "arch/arm/mach-nomadik/Kconfig"')])
edit(t + "boot/compressed/head.S", [("		and	r0, r0, #0xf8000000\n#ifdef CONFIG_USE_OF\n",
      "#ifdef CONFIG_ARCH_NGAGE\n		and	r0, r0, #0xfe000000	@ its SDRAM starts at 0x0a000000\n#else\n"
      "		and	r0, r0, #0xf8000000\n#endif\n#ifdef CONFIG_USE_OF\n")])
ENOS = "#ifdef CONFIG_NGAGE_ENOS\n	bl	enos_irq_leave\n#endif\n"
edit(t + "kernel/entry-armv.S", [("	irq_handler from_user=0\n", "	irq_handler from_user=0\n" + ENOS),
                                 ("	irq_handler from_user=1\n", "	irq_handler from_user=1\n" + ENOS),
                                 ("0:\n	.endif\n\n	mov_l	r0, generic_handle_arch_irq\n",
                                  "0:\n#ifdef CONFIG_NGAGE_ENOS\n"
                                  "	mov	r3, r1, lsr #20\n"
                                  "	cmp	r3, #0x800		@ in one of ENOS's tasks: these run on\n"
                                  "	ldreq	r2, =enos_linux_stack + 8192	@ top of Linux, on its IRQ stack, too\n"
                                  "#endif\n	.endif\n\n	mov_l	r0, generic_handle_arch_irq\n")])
# ENOS and the chip's boot ROM read the start of the flash at address 0
edit(t + "mm/mmu.c", [("	if (md->virtual != vectors_base() && md->virtual < TASK_SIZE) {\n",
                       "	if (md->virtual != vectors_base() && md->virtual < TASK_SIZE &&\n"
                       "	    !(IS_ENABLED(CONFIG_NGAGE_ENOS) && !md->virtual)) {\n"),
                      ("	/*\n	 * Ask the machine support to map in the statically mapped devices.\n",
                       "	if (IS_ENABLED(CONFIG_NGAGE_ENOS)) {\n		map.pfn = 0;\n		map.virtual = 0;\n"
                       "		map.length = PAGE_SIZE;\n		create_mapping(&map);\n	}\n\n"
                       "	/*\n	 * Ask the machine support to map in the statically mapped devices.\n")])
# and the ROM's routines take the peripherals at their physical address, too (enos_map_io)
edit(t + "mm/pgd.c", [("	if (!vectors_high()) {\n", "	if (!vectors_high() || IS_ENABLED(CONFIG_NGAGE_ENOS)) {\n"),
                      ("	clean_dcache_area(new_pgd, PTRS_PER_PGD * sizeof(pgd_t));\n",
                       "	if (IS_ENABLED(CONFIG_NGAGE_ENOS))\n"
                       "		memcpy(new_pgd + pgd_index(0x0c000000), init_pgd + pgd_index(0x0c000000), sizeof(pgd_t));\n\n"
                       "	clean_dcache_area(new_pgd, PTRS_PER_PGD * sizeof(pgd_t));\n")])
# Symbian's programs read address 0 and up, where null pointers point (symbian/epoc.c).
# Without ENOS nothing is there, and the vectors are at the other end
edit(t + "include/asm/mman.h", [("#define arch_memory_deny_write_exec_supported arch_memory_deny_write_exec_supported\n",
                                 "#define arch_memory_deny_write_exec_supported arch_memory_deny_write_exec_supported\n\n"
                                 "#if defined(CONFIG_ARCH_NGAGE) && !defined(CONFIG_NGAGE_ENOS)\n#undef arch_mmap_check\n#endif\n")])
with open(t + "boot/dts/Makefile") as f:
    s = f.read()
if "nokia" not in s:
    with open(t + "boot/dts/Makefile", "a") as f:
        f.write("subdir-y += nokia\n")
with open(t + "mm/proc-arm925.S") as f:
    s = f.read()
LOOP = "	mov	r3, #(CACHE_DENTRIES - 1) << 4	@ 256 entries in segment\n"
END = "	bcs	2b				@ entries 255 to 0\n"
if "NGAGE" not in s:
    parts = s.split(LOOP)
    if len(parts) != 3 or s.count(END) != 2:
        sys.exit("proc-arm925.S: other than expected")
    out = parts[0]
    for part, reg in zip(parts[1:], ("r1", "r2")):  # free in the cache flush, and in switch_mm
        out += "#ifdef CONFIG_ARCH_NGAGE\n" + CLEAN.replace("r2x", reg) + "#else\n" + LOOP + part.replace(END, END + "#endif\n")
    s = out
    for a, b in (("	/* Send software reset to MPU and DSP */\n", "	strh	r4, [ip, #0x10]\n"),
                 ("	/* Transparent on, D-cache clean & flush mode. See  NOTE2 above */\n", "@ write TI config register\n")):
        i = s.index(a)
        j = s.index(b, i) + len(b)
        s = s[:i] + "#ifndef CONFIG_ARCH_NGAGE\n" + s[i:j] + "#endif\n" + s[j:]
    # For an OMAP1510's sake it sleeps with the I-cache off. A phone went on
    # with wrong instructions after that, sooner or later; without it never.
    for line in ("	bic	r2, r1, #1 << 12\n", "	mcr	p15, 0, r2, c1, c0, 0		@ Disable I cache\n",
                 "	mcr	p15, 0, r1, c1, c0, 0		@ Restore ICache enable\n"):
        if s.count(line) != 1:
            sys.exit("proc-arm925.S: %r found %d times" % (line, s.count(line)))
        s = s.replace(line, "#ifndef CONFIG_ARCH_NGAGE\n" + line + "#endif\n")
    with open(t + "mm/proc-arm925.S", "w") as f:
        f.write(s)
