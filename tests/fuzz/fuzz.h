/* The bytes the fuzzer gives for one run, taken from the front. */
#ifndef NG_FUZZ_H
#define NG_FUZZ_H

#include "ng_types.h"

#include <stddef.h>

extern const u8 *fz_p;
extern size_t fz_n;

/* The next bytes as a number, low byte first; 0 once there are none left. */
u32 fz8(void);
u32 fz16(void);
u32 fz32(void);

typedef struct FuzzTarget
{
    const char *name;
    void (*run)(void);
} FuzzTarget;

/* PhantomOS's (fuzz_phone.c), up to one without a name. */
extern const FuzzTarget fuzz_phone[];

/* netgw.c on a made-up network (fuzz_net.c). */
void fuzz_net(void);

#endif
