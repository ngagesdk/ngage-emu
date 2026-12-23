#include "pnlog.h"

#include <string.h>

void ng_pnlog_add(NgPnLog *l, int way, u64 cycle, u64 ticks, const u8 *data, u32 n)
{
    NgPnMsg *m = &l->msg[l->next % NG_PN_MSGS];
    m->cycle = cycle;
    m->ticks = ticks;
    m->way = (u8)way;
    m->n = (u16)(n < NG_PN_BYTES ? n : NG_PN_BYTES);
    memcpy(m->data, data, m->n);
    l->next++;
}

u32 ng_pnlog_first(const NgPnLog *l) { return l->next < NG_PN_MSGS ? 0u : l->next - NG_PN_MSGS; }

const NgPnMsg *ng_pnlog_get(const NgPnLog *l, u32 i) { return &l->msg[i % NG_PN_MSGS]; }
