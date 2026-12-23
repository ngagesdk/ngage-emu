/* ngage-emu: a record of the messages between ENOS and the cellular DSP
 * (PhoNet frames through the MDI mailboxes, see asic.c), for whoever wants
 * to watch them. The oldest go first; every message has a number, counted
 * from 0, so a reader knows what it has missed. */
#ifndef NG_PNLOG_H
#define NG_PNLOG_H

#include "ng_types.h"

#define NG_PN_HEAD  6u   /* media, receiver, sender, resource, length */
#define NG_PN_BYTES 256u /* of a message that are kept, the header among them */
#define NG_PN_MSGS  256u

enum
{
    NG_PN_FROM_PHONE,
    NG_PN_TO_PHONE,
    NG_PN_PUT_IN /* to the phone, by ng_asic_dsp_inject */
};

typedef struct NgPnMsg
{
    u64 cycle, ticks; /* CPU cycle; 32768 Hz clock since the phone's reset */
    u16 n;            /* bytes in data */
    u8 way;           /* NG_PN_ */
    u8 data[NG_PN_BYTES];
} NgPnMsg;

typedef struct NgPnLog
{
    u32 next; /* the number the next message gets */
    NgPnMsg msg[NG_PN_MSGS];
} NgPnLog;

void ng_pnlog_add(NgPnLog *l, int way, u64 cycle, u64 ticks, const u8 *data, u32 n);
/* The number of the oldest message that is still kept (next: none is). */
u32 ng_pnlog_first(const NgPnLog *l);
/* Message number i, which is kept. */
const NgPnMsg *ng_pnlog_get(const NgPnLog *l, u32 i);

#endif
