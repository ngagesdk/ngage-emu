/* ngage-emu: talking to a GSM modem with AT commands (ITU-T V.250 and
 * 3GPP TS 27.007), over any byte link.
 *
 * A command is a line ending in CR; the modem answers with lines of
 * information text, ended by a final result code (OK, ERROR, +CME ERROR:
 * ..., +CMS ERROR: ...). With echo on (ATE1, the factory setting) the
 * command comes back first. The modem may also send unsolicited result
 * codes at any time (RDY, +CPIN: READY, Call Ready, ...), which end up
 * among a command's information lines.
 *
 * Checked against SIMCom's SIM800 Series AT Command Manual V1.12: AT+CGSN
 * and AT+GSN give the IMEI as one line of digits, AT+CGMR answers
 * "Revision:<text>", and a module set to auto-bauding (AT+IPR=0, the
 * factory setting) learns the link's rate from the first "AT". Nothing
 * here is SIM800-specific: other modules answer the same commands (some
 * put "+CGSN: " before the IMEI, which is accepted). */
#ifndef NG_ATCMD_H
#define NG_ATCMD_H

#include "imei.h"

/* The byte link to the modem. read waits up to timeout_ms for data and
 * returns what has arrived: >0 bytes, 0 none in that time, <0 the link
 * failed. write returns the bytes written, <0 if the link failed. */
typedef struct NgAtLink
{
    void *ctx;
    int (*write)(void *ctx, const void *buf, int n);
    int (*read)(void *ctx, void *buf, int cap, int timeout_ms);
} NgAtLink;

#define NG_AT_OK      1  /* final result OK */
#define NG_AT_ERROR   0  /* ERROR, +CME ERROR or +CMS ERROR */
#define NG_AT_TIMEOUT -1 /* the modem fell silent before a final result */
#define NG_AT_IO      -2 /* the link failed */

/* Told of every line sent (sent 1) and received, by whoever wants to show
 * them; NULL: nobody. */
typedef void NgAtTrace(void *ctx, int sent, const char *line);
void ng_at_set_trace(NgAtTrace *trace, void *ctx);

/* Is cmd known only to ask, or to change no more than how answers look?
 * Anything else may cost money (a call, a message, data), use up tries of
 * a PIN, or change what the modem keeps. */
int ng_at_harmless(const char *cmd);

/* Sends cmd (without its CR) and collects the information lines of the
 * answer in text (lines joined by '\n', the echo left out; text may be
 * NULL). timeout_ms is how long the modem may stay silent. Returns one of
 * the NG_AT_ values; on NG_AT_ERROR, text holds the error line. */
int ng_at_command(const NgAtLink *l, const char *cmd, char *text, int cap, int timeout_ms);

/* Sends "AT" up to tries times until the modem answers OK (which also
 * lets an auto-bauding modem find the link's rate). Returns 1 if it did. */
int ng_at_sync(const NgAtLink *l, int tries, int timeout_ms);

/* Finds the IMEI in a +CGSN or +GSN answer: a line of 15 digits with a
 * valid check digit, possibly after "+CGSN:" or "+GSN:" and in quotes.
 * Returns 1 and the IMEI in out; 0 if there is none. */
int ng_at_parse_imei(const char *text, char out[NG_IMEI_DIGITS + 1]);

/* A console: lines typed go to the modem as they are, and what comes back
 * goes to the trace a line at a time, also what the modem says unasked. */
typedef struct NgAtConsole
{
    const NgAtLink *link;
    char line[256];
    int len;
    char sent[256]; /* the last command, whose echo is left out */
} NgAtConsole;

void ng_at_console_init(NgAtConsole *c, const NgAtLink *l);
/* Sends a line and its CR. One that ends in ^Z, those two characters or the
 * code 1Ah, ends an SMS's text: it goes without a CR; ^[ gives up. 0 when
 * the link failed. */
int ng_at_console_send(NgAtConsole *c, const char *line);
/* Takes what comes within timeout_ms; 0 when the link failed. */
int ng_at_console_poll(NgAtConsole *c, int timeout_ms);

#define NG_AT_ID_LEN 64

typedef struct NgModemInfo
{
    char manufacturer[NG_AT_ID_LEN]; /* AT+CGMI; empty if it gave none */
    char model[NG_AT_ID_LEN];        /* AT+CGMM */
    char revision[NG_AT_ID_LEN];     /* AT+CGMR, without "Revision:" */
    char imei[NG_IMEI_DIGITS + 1];   /* AT+CGSN, or AT+GSN */
    char network[17];                /* the name of the network it is on, AT+COPS?; empty: none */
    char code[7];                    /* and its country's and own code, 5 or 6 digits */
    char provider[17];               /* its SIM card's, AT+CSPN? */
} NgModemInfo;

/* Asks a modem that answers AT (see ng_at_sync) who it is: turns echo
 * off (ATE0, not saved), then reads its manufacturer, model, software
 * revision and IMEI. Returns 1 if it gave a valid IMEI; else 0 with the
 * reason in err. */
int ng_at_identify(const NgAtLink *l, NgModemInfo *info, char *err, int errlen);

/* Then reads the name and code of its network and the name of its
 * SIM card's provider. */
void ng_at_names(const NgAtLink *l, NgModemInfo *info);

#endif
