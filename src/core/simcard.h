/* ngage-emu: a GSM SIM card (3GPP TS 51.011, formerly GSM 11.11), seen from
 * its contacts: the card answers a reset with its ATR and then talks the
 * T=0 protocol (ISO/IEC 7816-3) one byte at a time.
 *
 * The phone will not start without a SIM. This is a made-up test card: a
 * test-network IMSI (MCC 001, MNC 01), empty phone book and SMS store. Its
 * PIN (CHV1) is 1234 and switched off unless ng_simcard_set_pin is called.
 * It has no secret key: RUN GSM ALGORITHM answers with
 * values derived from RAND, which no real network would accept. */
#ifndef NG_SIMCARD_H
#define NG_SIMCARD_H

#include "ng_types.h"

#define NG_SIM_IMSI_DEFAULT  "001010123456789"
#define NG_SIM_ICCID_DEFAULT "8900101234567890123"
#define NG_SIM_MAX_OUT       300 /* bytes one received byte can produce */

/* The codes of a card that nobody has changed */
#define NG_SIM_PIN  "1234"
#define NG_SIM_PUK  "12345678"
#define NG_SIM_PIN2 "5678"
#define NG_SIM_PUK2 "87654321"

typedef struct NgSimFile NgSimFile;

typedef struct NgSimChv
{
    u8 code[8], unblock[8]; /* digits in ASCII, 0xFF after them */
    u8 tries, unblock_tries;
    u8 enabled;
    u8 verified; /* since the card's reset */
} NgSimChv;

typedef struct NgSimCard
{
    u8 hdr[5];             /* command header: CLA INS P1 P2 P3 */
    int hdr_n;             /* header bytes received */
    u8 data[256];          /* command data (phone to card) */
    int data_n, data_want; /* received, expected; data_want < 0: header phase */
    u16 df;                /* current directory */
    const NgSimFile *ef;   /* current elementary file, NULL if none */
    int record;            /* current record (1-based), 0 if none */
    u8 resp[64];           /* response a GET RESPONSE returns */
    int resp_len;
    NgSimChv chv[2]; /* PIN and PIN2 */
    u8 store[2048];  /* contents of the writable files */
    char imsi[16];   /* digits */
    char iccid[21];  /* digits */
} NgSimCard;

/* Sets up a card with the given IMSI and ICCID (digits; NULL: defaults). */
void ng_simcard_init(NgSimCard *c, const char *imsi, const char *iccid);

/* The name of the card's provider instead of "EmuTel", up to 16 characters. */
void ng_simcard_set_provider(NgSimCard *c, const char *name);

/* Gives the card this PIN (4 to 8 digits) and has it ask for it. Returns 0,
 * or -1 if that is no PIN. */
int ng_simcard_set_pin(NgSimCard *c, const char *pin);

/* The card's reset: writes the ATR to out and returns its length. */
int ng_simcard_reset(NgSimCard *c, u8 *out);

/* One byte from the phone. Writes what the card sends in answer (procedure
 * bytes, data, status words) to out[NG_SIM_MAX_OUT] and returns how many. */
int ng_simcard_byte(NgSimCard *c, u8 in, u8 *out);

#endif
