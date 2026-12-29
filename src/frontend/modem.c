/* ngage-emu: finding a GSM modem (see modem.h). */
#include "modem.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

#define MAX_PORTS 32

/* USB vendors: the bridges on modem boards (WCH's CH340, the SIM800C
 * boards' bridge; Silicon Labs' CP210x; FTDI; Prolific) and makers of
 * modems that are USB devices themselves (SIMCom, Quectel, Qualcomm,
 * Huawei, ZTE, Telit, Sierra Wireless, u-blox). */
static const u16 vendors[] = { 0x1A86, 0x10C4, 0x0403, 0x067B, 0x1E0E, 0x2C7C,
                               0x05C6, 0x12D1, 0x19D2, 0x1BC7, 0x1199, 0x1546 };

int ng_modem_candidate(const NgSerialPort *p)
{
    size_t i;
    if (!p->usb) {
        return 0;
    }
    if (!p->vid) {
        return 1; /* not known: named after a USB-serial driver */
    }
    for (i = 0; i < sizeof vendors / sizeof vendors[0]; i++) {
        if (p->vid == vendors[i]) {
            return 1;
        }
    }
    return 0;
}

int ng_modem_probe(const char *port, NgModemInfo *info, int *baud, char *err, int errlen)
{
    /* 115200 first and three times: an auto-bauding module may miss the
     * first "AT" while it measures the rate. */
    static const int rates[] = { 115200, 9600, 57600, 38400, 19200 };
    size_t i;
    for (i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        NgAtLink link;
        NgSerial *s = ng_serial_open(port, rates[i], err, errlen);
        int ok;
        if (!s) {
            return 0;
        }
        link.ctx = s;
        link.write = ng_serial_write;
        link.read = ng_serial_read;
        if (!ng_at_sync(&link, i ? 1 : 3, i ? 300 : 500)) {
            ng_serial_close(s);
            continue;
        }
        ok = ng_at_identify(&link, info, err, errlen);
        if (ok) {
            ng_at_names(&link, info);
        }
        ng_serial_close(s);
        if (ok) {
            *baud = rates[i];
        }
        return ok;
    }
    snprintf(err, (size_t)errlen, "no answer to AT");
    return 0;
}

int ng_modem_find(NgModemInfo *info, char *port, int cap, int *baud)
{
    NgSerialPort ports[MAX_PORTS];
    char err[160];
    int n = ng_serial_list(ports, MAX_PORTS), i;
    for (i = 0; i < n; i++) {
        if (!ng_modem_candidate(&ports[i])) {
            continue;
        }
        ng_log(NG_LOG_INFO, "GSM modem: trying %s (%s, USB %04X:%04X)", ports[i].name,
               ports[i].desc[0] ? ports[i].desc : "USB serial", ports[i].vid, ports[i].pid);
        if (ng_modem_probe(ports[i].name, info, baud, err, (int)sizeof err)) {
            snprintf(port, (size_t)cap, "%s", ports[i].name);
            return 1;
        }
        ng_log(strstr(err, "in use") ? NG_LOG_WARN : NG_LOG_INFO, "GSM modem: not on %s: %s", ports[i].name, err);
    }
    return 0;
}
