/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MACH_NGAGE_ENOS_H
#define MACH_NGAGE_ENOS_H

#include <linux/linkage.h>
#include <linux/types.h>

#ifdef CONFIG_NGAGE_ENOS
extern u32 enos_irqs[3];
void enos_map_io(void);
void enos_reserve(void);
void enos_irq(u32 source);
void enos_irq_enter(void);

/* From assembly */
asmlinkage void enos_irq_leave(void);
asmlinkage u32 enos_missing(u32 *r, u32 what, u32 lr);
#else
#define enos_irqs ((const u32[3]){ 0 })
static inline void enos_irq(u32 source) { }
static inline void enos_irq_enter(void) { }
#endif

int enos_in_mode(void *function, void *argument, u32 mode);

#endif
