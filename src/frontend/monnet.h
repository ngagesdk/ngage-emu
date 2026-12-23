/* ngage-emu: the monitor's TCP side (monitor.h), with SDL3_net. Listens on
 * the loopback address only; one client at a time. */
#ifndef NG_MONNET_H
#define NG_MONNET_H

#include "monitor.h"

#include <SDL3_net/SDL_net.h>

#define NG_MON_DEFAULT_PORT 2347

typedef struct NgMonNet NgMonNet;

/* How the port is opened. On Windows SO_REUSEADDR, which SDL3_net sets by
 * itself, would let two emulators listen on one port, and a client would
 * reach either; elsewhere it only skips the wait after a closed
 * connection. */
static inline SDL_PropertiesID ng_mon_server_props(void)
{
    SDL_PropertiesID props = SDL_CreateProperties();
#ifdef SDL_PLATFORM_WINDOWS
    SDL_SetBooleanProperty(props, NET_PROP_SERVER_REUSEADDR_BOOLEAN, false);
#endif
    return props;
}

/* NULL, with the reason logged, when the port cannot be opened. */
NgMonNet *ng_monnet_open(NgMachine *m, int port);
void ng_monnet_close(NgMonNet *n);
/* Accepts a client and serves what it sent; call between slices, also
 * while the phone does not run. debugger: a GDB client holds it; stopped:
 * it cannot run any more. */
void ng_monnet_poll(NgMonNet *n, int debugger, int stopped);
/* May the phone run now? */
int ng_monnet_runnable(const NgMonNet *n);
/* Did the client ask for the run to end? */
int ng_monnet_quit(const NgMonNet *n);

#endif
