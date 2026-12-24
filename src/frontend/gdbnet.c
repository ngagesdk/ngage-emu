#include "gdbnet.h"
#include "log.h"

#include <SDL3_net/SDL_net.h>
#include <stdlib.h>

struct GdbNet
{
    GdbStub stub;
    NET_Server *server;
    NET_StreamSocket *client;
    int wait; /* hold the target until the first debugger continues it */
    int app_wait;
    int port;
    int greeted; /* the client has sent something */
};

static void net_send(void *ctx, const u8 *data, size_t len)
{
    GdbNet *n = (GdbNet *)ctx;
    if (n->client && !NET_WriteToStreamSocket(n->client, data, (int)len)) {
        ng_log(NG_LOG_WARN, "gdb: %s", SDL_GetError());
    }
}

GdbNet *gdbnet_open(ArmCpu *cpu, int port, int wait)
{
    GdbNet *n;
    NET_Address *addr;
    if (!NET_Init()) {
        ng_log(NG_LOG_ERROR, "gdb: SDL_net: %s", SDL_GetError());
        return NULL;
    }
    n = (GdbNet *)calloc(1, sizeof *n);
    if (!n) {
        NET_Quit();
        return NULL;
    }
    gdb_init(&n->stub, cpu, net_send, n);
    n->port = port;
    n->wait = wait == 1;
    n->app_wait = wait == 2;
    cpu->dbg_app_wait = n->app_wait;
    addr = NET_ResolveHostname("127.0.0.1");
    if (addr && NET_WaitUntilResolved(addr, 2000) == NET_SUCCESS) {
        n->server = NET_CreateServer(addr, (Uint16)port, 0);
    }
    if (addr) {
        NET_UnrefAddress(addr);
    }
    if (!n->server) {
        ng_log(NG_LOG_ERROR, "gdb: cannot listen on 127.0.0.1:%d: %s", port, SDL_GetError());
        free(n);
        NET_Quit();
        return NULL;
    }
    ng_log(NG_LOG_INFO, "gdb: listening on 127.0.0.1:%d (target remote :%d)%s", port, port,
           wait == 1 ? ", the phone waits for the debugger" : wait == 2 ? ", waiting for the application"
                                                                        : "");
    return n;
}

static void drop_client(GdbNet *n)
{
    if (n->client) {
        NET_DestroyStreamSocket(n->client);
        n->client = NULL;
    }
    gdb_detach(&n->stub);
}

void gdbnet_close(GdbNet *n)
{
    if (!n) {
        return;
    }
    drop_client(n);
    n->stub.cpu->dbg_app_wait = 0;
    NET_DestroyServer(n->server);
    free(n);
    NET_Quit();
}

void gdbnet_poll(GdbNet *n)
{
    u8 buf[2048];
    int got;
    if (!n->client) {
        NET_StreamSocket *c = NULL;
        if (NET_AcceptClient(n->server, &c) && c) {
            n->client = c;
            n->greeted = 0;
            if (!n->app_wait) {
                n->wait = 0;
                gdb_attach(&n->stub);
                ng_log(NG_LOG_INFO, "gdb: debugger connected, the phone is stopped");
            }
        }
        return;
    }
    if (n->app_wait) {
        return;
    }
    while ((got = NET_ReadFromStreamSocket(n->client, buf, (int)sizeof buf)) > 0) {
        /* A web page can have a browser send text to a local port. GDB
           begins with an acknowledgement, a packet or Ctrl-C. */
        if (!n->greeted && buf[0] != '+' && buf[0] != '-' && buf[0] != '$' && buf[0] != 0x03) {
            ng_log(NG_LOG_WARN, "gdb: what connected is no debugger");
            got = -1;
            break;
        }
        n->greeted = 1;
        gdb_input(&n->stub, buf, (size_t)got);
        if (!n->client || !n->stub.attached) {
            break;
        }
    }
    if (got < 0 || (n->client && !n->stub.attached)) {
        ng_log(NG_LOG_INFO, "gdb: debugger gone, the phone runs on");
        drop_client(n);
    }
}

int gdbnet_runnable(const GdbNet *n)
{
    return n->app_wait || (n->client ? gdb_runnable(&n->stub) : !n->wait);
}

int gdbnet_stopped(GdbNet *n, ArmStop s)
{
    if (n->app_wait && n->stub.cpu->dbg_app_ready && s == ARM_STOP_BREAK) {
        n->app_wait = 0;
        n->wait = 1;
        n->stub.text_offset = n->stub.cpu->dbg_app_text;
        n->stub.data_offset = n->stub.cpu->dbg_app_data;
        ng_log(NG_LOG_INFO, "gdb: application ready (text offset %08X, data offset %08X)",
               n->stub.text_offset, n->stub.data_offset);
        if (n->client) {
            n->wait = 0;
            gdb_attach(&n->stub);
        }
        return 1;
    }
    return n->client && gdb_stopped(&n->stub, s);
}
