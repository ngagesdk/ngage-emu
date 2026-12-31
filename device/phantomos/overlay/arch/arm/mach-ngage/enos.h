/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MACH_NGAGE_ENOS_H
#define MACH_NGAGE_ENOS_H

#include <linux/linkage.h>
#include <linux/types.h>

struct pt_regs;

#ifdef CONFIG_NGAGE_ENOS
extern u32 enos_irqs[3];
void enos_map_io(void);
void enos_reserve(void);

void enos_irq(u32 source);
void enos_irq_enter(struct pt_regs *regs);
bool enos_may_sleep(void);

/* From assembly */
asmlinkage void enos_irq_leave(void);
asmlinkage u32 enos_missing(u32 *r, u32 what, u32 lr);
#else
#define enos_irqs ((const u32[3]){ 0 })
static inline void enos_irq(u32 source)
{
}
static inline void enos_irq_enter(struct pt_regs *regs)
{
}
static inline bool enos_may_sleep(void)
{
	return true;
}
#endif

/* For ENOS, in place of the Symbian kernel's */
struct channel;
struct client;
int enos_thread_write(struct channel *c, void *to, const u32 *descriptor, u32 offset);
int enos_thread_max_length(struct channel *c, void *to);
int enos_thread_write_number(struct channel *c, void *to, const u32 *descriptor);
void enos_complete(struct client *client, u32 what, int error);
int enos_phonet_init(void);

/* A message without its channel; for enos-sound.c */
int enos_send(u32 channel, const void *message, u32 n);
extern struct kthread_worker *enos_worker; /* from core_initcall on */
#define ENOS_AUDIO 5 /* the channel of its audio server */
void enos_sound_path(const u8 *m, u32 n);
void enos_sound_message(const u8 *message, u32 n);
int enos_sound_init(void);

int enos_in_mode(void *function, void *argument, u32 mode);

#endif
