// SPDX-License-Identifier: GPL-2.0
/*
 * Variables at 0x80200000 for a program.
 *
 * Symbian's window server is in the flash and has its variables at a fixed
 * address, 0x80200000, a small one for sound at 0x80300000. With ENOS these
 * belong to the kernel (VMSPLIT_1G), so a program cannot map anything there
 * itself. When it maps this device it gets PAGES pages as usual, and the same
 * ones at those addresses, too, for itself only: the kernel's part of its page
 * table has nothing else in these 2 MB.
 */
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <asm/cacheflush.h>
#include <asm/pgalloc.h>
#include <asm/tlbflush.h>

#define VARS  0x80200000
#define PAGES 6  /* 5 there, the last one 1 MB further */

struct vars {
	struct page *page[PAGES];
	pte_t *table;
};

static void vars_free(struct vars *v)
{
	int i;

	for (i = 0; i < PAGES; i++) {
		if (v->page[i])
			put_page(v->page[i]);
	}
	if (v->table)
		pte_free_kernel(&init_mm, v->table);
	kfree(v);
}

static pmd_t *vars_pmd(struct mm_struct *mm)
{
	pgd_t *pgd = pgd_offset(mm, VARS);

	return pmd_offset(pud_offset(p4d_offset(pgd, VARS), VARS), VARS);
}

static void vars_close(struct vm_area_struct *vma)
{
	/* The cache knows them by these addresses, so before anyone else gets them */
	flush_cache_all();
	pmd_clear(vars_pmd(vma->vm_mm));
	flush_tlb_all();
	vars_free(vma->vm_private_data);
}

static int vars_may_split(struct vm_area_struct *vma, unsigned long at)
{
	return -EINVAL; /* each part would free all of it */
}

static const struct vm_operations_struct vars_ops = {
	.close = vars_close,
	.may_split = vars_may_split,
};

static int vars_mmap(struct file *file, struct vm_area_struct *vma)
{
	pmd_t *pmd = vars_pmd(vma->vm_mm);
	struct vars *v;
	int i, r = 0;

	if (vma->vm_end - vma->vm_start != PAGES * PAGE_SIZE || vma->vm_pgoff)
		return -EINVAL;
	if (!pmd_none(*pmd))
		return -EBUSY;
	v = kzalloc(sizeof(*v), GFP_KERNEL);
	if (!v)
		return -ENOMEM;
	v->table = pte_alloc_one_kernel(&init_mm);
	for (i = 0; i < PAGES && v->table && !r; i++) {
		unsigned long at = VARS + (i < PAGES - 1 ? i * PAGE_SIZE : SZ_1M);

		v->page[i] = alloc_page(GFP_USER | __GFP_ZERO);
		if (!v->page[i])
			break;
		/* Dirty from the start: otherwise it is read-only until a fault,
		 * and nobody handles one up here */
		set_pte_ext(v->table + pte_index(at), pte_mkdirty(mk_pte(v->page[i], PAGE_SHARED)), PTE_EXT_NG);
		r = vm_insert_page(vma, vma->vm_start + i * PAGE_SIZE, v->page[i]);
	}
	if (i < PAGES || r) {
		vars_free(v);
		return r ? r : -ENOMEM;
	}
	vm_flags_set(vma, VM_DONTCOPY | VM_DONTEXPAND);
	vma->vm_private_data = v;
	vma->vm_ops = &vars_ops;
	pmd_populate_kernel(vma->vm_mm, pmd, v->table);
	return 0;
}

static const struct file_operations vars_fops = {
	.owner = THIS_MODULE,
	.mmap = vars_mmap,
};

static struct miscdevice vars_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "symbian-vars",
	.fops = &vars_fops,
	.mode = 0600,
};

static int __init vars_init(void)
{
	return misc_register(&vars_dev);
}
device_initcall(vars_init);
