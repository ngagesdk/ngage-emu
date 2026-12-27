/* ngage-emu: the Bluetooth module (N430, LRB-2), see btmod.h.
 *
 * Link, from btldd.ldd (0x503F0A50) and cbus.dll (logical registers
 * 0x25-0x2C at table 0x50383574) [ROM]:
 *     reg 0   data, 16-bit words, high byte first
 *     reg 1   length of the module's message (read once per message)
 *     reg 6   host writes: 0 then 1 = release reset. Reads: status
 *             bits 2 and 3 awake, bit 4 message waiting, bit 5 going to
 *             sleep, bit 6 header in reg 8, bit 7 reset done (reason in
 *             reg 9), bit 8 waking up; writing 0 and then 2 wakes it
 *     reg 8   header: bits 14-15 type, 0-13 length. Host writes
 *             0x8000|n (wants to send n), 0xC000|n (n bytes written);
 *             the module answers type 0 (go ahead) and 0x4000|n (received)
 *     reg 9   reset reason, bit 3 = normal start
 *     reg 10  host writes 0x8000 to wake the module
 * Exchange: reset release -> reset done; wake -> grant (type 0, length 520);
 * 0x8000|n, data words, 0xC000|n -> 0x4000|n. After a grant of 520 the
 * driver does not wait for a header n in answer to 0x8000|n, and a phone's
 * module sends none [DEV, with Linux' driver]. The module sends a message by
 * setting status bit 4 with the length in reg 1.
 * A phone's module also takes 2.4 s from the release to reset done, and
 * sleeps: with scans on it wakes every 1.28 s, status 0100, then 010C once
 * that was read, then 0024 and 0000 [DEV]. Not modelled: this one stays
 * awake.
 * Which read clears which status bit, and all timings, are [HYP].
 *
 * Messages both ways are [type][0x00][HCI packet], type 1 = command,
 * 4 = event (seen in the first command, 01 00 05 10 00) [ROM]; ACL data
 * is taken to be type 2, as in H4 [HYP]. A message may carry several
 * packets back to back: the stand-in's answer to Nokia's test command (a
 * Command Complete and a vendor event in one message) passes the test.
 * Once the phone has read a message's length nothing joins it; packets
 * that come later wait for the next message.
 *
 * Stand-in: Command Complete for every command, with return parameters
 * for the ones start-up reads [HYP values]. Nokia's test command 0xFC03
 * carries [0][id][...]; BTTestServer (0x5036ED4A) expects a vendor event
 * 0xFF with [0][0][id][result][...] and reads the result for id 1 from
 * byte 3 [ROM]. The stand-in reports every test as passed [HYP].
 *
 * Host controller: when the phone releases the module's reset, the bridge
 * resets the controller (HCI_Reset) and tells it the largest ACL packet
 * the phone takes (Host_Buffer_Size), holding the phone's commands until
 * both are done; the reset is then reported done. Their events are not
 * passed on. Vendor commands (OGF 0x3F) are the module firmware's and go
 * to the stand-in. The controller's buffer size is passed on capped at
 * NG_BT_ACL_MAX. SCO packets are dropped: a USB controller carries them
 * on isochronous endpoints, and the phone's SCO audio runs on PCM lines
 * to the module, which are not modelled.
 *
 * Bluetooth on or off: the phone keeps the module out of reset from its
 * start-up self-test on, whether Bluetooth is on or off, so the reset line
 * does not say. What does is what the phone has the controller do: with
 * Bluetooth off its stack sets Write_Scan_Enable to 0 and starts nothing
 * (seen when BtUi opens: 0C1A 03, then 0C1A 00). The module counts as
 * active (ng_bt_active) while a command waits for its answer, a scan is
 * enabled, an inquiry, connection or name request runs or a connection is
 * up; only then is the host's controller looked at. */
#include "btmod.h"
#include "btcpu.h"

#include "log.h"

#include <string.h>

#define ST_AWAKE   0x000Cu
#define ST_MESSAGE 0x0010u
#define ST_HEADER  0x0040u
#define ST_RESET   0x0080u
#define GRANT      520u  /* [DEV] */
#define RESET_US   2000u /* [HYP] */
#define WAKE_US    1000u /* [HYP] */
#define POLL_US    250u  /* how often the host's controller is looked at */

#define OP_RESET            0x0C03u
#define OP_HOST_BUFFER_SIZE 0x0C33u
#define OP_WRITE_LOCAL_NAME 0x0C13u
#define OP_READ_BUFFER_SIZE 0x1005u
#define OGF_VENDOR          0x3Fu
#define EV_COMMAND_COMPLETE 0x0Eu
#define EV_COMMAND_STATUS   0x0Fu

static u64 us_to_cycles(const NgBtModule *b, u32 us)
{
    return (u64)b->hz / 1000000u * us;
}

static void bt_raise(NgBtModule *b, u16 status)
{
    b->status |= status;
    if (b->irq) {
        b->irq(b->irq_ctx);
    }
}

static void log_packet(const char *dir, const u8 *p, unsigned len)
{
    char line[3 * 24 + 8];
    unsigned i, n = len < 24 ? len : 24, k = 0;
    if (!ng_log_enabled(NG_LOG_DEBUG)) {
        return;
    }
    for (i = 0; i < n; i++) {
        static const char hex[] = "0123456789ABCDEF";
        line[k++] = ' ';
        line[k++] = hex[p[i] >> 4];
        line[k++] = hex[p[i] & 15u];
    }
    line[k] = 0;
    ng_log(NG_LOG_DEBUG, "bt: %s%s%s", dir, line, len > n ? " ..." : "");
}

/* Starts the next message from the queued packets, when the phone has
 * read the last one. */
static void start_message(NgBtModule *b)
{
    if (b->out_pos < b->out_len || !b->queue_n) {
        return;
    }
    b->out_len = b->out_pos = 0;
    b->len_read = 0;
    while (b->queue_n) {
        const u8 *p = b->queue[b->queue_head];
        u16 n = b->queue_len[b->queue_head];
        if (b->out_len && b->out_len + n + 1u > sizeof b->out) {
            break;
        }
        b->out[b->out_len++] = p[0];
        b->out[b->out_len++] = 0x00;
        memcpy(b->out + b->out_len, p + 1, n - 1u);
        b->out_len = (u16)(b->out_len + n - 1u);
        b->queue_head = (u8)((b->queue_head + 1u) % NG_BT_QUEUE);
        b->queue_n--;
    }
    bt_raise(b, ST_MESSAGE);
}

/* --- Bluetooth on or off ---------------------------------------------- */

#define OP_INQUIRY        0x0401u
#define OP_INQUIRY_CANCEL 0x0402u
#define OP_CREATE_CONN    0x0405u
#define OP_ACCEPT_CONN    0x0409u
#define OP_REJECT_CONN    0x040Au
#define OP_REMOTE_NAME    0x0419u
#define OP_SCAN_ENABLE    0x0C1Au
#define EV_INQUIRY_DONE   0x01u
#define EV_CONN_DONE      0x03u
#define EV_DISCONN_DONE   0x05u
#define EV_NAME_DONE      0x07u
#define EV_VENDOR         0xFFu

static int asks_for_event(unsigned op)
{
    return op == OP_CREATE_CONN || op == OP_ACCEPT_CONN || op == OP_REJECT_CONN || op == OP_REMOTE_NAME;
}

static void dec(u8 *v)
{
    if (*v) {
        (*v)--;
    }
}

static void track_command(NgBtModule *b, const u8 *pkt, unsigned n)
{
    unsigned op = pkt[1] | ((unsigned)pkt[2] << 8);
    if (b->in_flight < 255u) {
        b->in_flight++;
    }
    if (op == OP_RESET) {
        b->scan = b->inquiry = b->asking = 0;
        b->links = 0;
    } else if (op == OP_SCAN_ENABLE && n >= 5) {
        b->scan = pkt[4];
    } else if (op == OP_INQUIRY) {
        b->inquiry = 1;
    } else if (op == OP_INQUIRY_CANCEL) {
        b->inquiry = 0;
    } else if (asks_for_event(op) && b->asking < 255u) {
        b->asking++;
    }
}

static void track_event(NgBtModule *b, const u8 *pkt, unsigned len)
{
    if (pkt[0] != NG_HCI_EVENT || len < 3) {
        return;
    }
    switch (pkt[1]) {
    case EV_COMMAND_COMPLETE:
        dec(&b->in_flight);
        break;
    case EV_COMMAND_STATUS:
        dec(&b->in_flight);
        /* Nokia's self-test command 0xFC03: a vendor event brings its result */
        if (len >= 7 && !pkt[3] && pkt[5] == 0x03u && pkt[6] == 0xFCu && b->asking < 255u) {
            b->asking++;
        }
        if (len >= 7 && pkt[3]) { /* refused: no event will follow */
            unsigned op = pkt[5] | ((unsigned)pkt[6] << 8);
            if (op == OP_INQUIRY) {
                b->inquiry = 0;
            } else if (asks_for_event(op)) {
                dec(&b->asking);
            }
        }
        break;
    case EV_INQUIRY_DONE:
        b->inquiry = 0;
        break;
    case EV_CONN_DONE:
        dec(&b->asking);
        if (len >= 4 && !pkt[3] && b->links < 0xFFFFu) {
            b->links++;
        }
        break;
    case EV_DISCONN_DONE:
        if (len >= 4 && !pkt[3] && b->links) {
            b->links--;
        }
        break;
    case EV_VENDOR:
    case EV_NAME_DONE:
        dec(&b->asking);
        break;
    default:
        break;
    }
}

int ng_bt_active(const NgBtModule *b)
{
    return b->in_flight || b->scan || b->inquiry || b->asking || b->links || b->n_pending;
}

/* Queues an H4 packet for the phone. */
static void to_phone(NgBtModule *b, const u8 *pkt, unsigned len)
{
    unsigned slot;
    if (len < 2 || len > NG_BT_PKT_MAX) {
        return;
    }
    track_event(b, pkt, len);
    log_packet("<", pkt, len);
    /* Join the message being read while the phone has not read its
     * length yet (the stand-in's two answers to 0xFC03 go together). */
    if (b->out_pos < b->out_len && !b->len_read && !b->queue_n && b->out_len + len + 1u <= sizeof b->out) {
        b->out[b->out_len++] = pkt[0];
        b->out[b->out_len++] = 0x00;
        memcpy(b->out + b->out_len, pkt + 1, len - 1u);
        b->out_len = (u16)(b->out_len + len - 1u);
        return;
    }
    if (b->queue_n == NG_BT_QUEUE) {
        if (!b->dropped++) {
            ng_log(NG_LOG_WARN, "bt: packet for the phone dropped, it has not read the last ones");
        }
        return;
    }
    slot = (b->queue_head + b->queue_n) % NG_BT_QUEUE;
    memcpy(b->queue[slot], pkt, len);
    b->queue_len[slot] = (u16)len;
    b->queue_n++;
    start_message(b);
}

/* --- stand-in controller ----------------------------------------------- */

static void standin_command(NgBtModule *b, const u8 *in, unsigned len)
{
    /* Return parameters of the commands BT start-up reads, as the module's
     * own firmware gives them [run: ngage-emu btfw]. V4.03 for the NEM-4 and
     * V4.60 for the RH-29 have the same one, V 4.06. */
    static const u8 version[] = { 0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x48, 0x02 };
    static const u8 features[] = { 0xBF, 0x28, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const u8 buffers[] = { 0x00, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00 };
    static const u8 bdaddr[] = { 0x01, 0x00, 0x00, 0xE0, 0x00, 0x00 };
    const u8 *ret = NULL;
    unsigned n = 0, op, i, ret_len = 0;
    u8 ev[64], own[6], given = 0;

    op = in[1] | ((unsigned)in[2] << 8);
    switch (op) {
    case 0x1001:
        ret = version;
        ret_len = sizeof version;
        break;
    case 0x1003:
        ret = features;
        ret_len = sizeof features;
        break;
    case OP_READ_BUFFER_SIZE:
        ret = buffers;
        ret_len = sizeof buffers;
        break;
    case 0x1009:
        for (i = 0; i < 6; i++) {
            own[i] = b->addr[5 - i];
            given |= b->addr[i];
        }
        ret = given ? own : bdaddr;
        ret_len = sizeof bdaddr;
        break;
    default:
        break;
    }
    /* Command Complete: one more command allowed, status 0. */
    ev[n++] = NG_HCI_EVENT;
    ev[n++] = EV_COMMAND_COMPLETE;
    ev[n++] = 0;
    ev[n++] = 1;
    ev[n++] = (u8)op;
    ev[n++] = (u8)(op >> 8);
    ev[n++] = 0x00;
    if (ret) {
        memcpy(ev + n, ret, ret_len);
        n += ret_len;
    }
    ev[2] = (u8)(n - 3);
    to_phone(b, ev, n);
    if (op == 0xFC03u && len >= 6) {
        n = 0;
        ev[n++] = NG_HCI_EVENT;
        ev[n++] = 0xFF;
        ev[n++] = 0;
        ev[n++] = 0x00;
        ev[n++] = 0x00;
        ev[n++] = in[5];
        ev[n++] = 0x00; /* result: passed */
        for (i = 6; i < len && n < sizeof ev; i++) {
            ev[n++] = in[i];
        }
        ev[2] = (u8)(n - 3);
        to_phone(b, ev, n);
    }
}

/* --- host controller bridge -------------------------------------------- */

static void host_lost(NgBtModule *b)
{
    if (!b->host_lost) {
        ng_log(NG_LOG_WARN, "bt: %s stopped answering; the stand-in takes over", b->host->name);
    }
    b->host_lost = 1;
}

static int using_host(const NgBtModule *b)
{
    return b->host && !b->host_lost;
}

static void host_send(NgBtModule *b, const u8 *pkt, unsigned len)
{
    log_packet(">>", pkt, len);
    if (!b->host->send(b->host->ctx, pkt, len)) {
        host_lost(b);
    }
}

static void bridge_command(NgBtModule *b, u16 op, const u8 *params, unsigned n)
{
    u8 cmd[4 + 255];
    if (b->n_pending == NG_BT_PENDING || n + 4u > sizeof cmd) {
        return;
    }
    cmd[0] = NG_HCI_COMMAND;
    cmd[1] = (u8)op;
    cmd[2] = (u8)(op >> 8);
    cmd[3] = (u8)n;
    if (n) {
        memcpy(cmd + 4, params, n);
    }
    b->pending[b->n_pending++] = op;
    host_send(b, cmd, n + 4u);
}

/* Sends the next of the commands that set a controller up after the
 * phone's reset; 0 when all are done. One at a time: a controller takes no
 * more until it has answered (an Intel 8087:0A2B loses them). */
static int setup_next(NgBtModule *b)
{
    static const u8 host_buffers[] = { NG_BT_ACL_MAX & 0xFF, NG_BT_ACL_MAX >> 8, 0x40, 8, 0, 8, 0 };
    /* what the module's firmware calls itself after a reset; the phone gives
     * it its own name on seeing that, and none to a controller without one */
    static const u8 name[248] = "Nokia 3650";
    switch (b->setup++) {
    case 0:
        bridge_command(b, OP_RESET, NULL, 0);
        return 1;
    case 1:
        bridge_command(b, OP_HOST_BUFFER_SIZE, host_buffers, sizeof host_buffers);
        return 1;
    case 2:
        bridge_command(b, OP_WRITE_LOCAL_NAME, name, sizeof name);
        return 1;
    default:
        return 0;
    }
}

static void reset_done(NgBtModule *b)
{
    b->resetting = 0;
    b->reason = 0x0008u;
    bt_raise(b, ST_RESET);
}

/* The phone's commands held behind the bridge's own go out once those are
 * done. */
static void release_held(NgBtModule *b)
{
    u8 i;
    for (i = 0; i < b->n_held && using_host(b); i++) {
        host_send(b, b->held[i], b->held_len[i]);
    }
    b->n_held = 0;
}

/* An event from the host's controller: returns 1 when it answers one of
 * the bridge's own commands and so stays here. */
static int bridge_event(NgBtModule *b, u8 *pkt, unsigned len)
{
    unsigned op;
    u8 i;
    if (pkt[1] == EV_COMMAND_COMPLETE && len >= 7) {
        op = pkt[4] | ((unsigned)pkt[5] << 8);
    } else if (pkt[1] == EV_COMMAND_STATUS && len >= 7) {
        op = pkt[5] | ((unsigned)pkt[6] << 8);
    } else {
        return 0;
    }
    if (op == OP_READ_BUFFER_SIZE && pkt[1] == EV_COMMAND_COMPLETE && len >= 10 && !pkt[6]) {
        unsigned acl = pkt[7] | ((unsigned)pkt[8] << 8);
        if (acl > NG_BT_ACL_MAX) {
            pkt[7] = NG_BT_ACL_MAX & 0xFF;
            pkt[8] = NG_BT_ACL_MAX >> 8;
        }
    }
    if (!b->n_pending || b->pending[0] != op) {
        return 0;
    }
    if (pkt[1] == EV_COMMAND_COMPLETE && pkt[6]) {
        ng_log(NG_LOG_WARN, "bt: %s answered command %04X with error %02X", b->host->name, op, pkt[6]);
    }
    for (i = 1; i < b->n_pending; i++) {
        b->pending[i - 1] = b->pending[i];
    }
    b->n_pending--;
    if (!b->n_pending && !(b->resetting && setup_next(b))) {
        if (b->resetting) {
            reset_done(b);
        }
        release_held(b);
    }
    return 1;
}

static void poll_host(NgBtModule *b)
{
    u8 pkt[NG_BT_PKT_MAX + 1];
    int n, guard = 64;
    while (using_host(b) && guard-- > 0 && b->queue_n < NG_BT_QUEUE) {
        n = b->host->recv(b->host->ctx, pkt, sizeof pkt);
        if (n < 0) {
            host_lost(b);
            break;
        }
        if (n == 0) {
            break;
        }
        log_packet("<<", pkt, (unsigned)n);
        if (!(b->ctrl & 1u)) {
            continue; /* the module is held in reset */
        }
        if (pkt[0] == NG_HCI_EVENT && n >= 3 && bridge_event(b, pkt, (unsigned)n)) {
            continue;
        }
        if (pkt[0] == NG_HCI_SCO) {
            continue;
        }
        to_phone(b, pkt, (unsigned)n);
    }
}

static void reset_released(NgBtModule *b, u64 now)
{
    b->in_flight = b->scan = b->inquiry = b->asking = 0;
    b->links = 0;
    if (!using_host(b)) {
        b->reset_at = now + us_to_cycles(b, RESET_US);
        return;
    }
    b->n_pending = 0;
    b->n_held = 0;
    b->resetting = 1;
    b->setup = 0;
    setup_next(b);
    b->poll_at = now;
}

/* A whole message from the phone. */
static void from_phone(NgBtModule *b, unsigned len)
{
    u8 pkt[NG_BT_PKT_MAX + 1];
    unsigned op, n;
    if (len > b->in_len) {
        len = b->in_len;
    }
    if (len < 3 || len - 1u > NG_BT_PKT_MAX) {
        ng_log(NG_LOG_WARN, "bt: message of %u bytes from the phone dropped", len);
        return;
    }
    /* [type][0][packet] becomes the H4 packet [type][packet] */
    pkt[0] = b->in[0];
    memcpy(pkt + 1, b->in + 2, len - 2u);
    n = len - 1u;
    log_packet(">", pkt, n);
    if (pkt[0] != NG_HCI_COMMAND) {
        if (using_host(b) && pkt[0] == NG_HCI_ACL) {
            host_send(b, pkt, n);
        } else {
            ng_log(NG_LOG_DEBUG, "bt: packet type %u from the phone dropped", pkt[0]);
        }
        return;
    }
    if (n < 4) {
        return;
    }
    op = pkt[1] | ((unsigned)pkt[2] << 8);
    track_command(b, pkt, n);
    if (!using_host(b) || (op >> 10) == OGF_VENDOR) {
        standin_command(b, pkt, n);
    } else if (b->n_pending) {
        if (b->n_held < NG_BT_HELD && n <= sizeof b->held[0]) {
            memcpy(b->held[b->n_held], pkt, n);
            b->held_len[b->n_held++] = (u16)n;
        }
    } else {
        host_send(b, pkt, n);
    }
}

/* --- the module's own firmware ------------------------------------------
 *
 * With firmware attached, the link registers are btcpu.c's and its
 * processor runs beside the phone's, but only while the phone has
 * Bluetooth on: from the release of reset until the module reports it
 * done, while ng_bt_active, and for FW_LINGER_US after each access to the
 * link, so that an exchange finishes. Otherwise the processor and its
 * clocks stand still. That is the emulator's saving, not the module's
 * behaviour. The packets are only listened to here, for ng_bt_active. */
#define FW_SLICE_US  50u
#define FW_LINGER_US 50000u

static int fw_running(const NgBtModule *b, u64 now)
{
    return b->fw && !b->fw_dead && (b->ctrl & 1u) && (b->fw_starting || ng_bt_active(b) || now < b->fw_until);
}

/* Brings the module's processor up to the phone's cycle now. */
static void fw_sync(NgBtModule *b, u64 now)
{
    int on = fw_running(b, b->fw_at);
    ArmStop st;
    u16 raised;
    if (on != b->fw_on) {
        b->fw_on = (u8)on;
        ng_log(NG_LOG_DEBUG, "bt: module firmware %s at cycle %llu", on ? "runs" : "stands still",
               (unsigned long long)now);
    }
    if (!on || !b->hz) {
        b->fw_at = now;
        b->fw_target = b->fw->cpu.cycles;
        return;
    }
    if (now > b->fw_at) {
        u64 n = (now - b->fw_at) * NG_BTCPU_HZ / b->hz;
        b->fw_at += n * b->hz / NG_BTCPU_HZ;
        b->fw_target += n;
    }
    if (b->fw_target > b->fw->cpu.cycles) {
        st = ng_btcpu_run(b->fw, b->fw_target - b->fw->cpu.cycles);
        if (st != ARM_STOP_NONE && st != ARM_STOP_BUDGET) {
            ng_log(NG_LOG_WARN, "bt: the module's firmware stopped (%d) at %08X", (int)st, b->fw->cpu.pc);
            b->fw_dead = 1;
        }
    }
    raised = b->fw->ph_new;
    b->fw->ph_new = 0;
    if (raised & ST_RESET) {
        b->fw_starting = 0;
        b->fw_until = now + us_to_cycles(b, FW_LINGER_US);
    }
    if (raised && b->irq) {
        b->irq(b->irq_ctx);
    }
}

/* A link message [type][0][packet] as the H4 packet; 0 if too short. */
static unsigned link_packet(const u8 *msg, unsigned len, u8 *pkt)
{
    if (len < 3 || len - 1u > NG_BT_PKT_MAX) {
        return 0;
    }
    pkt[0] = msg[0];
    memcpy(pkt + 1, msg + 2, len - 2u);
    return len - 1u;
}

static u16 fw_read(NgBtModule *b, u32 reg, u64 now)
{
    u8 pkt[NG_BT_PKT_MAX + 1];
    unsigned n;
    u16 v;
    fw_sync(b, now);
    v = ng_btcpu_link_read(b->fw, reg);
    b->fw_until = now + us_to_cycles(b, FW_LINGER_US);
    if (reg == 1) {
        b->out_len = v <= sizeof b->out ? v : 0;
        b->out_pos = 0;
    } else if (reg == 0 && b->out_pos < b->out_len) {
        b->out[b->out_pos++] = (u8)(v >> 8);
        if (b->out_pos < b->out_len) {
            b->out[b->out_pos++] = (u8)v;
        }
        if (b->out_pos == b->out_len) {
            n = link_packet(b->out, b->out_len, pkt);
            b->out_len = b->out_pos = 0;
            if (n) {
                log_packet("<", pkt, n);
                track_event(b, pkt, n);
            }
        }
    }
    return v;
}

static void fw_write(NgBtModule *b, u32 reg, u16 v, u64 now)
{
    u8 pkt[NG_BT_PKT_MAX + 1];
    unsigned n;
    fw_sync(b, now);
    b->fw_until = now + us_to_cycles(b, FW_LINGER_US);
    if (reg == 6) {
        if (!(b->ctrl & 1u) && (v & 1u)) {
            ng_btcpu_reset(b->fw);
            b->fw_target = b->fw->cpu.cycles;
            b->fw_starting = 1;
            b->fw_dead = 0;
            b->in_flight = b->scan = b->inquiry = b->asking = 0;
            b->links = 0;
            b->in_len = b->out_len = b->out_pos = 0;
        }
        if ((b->ctrl ^ v) & 1u) {
            ng_log(NG_LOG_DEBUG, "bt: module %s reset", (v & 1u) ? "out of" : "held in");
        }
        b->ctrl = v;
        return;
    }
    if (!(b->ctrl & 1u)) {
        return;
    }
    if (reg == 0 && b->in_len + 2u <= sizeof b->in) {
        b->in[b->in_len++] = (u8)(v >> 8);
        b->in[b->in_len++] = (u8)v;
    } else if (reg == 8 && (v & 0xC000u) == 0x8000u) {
        b->in_len = 0;
    } else if (reg == 8 && (v & 0xC000u) == 0xC000u) {
        n = v & 0x3FFFu;
        n = link_packet(b->in, n < b->in_len ? n : b->in_len, pkt);
        b->in_len = 0;
        if (n) {
            log_packet(">", pkt, n);
            if (pkt[0] == NG_HCI_COMMAND && n >= 4) {
                track_command(b, pkt, n);
            }
        }
    }
    ng_btcpu_link_write(b->fw, reg, v);
}

/* --- link registers ---------------------------------------------------- */

u16 ng_bt_read(NgBtModule *b, u32 reg, u64 now)
{
    u16 v = 0;
    if (b->fw) {
        return fw_read(b, reg, now);
    }
    switch (reg) {
    case 0:
        if (b->out_pos < b->out_len) {
            v = (u16)(b->out[b->out_pos] << 8);
        }
        b->out_pos++;
        if (b->out_pos < b->out_len) {
            v |= b->out[b->out_pos];
        }
        b->out_pos++;
        if (b->out_pos >= b->out_len) {
            b->status = (u16)(b->status & ~ST_MESSAGE);
            start_message(b);
        }
        break;
    case 1:
        v = b->out_len;
        b->len_read = 1;
        break;
    case 6:
        v = (u16)(b->status | ((b->ctrl & 1u) ? ST_AWAKE : 0u));
        break;
    case 8:
        v = b->hdr;
        b->status = (u16)(b->status & ~ST_HEADER);
        break;
    case 9:
        v = b->reason;
        b->status = (u16)(b->status & ~ST_RESET);
        break;
    default:
        break;
    }
    return v;
}

void ng_bt_write(NgBtModule *b, u32 reg, u16 v, u64 now)
{
    if (b->fw) {
        fw_write(b, reg, v, now);
        return;
    }
    switch (reg) {
    case 0:
        if (b->in_len + 2u <= sizeof b->in) {
            b->in[b->in_len++] = (u8)(v >> 8);
            b->in[b->in_len++] = (u8)v;
        }
        break;
    case 6:
        if ((b->ctrl ^ v) & 1u) {
            ng_log(NG_LOG_DEBUG, "bt: module %s reset", (v & 1u) ? "out of" : "held in");
        }
        if (!(b->ctrl & 1u) && (v & 1u)) {
            b->ctrl = v;
            reset_released(b, now);
        }
        b->ctrl = v;
        break;
    case 8:
        if ((v & 0xC000u) == 0x8000u) { /* the phone wants to send */
            b->in_len = 0;
        } else if ((v & 0xC000u) == 0xC000u) { /* the phone has sent */
            b->hdr = (u16)(0x4000u | (v & 0x3FFFu));
            bt_raise(b, ST_HEADER);
            from_phone(b, v & 0x3FFFu);
            b->in_len = 0;
        }
        break;
    case 10:
        if (v & 0x8000u) {
            b->status = (u16)(b->status & ~ST_RESET);
            b->wake_at = now + us_to_cycles(b, WAKE_US);
        }
        break;
    default:
        break;
    }
}

void ng_bt_advance(NgBtModule *b, u64 now)
{
    if (b->fw) {
        if (b->fw_on || fw_running(b, now)) {
            fw_sync(b, now);
        }
        return;
    }
    if (b->reset_at && now >= b->reset_at) {
        b->reset_at = 0;
        reset_done(b);
    }
    if (b->wake_at && now >= b->wake_at) {
        b->wake_at = 0;
        b->hdr = GRANT; /* go ahead */
        bt_raise(b, ST_HEADER);
    }
    if (using_host(b) && ng_bt_active(b) && now >= b->poll_at) {
        poll_host(b);
        b->poll_at = now + us_to_cycles(b, POLL_US);
        if (b->resetting && !using_host(b)) {
            reset_done(b); /* the stand-in finishes it */
        }
    }
}

u64 ng_bt_next_event(const NgBtModule *b)
{
    u64 best = ~(u64)0;
    if (b->fw) {
        return fw_running(b, b->fw_at) ? b->fw_at + us_to_cycles(b, FW_SLICE_US) : best;
    }
    if (b->reset_at && b->reset_at < best) {
        best = b->reset_at;
    }
    if (b->wake_at && b->wake_at < best) {
        best = b->wake_at;
    }
    if (using_host(b) && ng_bt_active(b) && b->poll_at < best) {
        best = b->poll_at;
    }
    return best;
}

void ng_bt_attach(NgBtModule *b, const NgBtHost *host)
{
    b->host = host;
    b->host_lost = 0;
    if (host) {
        ng_log(NG_LOG_INFO, "bt: the phone's Bluetooth uses %s", host->name);
    }
}

void ng_bt_attach_firmware(NgBtModule *b, struct NgBtCpu *fw)
{
    b->fw = fw;
    if (fw) {
        b->host = NULL;
        ng_log(NG_LOG_INFO, "bt: the Bluetooth module runs its own firmware");
    }
}

void ng_bt_reset(NgBtModule *b)
{
    struct NgBtCpu *fw = b->fw;
    u8 addr[6];
    const NgBtHost *host = b->host;
    NgBtIrq *irq = b->irq;
    void *irq_ctx = b->irq_ctx;
    u32 hz = b->hz;
    memcpy(addr, b->addr, sizeof addr);
    memset(b, 0, sizeof *b);
    memcpy(b->addr, addr, sizeof addr);
    b->host = host;
    b->fw = fw;
    b->irq = irq;
    b->irq_ctx = irq_ctx;
    b->hz = hz;
}
