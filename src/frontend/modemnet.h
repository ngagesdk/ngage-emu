/* ngage-emu: a real GSM modem's calls and text messages, for the phone.
 *
 * The phone stays in the simulated cell (core/cell.h). When someone calls
 * the number of the modem's SIM card, the cell calls the phone from the same
 * number; the modem answers once the phone has, and either side's hanging up
 * ends both calls. A text message that arrives is read from the modem and
 * sent on to the phone as the network made it; the modem's SIM card keeps
 * its copy.
 *
 * The other way, a number the phone calls is dialled by the modem, and a text
 * message goes out as the phone made it, through the centre that the modem's
 * SIM card names. Both may cost money. Emergency calls are never passed on.
 * The phone's signal is the modem's. There is no speech: a SIM800C has it at
 * its analogue pins, not on the serial port.
 */
#ifndef NG_MODEMNET_H
#define NG_MODEMNET_H

#include "atcmd.h"
#include "cell.h"

#define NG_MODEMNET_SMS 16 /* messages that can wait to be read */

typedef struct NgModemNet
{
    NgAtLink link;
    int failed; /* the link did: nothing more is done */

    char line[512]; /* the line that comes in; a message has up to 352 digits */
    int len;

    int cmd;  /* the command that waits for its answer, 0 none */
    int step; /* of the start */
    u64 cmd_until, quiet_until, list_at, read_at;
    int late; /* commands in a row without an answer */

    /* The call: what the modem's last list said, and how far it is. */
    int list_now, seen, seen_state;
    char seen_number[NG_CELL_DIGITS + 2u];
    int call, offered, reached, answer, hang_up;
    int out, dial, misses; /* the phone's own call */
    u8 cause;              /* why a call or message failed */
    char number[NG_CELL_DIGITS + 2u];

    int sms[NG_MODEMNET_SMS], sms_n; /* places on the SIM card */
    int pdu_next;                    /* the next line is a message */
    u8 pdu[NG_CELL_CENTRE + NG_SMS_TPDU];
    u32 pdu_n;
    int sms_sent, sms_tries;
    int prompted; /* the modem has asked for the text of one from the phone */

    int signal; /* AT+CSQ's last value */
    u64 signal_at;
    int look;           /* what is asked for with it: 1 the SIM card, 2 the network */
    int sim, network;   /* what was logged about them, 0 nothing yet */
    char sim_state[16]; /* AT+CPIN's answer */
    int registered;     /* AT+CREG's, -1 none */
} NgModemNet;

/* Goes on with a modem that answers AT (ng_modem_probe). NULL with the
 * reason in err. */
NgModemNet *ng_modemnet_open(const char *port, int baud, char *err, int errlen);
/* Ends an answered call. */
void ng_modemnet_close(NgModemNet *n);

/* The same over any link, for the tests. */
void ng_modemnet_init(NgModemNet *n, const NgAtLink *link);

/* Moves calls and messages on; never waits. To be called often, on the
 * thread that runs the phone. on: the phone is switched on; now_ms: the
 * computer's time. */
void ng_modemnet_poll(NgModemNet *n, NgCell *c, int on, u64 now_ms);

#endif
