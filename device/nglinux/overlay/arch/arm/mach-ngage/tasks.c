// SPDX-License-Identifier: GPL-2.0
/*
 * Nokia N-Gage: where this kernel has its processes, for the emulator, whose
 * front-end lists them (ngage-emu, src/core/tasks.c). It finds this table by
 * its first words in memory and reads the rest by it, so that it needs to
 * know nothing about the kernel's configuration. The kernel has no use for it.
 */
#include <linux/mm_types.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <asm/current.h>
#include <asm/switch_to.h>

struct ngage_tasks {
	char magic[12];
	const void *self;	/* where it was made for: no copy of it */
	u32 version;
	const void *init_task, *current_task, *switch_to;
	/* offsets in task_struct */
	u32 tasks, thread_node, signal, mm, pid, tgid, comm, state, exit_state;
	u32 prio, flags;
	u32 thread_head;	/* in signal_struct */
	u32 rss[3];		/* in mm_struct: pages, low word */
	u32 page_size;
};

static const struct ngage_tasks ngage_tasks __used __aligned(64) = {
	.magic = { 'n', 'g', 'l', 'i', 'n', 'u', 'x', ' ', 't', 'a', 's', 'k' },
	.self = &ngage_tasks,
	.version = 1,
	.init_task = &init_task,
	.current_task = &__current,
	.switch_to = __switch_to,	/* r2: the next task */
	.tasks = offsetof(struct task_struct, tasks),
	.thread_node = offsetof(struct task_struct, thread_node),
	.signal = offsetof(struct task_struct, signal),
	.mm = offsetof(struct task_struct, mm),
	.pid = offsetof(struct task_struct, pid),
	.tgid = offsetof(struct task_struct, tgid),
	.comm = offsetof(struct task_struct, comm),
	.state = offsetof(struct task_struct, __state),
	.exit_state = offsetof(struct task_struct, exit_state),
	.prio = offsetof(struct task_struct, prio),
	.flags = offsetof(struct task_struct, flags),
	.thread_head = offsetof(struct signal_struct, thread_head),
	.rss = {
		offsetof(struct mm_struct, rss_stat[MM_FILEPAGES].count),
		offsetof(struct mm_struct, rss_stat[MM_ANONPAGES].count),
		offsetof(struct mm_struct, rss_stat[MM_SHMEMPAGES].count),
	},
	.page_size = PAGE_SIZE,
};

/* __switch_to is given thread_info, which is where the task is */
static_assert(IS_ENABLED(CONFIG_THREAD_INFO_IN_TASK) && !offsetof(struct task_struct, thread_info));
static_assert(!IS_ENABLED(CONFIG_SMP));
