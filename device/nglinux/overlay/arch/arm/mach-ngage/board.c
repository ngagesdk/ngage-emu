// SPDX-License-Identifier: GPL-2.0
/* Nokia N-Gage: the machine. */
#include <asm/mach/arch.h>

#include "enos.h"

static const char *const ngage_compat[] __initconst = {
	"nokia,ngage",
	NULL
};

DT_MACHINE_START(NGAGE, "Nokia N-Gage")
	.dt_compat = ngage_compat,
#ifdef CONFIG_NGAGE_ENOS
       .map_io = enos_map_io,
       .reserve = enos_reserve,
#endif
       MACHINE_END
