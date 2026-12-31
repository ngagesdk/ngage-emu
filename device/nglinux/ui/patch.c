/* Puts a new system together from the one on the card and a patch that the user interface
 * (update.h) or a computer (update.py) has put beside it. A program of its own: it wants
 * a megabyte, and only for this minute. It ends with 0 if the new system is in its place. */
#define STORE_WAITS
#include "store.h"

#include "delta.h"
#include "model.h"

#define PLAIN "/card/ngboot/update.raw"

int main(void)
{
    const char *system = SYSTEM_NAME, *old = SYSTEM_OLD;
    int ok;

    if (!store_open() || store_writable(1)) {
        return 2;
    }
    ok = delta_apply(system, SYSTEM_PATCH, PLAIN, SYSTEM_FRESH);
    store_writable(1); /* a message that came in ended that */
    if (ok) {
        syscall(__NR_rename, system, old);
        if (syscall(__NR_rename, SYSTEM_FRESH, system)) {
            syscall(__NR_rename, old, system);
            unlink(SYSTEM_FRESH);
            ok = 0;
        }
    }
    unlink(SYSTEM_PATCH);
    store_writable(0);
    return !ok;
}
