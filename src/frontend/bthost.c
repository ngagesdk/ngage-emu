/* ngage-emu: the host's own Bluetooth controller, see bthost.h.
 *
 * USB (Bluetooth Core, Vol 4 Part B): commands go out as class requests
 * on the control endpoint (bmRequestType 0x20, bRequest 0, wIndex the
 * interface), events come in on the interrupt IN endpoint and ACL data on
 * the bulk endpoints of interface 0 (class E0h, subclass 01h, protocol
 * 01h). A transfer may hold part of a packet, so the bytes of each pipe
 * are joined and cut into packets by their headers. On Windows the
 * controller must be bound to WinUSB (for example with Zadig), which
 * takes it from Windows' own Bluetooth stack while it is.
 *
 * Linux: the HCI user channel (HCI_CHANNEL_USER) gives one program the
 * whole controller; reads and writes are H4 packets.
 *
 * TCP: a stream of H4 packets, each starting with its type byte. */
#include "bthost.h"

#include "btwsl.h"
#include "log.h"

#include <SDL3/SDL.h>
#include <SDL3_net/SDL_net.h>

#ifdef _WIN32
#include <windows.h>
/* After windows.h, which they need. */
#include <setupapi.h>
#include <winusb.h>
#elif defined(__linux__)
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#define STREAM_MAX (NG_BT_PKT_MAX * 2u)

/* Length of the whole packet at s (type byte included when typed), 0 when
 * its header is not all there, ~0 for an unknown type. */
static unsigned packet_len(const u8 *s, unsigned n, unsigned type)
{
    unsigned t = type ? type : (n ? s[0] : 0u), h = type ? 0u : 1u;
    if (!n) {
        return 0;
    }
    switch (t) {
    case NG_HCI_COMMAND:
        return n >= h + 3u ? h + 3u + s[h + 2] : 0u;
    case NG_HCI_ACL:
        return n >= h + 4u ? h + 4u + (s[h + 2] | ((unsigned)s[h + 3] << 8)) : 0u;
    case NG_HCI_SCO:
        return n >= h + 3u ? h + 3u + s[h + 2] : 0u;
    case NG_HCI_EVENT:
        return n >= h + 2u ? h + 2u + s[h + 1] : 0u;
    default:
        return ~0u;
    }
}

int ng_bthost_take(u8 *s, unsigned *n, unsigned type, u8 *pkt, unsigned cap)
{
    unsigned len = packet_len(s, *n, type), out;
    if (len == ~0u || len > STREAM_MAX) {
        *n = 0;
        return -1;
    }
    if (!len || len > *n) {
        return 0;
    }
    out = len + (type ? 1u : 0u);
    if (out > cap) {
        *n = 0;
        return -1;
    }
    if (type) {
        pkt[0] = (u8)type;
        SDL_memcpy(pkt + 1, s, len);
    } else {
        SDL_memcpy(pkt, s, len);
    }
    SDL_memmove(s, s + len, *n - len);
    *n -= len;
    return (int)out;
}

typedef enum
{
    LINK_TCP,
    LINK_USB,
    LINK_HCI
} LinkKind;

struct NgBtHostLink
{
    NgBtHost host;
    LinkKind kind;
    char name[96];
    /* bytes read, not yet a whole packet: [0] events or a typed stream,
     * [1] ACL data (USB) */
    u8 s[2][STREAM_MAX];
    unsigned sn[2];
    NET_StreamSocket *tcp;
    NgBtWsl *wsl; /* the TCP link goes to a controller lent to WSL */
#ifdef _WIN32
    HANDLE file;
    WINUSB_INTERFACE_HANDLE usb;
    UCHAR iface, ep_event, ep_acl_in, ep_acl_out;
    OVERLAPPED ov[2];
    u8 rd[2][1024];
    u8 wr[NG_BT_PKT_MAX]; /* the packet going out: WinUSB takes no const data */
    int reading[2];
#elif defined(__linux__)
    int fd;
#endif
};

/* --- TCP -------------------------------------------------------------- */

static int tcp_send(void *ctx, const u8 *pkt, unsigned len)
{
    NgBtHostLink *l = (NgBtHostLink *)ctx;
    return NET_WriteToStreamSocket(l->tcp, pkt, (int)len) ? 1 : 0;
}

static int tcp_recv(void *ctx, u8 *buf, unsigned cap)
{
    NgBtHostLink *l = (NgBtHostLink *)ctx;
    int got, k = ng_bthost_take(l->s[0], &l->sn[0], 0, buf, cap);
    if (k) {
        return k;
    }
    got = NET_ReadFromStreamSocket(l->tcp, l->s[0] + l->sn[0], (int)(sizeof l->s[0] - l->sn[0]));
    if (got < 0) {
        return -1;
    }
    l->sn[0] += (unsigned)got;
    return ng_bthost_take(l->s[0], &l->sn[0], 0, buf, cap);
}

static int open_tcp(NgBtHostLink *l, const char *spec, char *err, int errlen)
{
    char host[64];
    const char *colon = SDL_strrchr(spec, ':');
    NET_Address *addr;
    int port;
    if (!colon || colon == spec || (size_t)(colon - spec) >= sizeof host || (port = SDL_atoi(colon + 1)) <= 0 ||
        port > 65535) {
        SDL_snprintf(err, (size_t)errlen, "give tcp:HOST:PORT");
        return 0;
    }
    SDL_memcpy(host, spec, (size_t)(colon - spec));
    host[colon - spec] = 0;
    if (!NET_Init()) {
        SDL_snprintf(err, (size_t)errlen, "SDL_net: %s", SDL_GetError());
        return 0;
    }
    addr = NET_ResolveHostname(host);
    if (!addr || NET_WaitUntilResolved(addr, 3000) != NET_SUCCESS) {
        SDL_snprintf(err, (size_t)errlen, "cannot resolve %s", host);
        if (addr) {
            NET_UnrefAddress(addr);
        }
        NET_Quit();
        return 0;
    }
    l->tcp = NET_CreateClient(addr, (Uint16)port, 0);
    NET_UnrefAddress(addr);
    if (!l->tcp || NET_WaitUntilConnected(l->tcp, 3000) != NET_SUCCESS) {
        SDL_snprintf(err, (size_t)errlen, "cannot connect to %s: %s", spec, SDL_GetError());
        if (l->tcp) {
            NET_DestroyStreamSocket(l->tcp);
            l->tcp = NULL;
        }
        NET_Quit();
        return 0;
    }
    l->kind = LINK_TCP;
    l->host.send = tcp_send;
    l->host.recv = tcp_recv;
    SDL_snprintf(l->name, sizeof l->name, "the Bluetooth controller at %s", spec);
    return 1;
}

/* --- USB through WinUSB (Windows) -------------------------------------- */

#ifdef _WIN32
/* A WinUSB device: its interface path, ids and the interface it is. */
typedef struct UsbFound
{
    WCHAR path[512];
    unsigned vid, pid, mi;
} UsbFound;

static int parse_guid(const WCHAR *s, GUID *g)
{
    unsigned v[11];
    int i;
    char a[64];
    for (i = 0; i < 63 && s[i]; i++) {
        a[i] = (char)s[i];
    }
    a[i] = 0;
    if (SDL_sscanf(a, "{%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                   &v[7], &v[8], &v[9], &v[10]) != 11) {
        return 0;
    }
    g->Data1 = v[0];
    g->Data2 = (unsigned short)v[1];
    g->Data3 = (unsigned short)v[2];
    for (i = 0; i < 8; i++) {
        g->Data4[i] = (unsigned char)v[3 + i];
    }
    return 1;
}

/* The interface path of the device with this instance id, through the
 * interface GUID WinUSB's installation gave it. */
static int usb_path(HKEY key, const WCHAR *inst, WCHAR *path, DWORD cap)
{
    WCHAR guids[512];
    DWORD type, size = sizeof guids - sizeof(WCHAR);
    GUID g;
    HDEVINFO set;
    SP_DEVICE_INTERFACE_DATA ifd;
    SP_DEVINFO_DATA dev;
    DWORD i;
    int found = 0;
    SDL_memset(guids, 0, sizeof guids);
    if (RegQueryValueExW(key, L"DeviceInterfaceGUIDs", NULL, &type, (BYTE *)guids, &size) != ERROR_SUCCESS) {
        size = sizeof guids - sizeof(WCHAR);
        if (RegQueryValueExW(key, L"DeviceInterfaceGUID", NULL, &type, (BYTE *)guids, &size) != ERROR_SUCCESS) {
            return 0;
        }
    }
    if (!parse_guid(guids, &g)) {
        return 0;
    }
    set = SetupDiGetClassDevsW(&g, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) {
        return 0;
    }
    ifd.cbSize = sizeof ifd;
    for (i = 0; !found && SetupDiEnumDeviceInterfaces(set, NULL, &g, i, &ifd); i++) {
        WCHAR id[256];
        union
        {
            SP_DEVICE_INTERFACE_DETAIL_DATA_W d;
            BYTE raw[sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) + 512 * sizeof(WCHAR)];
        } detail;
        detail.d.cbSize = sizeof detail.d;
        dev.cbSize = sizeof dev;
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, &detail.d, sizeof detail, NULL, &dev) ||
            !SetupDiGetDeviceInstanceIdW(set, &dev, id, 256, NULL) || lstrcmpiW(id, inst)) {
            continue;
        }
        if ((DWORD)lstrlenW(detail.d.DevicePath) < cap) {
            lstrcpyW(path, detail.d.DevicePath);
            found = 1;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

/* Finds the USB devices bound to WinUSB. Returns how many (at most max). */
static int usb_find(UsbFound *out, int max)
{
    HDEVINFO set = SetupDiGetClassDevsW(NULL, L"USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA dev;
    DWORD i;
    int n = 0;
    if (set == INVALID_HANDLE_VALUE) {
        return 0;
    }
    dev.cbSize = sizeof dev;
    for (i = 0; n < max && SetupDiEnumDeviceInfo(set, i, &dev); i++) {
        WCHAR service[64], inst[256];
        char a[256];
        const char *p;
        int k;
        HKEY key;
        if (!SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_SERVICE, NULL, (BYTE *)service, sizeof service,
                                               NULL) ||
            lstrcmpiW(service, L"WinUSB") || !SetupDiGetDeviceInstanceIdW(set, &dev, inst, 256, NULL)) {
            continue;
        }
        for (k = 0; k < 255 && inst[k]; k++) {
            a[k] = (char)inst[k];
        }
        a[k] = 0;
        p = SDL_strstr(a, "VID_");
        if (!p || SDL_sscanf(p, "VID_%4x&PID_%4x", &out[n].vid, &out[n].pid) != 2) {
            continue;
        }
        p = SDL_strstr(a, "MI_");
        out[n].mi = p ? (unsigned)SDL_strtoul(p + 3, NULL, 16) : 0u;
        key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) {
            continue;
        }
        if (usb_path(key, inst, out[n].path, 512)) {
            n++;
        }
        RegCloseKey(key);
    }
    SetupDiDestroyDeviceInfoList(set);
    return n;
}

#define USB_SEND_MS 5000u

/* Opens a WinUSB device; returns 1 when it is a Bluetooth controller. */
static int usb_open(NgBtHostLink *l, const WCHAR *path)
{
    USB_INTERFACE_DESCRIPTOR d;
    WINUSB_PIPE_INFORMATION pipe;
    UCHAR i;
    l->file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
    if (l->file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    if (!WinUsb_Initialize(l->file, &l->usb)) {
        CloseHandle(l->file);
        l->file = INVALID_HANDLE_VALUE;
        return 0;
    }
    l->ep_event = l->ep_acl_in = l->ep_acl_out = 0;
    if (WinUsb_QueryInterfaceSettings(l->usb, 0, &d) && d.bInterfaceClass == 0xE0 && d.bInterfaceSubClass == 0x01 &&
        d.bInterfaceProtocol == 0x01) {
        l->iface = d.bInterfaceNumber;
        for (i = 0; i < d.bNumEndpoints && WinUsb_QueryPipe(l->usb, 0, i, &pipe); i++) {
            int in = (pipe.PipeId & 0x80) != 0;
            if (pipe.PipeType == UsbdPipeTypeInterrupt && in) {
                l->ep_event = pipe.PipeId;
            } else if (pipe.PipeType == UsbdPipeTypeBulk) {
                *(in ? &l->ep_acl_in : &l->ep_acl_out) = pipe.PipeId;
            }
        }
    }
    if (l->ep_event && l->ep_acl_in && l->ep_acl_out) {
        /* The phone waits while a packet goes out: not for ever, should the
           controller stop taking them (the control pipe has 5 s already). */
        ULONG ms = USB_SEND_MS;
        (void)WinUsb_SetPipePolicy(l->usb, l->ep_acl_out, PIPE_TRANSFER_TIMEOUT, sizeof ms, &ms);
        return 1;
    }
    WinUsb_Free(l->usb);
    CloseHandle(l->file);
    l->usb = NULL;
    l->file = INVALID_HANDLE_VALUE;
    return 0;
}

/* Waits for an overlapped WinUSB call that has been started. */
static int usb_finish(NgBtHostLink *l, BOOL ok, OVERLAPPED *ov)
{
    ULONG done = 0;
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        ok = WinUsb_GetOverlappedResult(l->usb, ov, &done, TRUE);
    }
    CloseHandle(ov->hEvent);
    return ok ? 1 : 0;
}

static int usb_send(void *ctx, const u8 *pkt, unsigned len)
{
    NgBtHostLink *l = (NgBtHostLink *)ctx;
    OVERLAPPED ov;
    if (len < 2) {
        return 1;
    }
    if (len - 1u > sizeof l->wr) {
        return 0;
    }
    SDL_memcpy(l->wr, pkt + 1, len - 1u);
    SDL_memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) {
        return 0; /* without it a transfer cannot be waited for */
    }
    if (pkt[0] == NG_HCI_COMMAND) {
        WINUSB_SETUP_PACKET setup;
        setup.RequestType = 0x20; /* class request to the interface's device */
        setup.Request = 0;
        setup.Value = 0;
        setup.Index = l->iface;
        setup.Length = (USHORT)(len - 1u);
        return usb_finish(l, WinUsb_ControlTransfer(l->usb, setup, l->wr, len - 1u, NULL, &ov), &ov);
    }
    if (pkt[0] != NG_HCI_ACL) {
        CloseHandle(ov.hEvent);
        return 1; /* SCO is on the isochronous interface, not used */
    }
    return usb_finish(l, WinUsb_WritePipe(l->usb, l->ep_acl_out, l->wr, len - 1u, NULL, &ov), &ov);
}

/* Collects what pipe k has read, and starts its next read. Returns 0 when
 * the device has gone. */
static int usb_pump(NgBtHostLink *l, int k)
{
    ULONG got = 0;
    for (;;) {
        if (l->reading[k]) {
            if (!WinUsb_GetOverlappedResult(l->usb, &l->ov[k], &got, FALSE)) {
                DWORD e = GetLastError();
                if (e == ERROR_IO_INCOMPLETE) {
                    return 1;
                }
                l->reading[k] = 0;
                return e == ERROR_OPERATION_ABORTED ? 1 : 0;
            }
            l->reading[k] = 0;
            if (got > sizeof l->s[k] - l->sn[k]) {
                got = (ULONG)(sizeof l->s[k] - l->sn[k]);
            }
            SDL_memcpy(l->s[k] + l->sn[k], l->rd[k], got);
            l->sn[k] += got;
        }
        ResetEvent(l->ov[k].hEvent);
        if (!WinUsb_ReadPipe(l->usb, k ? l->ep_acl_in : l->ep_event, l->rd[k], sizeof l->rd[k], NULL, &l->ov[k])) {
            if (GetLastError() != ERROR_IO_PENDING) {
                return 0;
            }
        }
        l->reading[k] = 1;
    }
}

static int usb_recv(void *ctx, u8 *buf, unsigned cap)
{
    NgBtHostLink *l = (NgBtHostLink *)ctx;
    int k, r;
    for (k = 0; k < 2; k++) {
        r = ng_bthost_take(l->s[k], &l->sn[k], k ? NG_HCI_ACL : NG_HCI_EVENT, buf, cap);
        if (r) {
            return r;
        }
    }
    for (k = 0; k < 2; k++) {
        if (!usb_pump(l, k)) {
            return -1;
        }
    }
    for (k = 0; k < 2; k++) {
        r = ng_bthost_take(l->s[k], &l->sn[k], k ? NG_HCI_ACL : NG_HCI_EVENT, buf, cap);
        if (r) {
            return r;
        }
    }
    return 0;
}

static int open_usb(NgBtHostLink *l, const char *spec, char *err, int errlen)
{
    UsbFound found[16];
    unsigned vid = 0, pid = 0;
    int n, i, k;
    if (*spec && SDL_sscanf(spec, ":%4x:%4x", &vid, &pid) != 2) {
        SDL_snprintf(err, (size_t)errlen, "give usb or usb:VVVV:PPPP (hexadecimal vendor and product id)");
        return 0;
    }
    n = usb_find(found, 16);
    for (i = 0; i < n; i++) {
        if ((*spec && (found[i].vid != vid || found[i].pid != pid)) || found[i].mi) {
            continue;
        }
        if (usb_open(l, found[i].path)) {
            break;
        }
    }
    if (i == n) {
        SDL_snprintf(err, (size_t)errlen,
                     "no USB Bluetooth controller bound to WinUSB%s (bind one with Zadig; Windows can then "
                     "no longer use it)",
                     *spec ? " with that id" : "");
        return 0;
    }
    for (k = 0; k < 2; k++) {
        l->ov[k].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    if (!l->ov[0].hEvent || !l->ov[1].hEvent) {
        for (k = 0; k < 2; k++) {
            if (l->ov[k].hEvent) {
                CloseHandle(l->ov[k].hEvent);
            }
        }
        WinUsb_Free(l->usb);
        CloseHandle(l->file);
        l->usb = NULL;
        l->file = INVALID_HANDLE_VALUE;
        SDL_snprintf(err, (size_t)errlen, "out of memory");
        return 0;
    }
    l->kind = LINK_USB;
    l->host.send = usb_send;
    l->host.recv = usb_recv;
    SDL_snprintf(l->name, sizeof l->name, "the USB Bluetooth controller %04X:%04X", found[i].vid, found[i].pid);
    return 1;
}

static void close_usb(NgBtHostLink *l)
{
    int k;
    WinUsb_AbortPipe(l->usb, l->ep_event);
    WinUsb_AbortPipe(l->usb, l->ep_acl_in);
    for (k = 0; k < 2; k++) {
        ULONG got;
        if (l->reading[k]) {
            WinUsb_GetOverlappedResult(l->usb, &l->ov[k], &got, TRUE);
        }
        CloseHandle(l->ov[k].hEvent);
    }
    WinUsb_Free(l->usb);
    CloseHandle(l->file);
}

static int list_usb(char *out, int cap)
{
    UsbFound found[16];
    NgBtHostLink probe;
    int n = usb_find(found, 16), i, shown = 0;
    size_t at;
    for (i = 0; i < n; i++) {
        if (found[i].mi) {
            continue;
        }
        SDL_memset(&probe, 0, sizeof probe);
        if (!usb_open(&probe, found[i].path)) {
            continue;
        }
        WinUsb_Free(probe.usb);
        CloseHandle(probe.file);
        at = SDL_strlen(out);
        SDL_snprintf(out + at, (size_t)cap - at, "usb:%04X:%04X  USB Bluetooth controller on WinUSB\n", found[i].vid,
                     found[i].pid);
        shown++;
    }
    return shown;
}

/* Whether a list of ids (each ended by a 0, the list by another) has a USB
 * Bluetooth controller's class. */
static int has_bt_class(const WCHAR *ids)
{
    for (; *ids; ids += lstrlenW(ids) + 1) {
        if (!lstrcmpiW(ids, L"USB\\Class_E0&SubClass_01&Prot_01")) {
            return 1;
        }
    }
    return 0;
}

/* Lists the controllers another driver has, or only the instance ids of all
 * but those on WinUSB. */
static int list_usb_held(char *out, int cap, int ids_only)
{
    HDEVINFO set = SetupDiGetClassDevsW(NULL, L"USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA dev;
    DWORD i;
    int n = 0;
    if (set == INVALID_HANDLE_VALUE) {
        return 0;
    }
    dev.cbSize = sizeof dev;
    for (i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
        WCHAR ids[1024], service[64], inst[256], name[128];
        char id[256], text[256], driver[128];
        const char *p;
        unsigned vid, pid;
        size_t at;
        SDL_memset(ids, 0, sizeof ids);
        SDL_memset(service, 0, sizeof service);
        if (!SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_COMPATIBLEIDS, NULL, (BYTE *)ids,
                                               sizeof ids - 2 * sizeof(WCHAR), NULL) ||
            !has_bt_class(ids) || !SetupDiGetDeviceInstanceIdW(set, &dev, inst, 256, NULL)) {
            continue;
        }
        SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_SERVICE, NULL, (BYTE *)service, sizeof service, NULL);
        if (!lstrcmpiW(service, L"WinUSB")) {
            continue;
        }
        if (!SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, NULL, (BYTE *)name, sizeof name, NULL) &&
            !SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_DEVICEDESC, NULL, (BYTE *)name, sizeof name, NULL)) {
            lstrcpyW(name, L"USB Bluetooth controller");
        }
        WideCharToMultiByte(CP_UTF8, 0, inst, -1, id, sizeof id, NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, service, -1, driver, sizeof driver, NULL, NULL);
        if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, text, sizeof text, NULL, NULL)) {
            text[0] = 0;
        }
        if (ids_only) {
            at = SDL_strlen(out);
            SDL_snprintf(out + at, (size_t)cap - at, "%s\n", id);
            n++;
            continue;
        }
        p = SDL_strstr(id, "VID_");
        if (!p || SDL_sscanf(p, "VID_%4x&PID_%4x", &vid, &pid) != 2) {
            continue;
        }
        at = SDL_strlen(out);
        SDL_snprintf(out + at, (size_t)cap - at, "%04X:%04X  %s (driver: %s)\n", vid, pid, text,
                     driver[0] ? driver : "none");
        n++;
    }
    SetupDiDestroyDeviceInfoList(set);
    return n;
}
#endif

/* --- Linux HCI user channel -------------------------------------------- */

#ifdef __linux__
#define NG_AF_BLUETOOTH    31
#define NG_BTPROTO_HCI     1
#define NG_HCI_CHANNEL_USR 1

struct ng_sockaddr_hci
{
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

static int hci_send(void *ctx, const u8 *pkt, unsigned len)
{
    NgBtHostLink *l = (NgBtHostLink *)ctx;
    return write(l->fd, pkt, len) == (ssize_t)len ? 1 : 0;
}

static int hci_recv(void *ctx, u8 *buf, unsigned cap)
{
    NgBtHostLink *l = (NgBtHostLink *)ctx;
    ssize_t n = read(l->fd, buf, cap);
    if (n < 0) {
        return errno == EAGAIN || errno == EINTR ? 0 : -1;
    }
    return n == 0 ? -1 : (int)n;
}

static int open_hci(NgBtHostLink *l, const char *spec, char *err, int errlen)
{
    struct ng_sockaddr_hci a;
    int dev = SDL_atoi(spec);
    l->fd = socket(NG_AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, NG_BTPROTO_HCI);
    if (l->fd < 0) {
        SDL_snprintf(err, (size_t)errlen, "no Bluetooth sockets: %s", strerror(errno));
        return 0;
    }
    SDL_memset(&a, 0, sizeof a);
    a.hci_family = NG_AF_BLUETOOTH;
    a.hci_dev = (unsigned short)dev;
    a.hci_channel = NG_HCI_CHANNEL_USR;
    if (bind(l->fd, (struct sockaddr *)&a, sizeof a) < 0) {
        SDL_snprintf(err, (size_t)errlen, "cannot take hci%d: %s (it must be down: \"btmgmt -i hci%d power off\" or "
                                          "\"hciconfig hci%d down\"; the emulator needs CAP_NET_ADMIN)",
                     dev, strerror(errno), dev, dev);
        close(l->fd);
        return 0;
    }
    fcntl(l->fd, F_SETFL, fcntl(l->fd, F_GETFL) | O_NONBLOCK);
    l->kind = LINK_HCI;
    l->host.send = hci_send;
    l->host.recv = hci_recv;
    SDL_snprintf(l->name, sizeof l->name, "the Bluetooth controller hci%d", dev);
    return 1;
}

static int list_hci(char *out, int cap)
{
    int i, n = 0;
    for (i = 0; i < 16; i++) {
        char path[64];
        size_t at;
        SDL_snprintf(path, sizeof path, "/sys/class/bluetooth/hci%d", i);
        if (access(path, F_OK)) {
            continue;
        }
        at = SDL_strlen(out);
        SDL_snprintf(out + at, (size_t)cap - at, "hci%d\n", i);
        n++;
    }
    return n;
}
#endif

/* --- the PC's own controller through WSL -------------------------------- */

/* The bus id in wsl[:BUSID], or NULL when where is something else. */
static const char *wsl_busid(const char *where)
{
    if (SDL_strncasecmp(where, "wsl", 3) || (where[3] && where[3] != ':')) {
        return NULL;
    }
    return where[3] ? where + 4 : "";
}

static void wsl_ids(char *out, int cap)
{
    out[0] = 0;
#ifdef _WIN32
    list_usb_held(out, cap, 1);
#else
    (void)cap;
#endif
}

static int open_wsl(NgBtHostLink *l, const char *busid, char *err, int errlen)
{
    char ids[1024], addr[32];
    wsl_ids(ids, (int)sizeof ids);
    l->wsl = ng_btwsl_start(busid, ids, err, errlen);
    if (!l->wsl) {
        return 0;
    }
    SDL_snprintf(addr, sizeof addr, "127.0.0.1:%d", NG_BTWSL_PORT);
    if (!open_tcp(l, addr, err, errlen)) {
        ng_btwsl_stop(l->wsl);
        return 0;
    }
    SDL_snprintf(l->name, sizeof l->name, "the PC's Bluetooth controller, through WSL");
    return 1;
}

/* --- opening ----------------------------------------------------------- */

NgBtHostLink *ng_bthost_open(const char *where, char *err, int errlen)
{
    NgBtHostLink *l;
    int ok = 0;
    err[0] = 0;
    if (!where || !*where || !SDL_strcasecmp(where, "off")) {
        return NULL;
    }
    l = (NgBtHostLink *)SDL_calloc(1, sizeof *l);
    if (!l) {
        SDL_snprintf(err, (size_t)errlen, "out of memory");
        return NULL;
    }
    l->host.ctx = l;
    l->host.name = l->name;
    if (!SDL_strncasecmp(where, "tcp:", 4)) {
        ok = open_tcp(l, where + 4, err, errlen);
    } else if (wsl_busid(where)) {
        ok = open_wsl(l, wsl_busid(where), err, errlen);
    } else if (!SDL_strncasecmp(where, "usb", 3)) {
#ifdef _WIN32
        ok = open_usb(l, where + 3, err, errlen);
#else
        SDL_snprintf(err, (size_t)errlen, "USB controllers are reached through WinUSB on Windows; on Linux use hciN");
#endif
    } else if (!SDL_strncasecmp(where, "hci", 3) && where[3] >= '0' && where[3] <= '9') {
#ifdef __linux__
        ok = open_hci(l, where + 3, err, errlen);
#else
        SDL_snprintf(err, (size_t)errlen, "hciN is for Linux; on Windows use usb");
#endif
    } else {
        SDL_snprintf(err, (size_t)errlen, "give off, wsl, wsl:BUSID, usb, usb:VVVV:PPPP, hciN or tcp:HOST:PORT");
    }
    if (!ok) {
        SDL_free(l);
        return NULL;
    }
    return l;
}

int ng_bthost_check(const char *where, char *name, int namelen, char *err, int errlen)
{
    char ids[1024];
    NgBtHostLink *l;
    if (wsl_busid(where)) {
        wsl_ids(ids, (int)sizeof ids);
        SDL_snprintf(name, (size_t)namelen, "the PC's own controller, lent to WSL while the emulator runs");
        return ng_btwsl_check(wsl_busid(where), ids, err, errlen);
    }
    l = ng_bthost_open(where, err, errlen);
    if (!l) {
        return 0;
    }
    SDL_snprintf(name, (size_t)namelen, "%s", l->name);
    ng_bthost_close(l);
    return 1;
}

void ng_bthost_close(NgBtHostLink *l)
{
    if (!l) {
        return;
    }
    switch (l->kind) {
    case LINK_TCP:
        NET_DestroyStreamSocket(l->tcp);
        NET_Quit();
        ng_btwsl_stop(l->wsl);
        break;
    case LINK_USB:
#ifdef _WIN32
        close_usb(l);
#endif
        break;
    case LINK_HCI:
#ifdef __linux__
        close(l->fd);
#endif
        break;
    }
    SDL_free(l);
}

const NgBtHost *ng_bthost(NgBtHostLink *l)
{
    return l ? &l->host : NULL;
}

int ng_bthost_list(char *out, int cap)
{
    if (cap > 0) {
        out[0] = 0;
    }
#ifdef _WIN32
    return list_usb(out, cap);
#elif defined(__linux__)
    return list_hci(out, cap);
#else
    return 0;
#endif
}

int ng_bthost_held(char *out, int cap)
{
    if (cap > 0) {
        out[0] = 0;
    }
#ifdef _WIN32
    return list_usb_held(out, cap, 0);
#else
    return 0;
#endif
}
