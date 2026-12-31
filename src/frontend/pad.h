/* ngage-emu: a real N-Gage with PhantomOS as the controller. Its app Controller
 * (device/phantomos/ui/pad.h) sends the keys over Bluetooth to a paired computer.
 *
 * Where (the --controller option):
 *   auto               the first paired phone called "N-Gage ..." (Windows)
 *   00:60:57:12:34:56  the phone with this address (Windows, Linux)
 *   tcp:HOST:PORT      the same bytes over TCP, for tests */
#ifndef NG_PAD_H
#define NG_PAD_H

#include "ng_types.h"

typedef struct NgPad NgPad;

/* Connects in the background, again and again, as the app may be opened later or
 * closed. Returns NULL with a reason in err if where cannot be right. */
NgPad *ng_pad_open(const char *where, char *err, int errlen);
void ng_pad_close(NgPad *p);

/* The N-Gage keys held right now, as NG_KEY_BIT() flags. p may be NULL. */
u32 ng_pad_keys(NgPad *p);

/* A Bluetooth address, the first byte of the text highest; 0 if it is none. */
int ng_pad_address(const char *text, unsigned long long *address);

/* Takes the messages from the n bytes in b, and moves what is left to the front.
 * keys are those of the last whole message, unchanged without one. Returns how many
 * bytes are left, or -1 if this is no such phone. */
int ng_pad_take(u8 *b, int n, u32 *keys);

#endif
