#include "monnet.h"
#include "log.h"

#include <stdlib.h>

struct NgMonNet
{
    NgMonitor mon;
    NET_Server *server;
    NET_StreamSocket *client;
};

static void to_client(void *ctx, const char *data, size_t len)
{
    NgMonNet *n = (NgMonNet *)ctx;
    if (n->client && !NET_WriteToStreamSocket(n->client, data, (int)len)) {
        n->mon.refused = 1;
    }
}

NgMonNet *ng_monnet_open(NgMachine *m, int port)
{
    NgMonNet *n;
    NET_Address *addr;
    SDL_PropertiesID props;
    if (!NET_Init()) {
        ng_log(NG_LOG_ERROR, "monitor: SDL_net: %s", SDL_GetError());
        return NULL;
    }
    n = (NgMonNet *)calloc(1, sizeof *n);
    if (!n) {
        NET_Quit();
        return NULL;
    }
    ng_mon_init(&n->mon, m, to_client, n);
    addr = NET_ResolveHostname("127.0.0.1");
    if (addr && NET_WaitUntilResolved(addr, 2000) == NET_SUCCESS) {
        props = ng_mon_server_props();
        n->server = NET_CreateServer(addr, (Uint16)port, props);
        SDL_DestroyProperties(props);
    }
    if (addr) {
        NET_UnrefAddress(addr);
    }
    if (!n->server) {
        ng_log(NG_LOG_ERROR, "monitor: cannot listen on 127.0.0.1:%d: %s", port, SDL_GetError());
        free(n);
        NET_Quit();
        return NULL;
    }
    ng_log(NG_LOG_INFO, "monitor: listening on 127.0.0.1:%d", port);
    return n;
}

static void drop_client(NgMonNet *n)
{
    NET_DestroyStreamSocket(n->client);
    n->client = NULL;
    ng_mon_detach(&n->mon);
}

void ng_monnet_close(NgMonNet *n)
{
    if (!n) {
        return;
    }
    if (n->client) {
        NET_WaitUntilStreamSocketDrained(n->client, 200); /* the answer to "quit" */
        drop_client(n);
    }
    NET_DestroyServer(n->server);
    free(n);
    NET_Quit();
}

void ng_monnet_poll(NgMonNet *n, int debugger, int stopped)
{
    char buf[2048];
    int got = 0;
    n->mon.debugger = debugger;
    n->mon.stopped = stopped;
    if (!n->client) {
        NET_StreamSocket *c = NULL;
        if (!NET_AcceptClient(n->server, &c) || !c) {
            return;
        }
        n->client = c;
        ng_mon_attach(&n->mon);
        ng_log(NG_LOG_INFO, "monitor: a program is connected");
    }
    while (!n->mon.refused && (got = NET_ReadFromStreamSocket(n->client, buf, (int)sizeof buf)) > 0) {
        ng_mon_input(&n->mon, buf, (size_t)got);
    }
    if (got < 0 || n->mon.refused) {
        ng_log(NG_LOG_INFO, "monitor: the program is gone");
        drop_client(n);
    }
}

int ng_monnet_runnable(const NgMonNet *n)
{
    return !n->mon.paused;
}

int ng_monnet_quit(const NgMonNet *n)
{
    return n->mon.quit;
}
