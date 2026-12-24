/* ngage-emu: a FAT16 memory card image in memory. See fatimg.h. */
#include "fatimg.h"

#include <string.h>

#define PART_START   32u /* first sector of the volume */
#define ROOT_ENTRIES 512u
#define DIRENT       32u
#define DIR_ENTRIES  65536u /* the most a directory may hold */
#define ATTR_RO      0x01u
#define ATTR_VOLUME  0x08u
#define ATTR_DIR     0x10u
#define ATTR_ARCHIVE 0x20u
#define ATTR_LFN     0x0Fu
#define FAT_EOC      0xFFFFu
#define MAX_CLUSTERS 65524u /* of a FAT16 volume */
#define MAX_NAME     255    /* UCS-2 units of a long name */
#define MAX_PATH     1024
#define MAX_DEPTH    32

/* Files get a fixed time stamp, 1 January 2004 12:00, so that a card
   built from the same files is the same. */
#define DOS_DATE (((2004u - 1980u) << 9) | (1u << 5) | 1u)
#define DOS_TIME (12u << 11)

static u32 rd16(const u8 *p)
{
    return (u32)p[0] | (u32)p[1] << 8;
}

static u32 rd32(const u8 *p)
{
    return rd16(p) | rd16(p + 2) << 16;
}

static void wr16(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
}

static void wr32(u8 *p, u32 v)
{
    wr16(p, v);
    wr16(p + 2, v >> 16);
}

static u8 *sector(const NgFat *f, u32 s)
{
    return f->img + (size_t)s * NG_FAT_SECTOR;
}

static u32 cluster_bytes(const NgFat *f)
{
    return f->spc * NG_FAT_SECTOR;
}

static u8 *cluster_ptr(const NgFat *f, u32 c)
{
    return sector(f, f->data + (c - 2u) * f->spc);
}

static int cluster_ok(const NgFat *f, u32 c)
{
    return c >= 2u && c < f->clusters + 2u;
}

static u32 fat_get(const NgFat *f, u32 c)
{
    return rd16(sector(f, f->fat) + 2u * c);
}

static void fat_set(NgFat *f, u32 c, u32 v)
{
    u32 i;
    for (i = 0; i < f->nfats; i++) {
        wr16(sector(f, f->fat + i * f->fat_sectors) + 2u * c, v);
    }
}

/* --- formatting and opening ------------------------------------------- */

/* CHS of a sector for the partition table, 16 heads and 32 sectors a
   track, the last cylinder for anything beyond. */
static void chs(u8 *p, u32 lba)
{
    u32 cyl = lba / (16u * 32u), head = (lba / 32u) % 16u, sec = lba % 32u + 1u;
    if (cyl > 1023u) {
        cyl = 1023u;
        head = 15u;
        sec = 32u;
    }
    p[0] = (u8)head;
    p[1] = (u8)(sec | ((cyl >> 2) & 0xC0u));
    p[2] = (u8)cyl;
}

/* Reads the boot sector at sector s. Returns 0 if it is not FAT16. */
static int open_volume(NgFat *f, u32 s)
{
    const u8 *b;
    u32 reserved, total, root_sectors, spc;
    if (s >= f->sectors) {
        return 0;
    }
    b = sector(f, s);
    if (b[510] != 0x55 || b[511] != 0xAA || rd16(b + 11) != NG_FAT_SECTOR) {
        return 0;
    }
    spc = b[13];
    reserved = rd16(b + 14);
    if (!spc || (spc & (spc - 1u)) || !reserved || !b[16] || !rd16(b + 22)) {
        return 0; /* rd16(b + 22) is 0 on FAT32 */
    }
    total = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32);
    f->part = s;
    f->spc = spc;
    f->nfats = b[16];
    f->fat = s + reserved;
    f->fat_sectors = rd16(b + 22);
    f->root_entries = rd16(b + 17);
    f->root = f->fat + f->nfats * f->fat_sectors;
    root_sectors = (f->root_entries * DIRENT + NG_FAT_SECTOR - 1u) / NG_FAT_SECTOR;
    f->data = f->root + root_sectors;
    if (total > f->sectors - s || f->data >= s + total) {
        return 0;
    }
    f->clusters = (s + total - f->data) / spc;
    if (f->clusters < 4085u || f->clusters > MAX_CLUSTERS || f->fat_sectors * NG_FAT_SECTOR / 2u < f->clusters + 2u) {
        return 0;
    }
    f->next_free = 2;
    return 1;
}

int ng_fat_open(NgFat *f, u8 *img, u32 sectors)
{
    const u8 *mbr = img;
    int i;
    memset(f, 0, sizeof *f);
    f->img = img;
    f->sectors = sectors;
    if (!sectors) {
        return 0;
    }
    if ((mbr[0] == 0xEB || mbr[0] == 0xE9) && open_volume(f, 0)) {
        return 1; /* no partition table */
    }
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        const u8 *e = mbr + 0x1BE + 16 * i;
        if ((e[4] == 0x04 || e[4] == 0x06 || e[4] == 0x0E) && open_volume(f, rd32(e + 8))) {
            return 1;
        }
    }
    return 0;
}

int ng_fat_format(NgFat *f, u8 *img, u32 sectors, const char *label)
{
    u32 vol, spc = 1, fs = 1, clusters, root_sectors = ROOT_ENTRIES * DIRENT / NG_FAT_SECTOR, i;
    u8 *m, *b, *e;
    if (sectors < 16384u) {
        return 0;
    }
    vol = sectors - PART_START;
    while (vol / spc > 65000u && spc < 64u) {
        spc <<= 1;
    }
    for (;;) {
        u32 need;
        clusters = (vol - 1u - root_sectors - 2u * fs) / spc;
        if (clusters > MAX_CLUSTERS && clusters < MAX_CLUSTERS + 64u) {
            clusters = MAX_CLUSTERS; /* a 2 GB card: the last few sectors stay unused */
        }
        need = ((clusters + 2u) * 2u + NG_FAT_SECTOR - 1u) / NG_FAT_SECTOR;
        if (need <= fs) {
            break;
        }
        fs = need;
    }
    if (clusters < 4085u || clusters > MAX_CLUSTERS) {
        return 0;
    }
    if (clusters == MAX_CLUSTERS) {
        vol = 1u + root_sectors + 2u * fs + clusters * spc;
    }
    memset(img, 0, (size_t)sectors * NG_FAT_SECTOR);
    /* MBR */
    m = img;
    e = m + 0x1BE;
    chs(e + 1, PART_START);
    e[4] = vol < 65536u ? 0x04 : 0x06;
    chs(e + 5, PART_START + vol - 1u);
    wr32(e + 8, PART_START);
    wr32(e + 12, vol);
    m[510] = 0x55;
    m[511] = 0xAA;
    /* boot sector */
    b = img + (size_t)PART_START * NG_FAT_SECTOR;
    b[0] = 0xEB;
    b[1] = 0x3C;
    b[2] = 0x90;
    memcpy(b + 3, "MSDOS5.0", 8);
    wr16(b + 11, NG_FAT_SECTOR);
    b[13] = (u8)spc;
    wr16(b + 14, 1);
    b[16] = 2;
    wr16(b + 17, ROOT_ENTRIES);
    wr16(b + 19, vol < 65536u ? vol : 0u);
    b[21] = 0xF8;
    wr16(b + 22, fs);
    wr16(b + 24, 32);
    wr16(b + 26, 16);
    wr32(b + 28, PART_START);
    wr32(b + 32, vol < 65536u ? 0u : vol);
    b[36] = 0x80;
    b[38] = 0x29;
    wr32(b + 39, 0x4E474D43u); /* serial number */
    memset(b + 43, ' ', 11);
    for (i = 0; i < 11 && label && label[i]; i++) {
        b[43 + i] = (u8)label[i];
    }
    memcpy(b + 54, "FAT16   ", 8);
    b[510] = 0x55;
    b[511] = 0xAA;
    if (!ng_fat_open(f, img, sectors)) {
        return 0;
    }
    fat_set(f, 0, 0xFFF8u);
    fat_set(f, 1, FAT_EOC);
    if (label && label[0]) {
        e = sector(f, f->root);
        memcpy(e, b + 43, 11);
        e[11] = ATTR_VOLUME;
        wr16(e + 22, DOS_TIME);
        wr16(e + 24, DOS_DATE);
    }
    return 1;
}

u64 ng_fat_free(const NgFat *f)
{
    u32 c, n = 0;
    for (c = 2; c < f->clusters + 2u; c++) {
        n += !fat_get(f, c);
    }
    return (u64)n * cluster_bytes(f);
}

/* --- clusters --------------------------------------------------------- */

/* Takes a free cluster, zeroed, as the end of a chain; 0 if none. */
static u32 alloc_cluster(NgFat *f)
{
    u32 i, c = f->next_free;
    for (i = 0; i < f->clusters; i++, c++) {
        if (!cluster_ok(f, c)) {
            c = 2;
        }
        if (!fat_get(f, c)) {
            fat_set(f, c, FAT_EOC);
            memset(cluster_ptr(f, c), 0, cluster_bytes(f));
            f->next_free = c + 1u;
            return c;
        }
    }
    return 0;
}

/* --- directories ------------------------------------------------------ */

/* Where dir_entry got to in a directory's chain, so that going through its
   entries does not follow the chain from its start for each. Starts zeroed. */
typedef struct DirPos
{
    u32 cluster, first; /* the cluster and its first entry's number; 0: none */
} DirPos;

/* Entry i of the directory at cluster dir (0: the root). With grow, a
   directory that ends before it gets another cluster. NULL past the end
   or when the card is full. */
static u8 *dir_entry(NgFat *f, u32 dir, u32 i, int grow, DirPos *pos)
{
    u32 per = cluster_bytes(f) / DIRENT;
    if (!dir) {
        return i < f->root_entries ? sector(f, f->root) + i * DIRENT : NULL;
    }
    if (!cluster_ok(f, dir) || i / per >= f->clusters) {
        return NULL; /* the second: a chain that runs in a circle */
    }
    if (!pos->cluster || i < pos->first) {
        pos->cluster = dir;
        pos->first = 0;
    }
    while (i - pos->first >= per) {
        u32 next = fat_get(f, pos->cluster);
        if (!cluster_ok(f, next)) {
            if (!grow || !(next = alloc_cluster(f))) {
                return NULL;
            }
            fat_set(f, pos->cluster, next);
        }
        pos->cluster = next;
        pos->first += per;
    }
    return cluster_ptr(f, pos->cluster) + (i - pos->first) * DIRENT;
}

static u8 sfn_checksum(const u8 *name)
{
    u8 sum = 0;
    int i;
    for (i = 0; i < 11; i++) {
        sum = (u8)(((sum & 1u) << 7) + (sum >> 1) + name[i]);
    }
    return sum;
}

/* UTF-8 to UCS-2 (the basic plane; others become '_'). Returns the
   units, or -1 if too long. */
static int utf8_to_ucs2(const char *s, int n, u16 *out)
{
    int k = 0, i = 0;
    while (i < n) {
        u32 c = (u8)s[i++];
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2
                               : c >= 0xC0   ? 1
                                             : 0;
        if (more) {
            c &= 0x3Fu >> more;
            while (more-- && i < n && ((u8)s[i] & 0xC0) == 0x80) {
                c = c << 6 | ((u8)s[i++] & 0x3Fu);
            }
        }
        if (k == MAX_NAME) {
            return -1;
        }
        out[k++] = (u16)(c > 0xFFFFu ? '_' : c);
    }
    return k;
}

/* UCS-2 to UTF-8; out holds at least 3 * n + 1 bytes. */
static void ucs2_to_utf8(const u16 *s, int n, char *out)
{
    int i;
    for (i = 0; i < n; i++) {
        u32 c = s[i];
        if (c < 0x80u) {
            *out++ = (char)c;
        } else if (c < 0x800u) {
            *out++ = (char)(0xC0u | c >> 6);
            *out++ = (char)(0x80u | (c & 0x3Fu));
        } else {
            *out++ = (char)(0xE0u | c >> 12);
            *out++ = (char)(0x80u | ((c >> 6) & 0x3Fu));
            *out++ = (char)(0x80u | (c & 0x3Fu));
        }
    }
    *out = 0;
}

static u16 fold(u16 c)
{
    return (u16)(c >= 'a' && c <= 'z' ? c - 32 : c);
}

/* A directory entry with its name assembled. */
typedef struct DirIter
{
    u32 dir, i;
    DirPos pos;
    u16 lfn[MAX_NAME + 13];
    int lfn_n;  /* units, 0 if none pending */
    u8 lfn_sum; /* checksum the long name is for */
    u16 name[MAX_NAME + 13];
    int name_n;
    u8 *e; /* the short entry */
} DirIter;

/* The next named entry (no volume label, no "." or ".."); 0 at the end. */
static int dir_next(NgFat *f, DirIter *it)
{
    u8 *e;
    while ((e = dir_entry(f, it->dir, it->i, 0, &it->pos)) != NULL) {
        it->i++;
        if (!e[0]) {
            return 0;
        }
        if (e[0] == 0xE5) {
            it->lfn_n = 0;
            continue;
        }
        if (e[11] == ATTR_LFN) {
            int seq = e[0] & 0x3F, k;
            static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
            if (e[0] & 0x40) {
                it->lfn_n = 0;
                for (k = 0; k < MAX_NAME + 13; k++) {
                    it->lfn[k] = 0;
                }
                it->lfn_sum = e[13];
            }
            if (seq < 1 || seq > 20 || e[13] != it->lfn_sum) {
                it->lfn_n = 0;
                continue;
            }
            for (k = 0; k < 13; k++) {
                u16 c = (u16)rd16(e + at[k]);
                int pos = (seq - 1) * 13 + k;
                if (c == 0 || c == 0xFFFFu) {
                    break;
                }
                it->lfn[pos] = c;
                if (pos + 1 > it->lfn_n) {
                    it->lfn_n = pos + 1;
                }
            }
            continue;
        }
        if (e[11] & ATTR_VOLUME || e[0] == '.') {
            it->lfn_n = 0;
            continue;
        }
        it->e = e;
        if (it->lfn_n && it->lfn_sum == sfn_checksum(e)) {
            memcpy(it->name, it->lfn, sizeof it->name);
            it->name_n = it->lfn_n;
        } else {
            int k, n = 0;
            for (k = 0; k < 8 && e[k] != ' '; k++) {
                u16 c = e[k] == 0x05 ? 0xE5 : e[k];
                it->name[n++] = (u16)((e[12] & 0x08) && c >= 'A' && c <= 'Z' ? c + 32 : c);
            }
            if (e[8] != ' ') {
                it->name[n++] = '.';
                for (k = 8; k < 11 && e[k] != ' '; k++) {
                    it->name[n++] = (u16)((e[12] & 0x10) && e[k] >= 'A' && e[k] <= 'Z' ? e[k] + 32 : e[k]);
                }
            }
            it->name_n = n;
        }
        it->lfn_n = 0;
        return 1;
    }
    return 0;
}

static u32 entry_cluster(const u8 *e)
{
    return rd16(e + 26);
}

/* The entry named name (n units, case folded) in dir, or NULL. */
static u8 *dir_find(NgFat *f, u32 dir, const u16 *name, int n)
{
    DirIter it;
    memset(&it, 0, sizeof it);
    it.dir = dir;
    while (dir_next(f, &it)) {
        int k;
        if (it.name_n != n) {
            continue;
        }
        for (k = 0; k < n && fold(it.name[k]) == fold(name[k]); k++) {
        }
        if (k == n) {
            return it.e;
        }
    }
    return NULL;
}

/* Whether a short name (11 bytes) is taken in dir. */
static int sfn_taken(NgFat *f, u32 dir, const u8 *sfn)
{
    DirPos pos = { 0, 0 };
    u32 i;
    u8 *e;
    for (i = 0; (e = dir_entry(f, dir, i, 0, &pos)) != NULL && e[0]; i++) {
        if (e[0] != 0xE5 && e[11] != ATTR_LFN && !memcmp(e, sfn, 11)) {
            return 1;
        }
    }
    return 0;
}

/* The digits of a "~n" tail, and how much of a base of b characters stays
   before it. */
static int tail_digits(u32 tail, char num[8], int b, int *keep)
{
    char back[8];
    int len = 0, k;
    do {
        back[len++] = (char)('0' + tail % 10u);
        tail /= 10u;
    } while (tail);
    for (k = 0; k < len; k++) {
        num[k] = back[len - 1 - k];
    }
    *keep = b < 7 - len ? b : 7 - len;
    return len;
}

/* The first n for which base (b characters) with the tail "~n" and ext are
   not taken in dir, 0 if there is none. One pass over the directory notes
   the tails in use: trying one name after the other took minutes for some
   thousand files with names alike. */
static u32 free_tail(NgFat *f, u32 dir, const u8 *base, int b, const u8 *ext)
{
    u8 used[DIR_ENTRIES / 8u];
    DirPos pos = { 0, 0 };
    u32 i, tail;
    u8 *e;
    memset(used, 0, sizeof used);
    for (i = 0; (e = dir_entry(f, dir, i, 0, &pos)) != NULL && e[0]; i++) {
        char num[8];
        int at, k, len, keep;
        if (e[0] == 0xE5 || e[11] == ATTR_LFN || memcmp(e + 8, ext, 3)) {
            continue;
        }
        for (at = 7; at > 0 && e[at] != '~'; at--) {
        }
        tail = 0;
        for (k = at + 1; k < 8 && e[k] >= '0' && e[k] <= '9'; k++) {
            tail = 10u * tail + (u32)(e[k] - '0');
        }
        if (!tail || tail >= DIR_ENTRIES) {
            continue;
        }
        len = tail_digits(tail, num, b, &keep);
        if (at == keep && !memcmp(e, base, (size_t)keep) && !memcmp(e + at + 1, num, (size_t)len) &&
            (at + 1 + len == 8 || e[at + 1 + len] == ' ')) {
            used[tail / 8u] |= (u8)(1u << (tail % 8u));
        }
    }
    for (tail = 1; tail < DIR_ENTRIES; tail++) {
        if (!(used[tail / 8u] & (1u << (tail % 8u)))) {
            return tail;
        }
    }
    return 0;
}

static int sfn_char(u16 c)
{
    if (c >= 'a' && c <= 'z') {
        return c - 32;
    }
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && c < 0x80 && strchr("!#$%&'()-@^_`{}~", (int)c))) {
        return c;
    }
    return '_';
}

/* Makes a unique short name for name in dir: the name itself in upper
   case if it fits 8.3, else a "~n" tail. *plain is set when name is
   exactly that short name (no long name needed). Returns 0 if none is
   free. */
static int make_sfn(NgFat *f, u32 dir, const u16 *name, int n, u8 *sfn, int *plain)
{
    int dot = -1, k, b = 0, x = 0, lossy = 0, lower = 0, len, keep;
    char num[8];
    u32 tail;
    u8 base[8], ext[3];
    for (k = 0; k < n; k++) {
        if (name[k] == '.') {
            dot = k;
        }
    }
    if (dot == 0) {
        dot = -1; /* a name starting with a dot has no extension */
    }
    for (k = 0; k < (dot < 0 ? n : dot); k++) {
        int c = sfn_char(name[k]);
        if (name[k] == ' ' || name[k] == '.') {
            lossy = 1;
            continue;
        }
        lossy |= c != fold(name[k]);
        lower |= c != name[k];
        if (b < 8) {
            base[b++] = (u8)c;
        } else {
            lossy = 1;
        }
    }
    for (k = dot + 1; dot >= 0 && k < n; k++) {
        int c = sfn_char(name[k]);
        if (name[k] == ' ') {
            lossy = 1;
            continue;
        }
        lossy |= c != fold(name[k]);
        lower |= c != name[k];
        if (x < 3) {
            ext[x++] = (u8)c;
        } else {
            lossy = 1;
        }
    }
    if (!b) {
        base[b++] = '_';
        lossy = 1;
    }
    memset(sfn, ' ', 11);
    memcpy(sfn, base, (size_t)b);
    memcpy(sfn + 8, ext, (size_t)x);
    if (sfn[0] == 0xE5) {
        sfn[0] = 0x05;
    }
    if (!lossy && !sfn_taken(f, dir, sfn)) {
        *plain = !lower; /* else a long name keeps the case */
        return 1;
    }
    *plain = 0;
    if (!(tail = free_tail(f, dir, base, b, sfn + 8))) {
        return 0;
    }
    len = tail_digits(tail, num, b, &keep);
    memset(sfn, ' ', 8);
    memcpy(sfn, base, (size_t)keep);
    sfn[keep] = '~';
    memcpy(sfn + keep + 1, num, (size_t)len);
    return 1;
}

/* Adds an entry for name to dir. Returns the short entry, or NULL. */
static u8 *dir_add(NgFat *f, u32 dir, const u16 *name, int n, u8 attr, u32 cluster, u32 size)
{
    u8 sfn[11], sum, *e;
    int plain, slots, run = 0, k;
    u32 i, first = 0;
    DirPos pos = { 0, 0 };
    if (!make_sfn(f, dir, name, n, sfn, &plain)) {
        return NULL;
    }
    slots = plain ? 1 : (n + 12) / 13 + 1;
    /* a run of free entries */
    for (i = 0;; i++) {
        e = dir_entry(f, dir, i, 1, &pos);
        if (!e) {
            return NULL;
        }
        if (!e[0] || e[0] == 0xE5) {
            if (!run++) {
                first = i;
            }
            if (run == slots) {
                break;
            }
        } else {
            run = 0;
        }
    }
    sum = sfn_checksum(sfn);
    for (k = slots - 1; k >= 1; k--) {
        static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        int c;
        e = dir_entry(f, dir, first + (u32)(slots - 1 - k), 0, &pos);
        memset(e, 0, DIRENT);
        e[0] = (u8)(k | (k == slots - 1 ? 0x40 : 0));
        e[11] = ATTR_LFN;
        e[13] = sum;
        for (c = 0; c < 13; c++) {
            int pos = (k - 1) * 13 + c;
            wr16(e + at[c], pos < n ? name[pos] : pos == n ? 0u
                                                           : 0xFFFFu);
        }
    }
    e = dir_entry(f, dir, first + (u32)slots - 1u, 0, &pos);
    memset(e, 0, DIRENT);
    memcpy(e, sfn, 11);
    e[11] = attr;
    wr16(e + 14, DOS_TIME);
    wr16(e + 16, DOS_DATE);
    wr16(e + 18, DOS_DATE);
    wr16(e + 22, DOS_TIME);
    wr16(e + 24, DOS_DATE);
    wr16(e + 26, cluster);
    wr32(e + 28, size);
    return e;
}

/* Finds or makes directory name in dir; returns its cluster, 0 on
   failure (the root is never a child). */
static u32 subdir(NgFat *f, u32 dir, const u16 *name, int n)
{
    u8 *e = dir_find(f, dir, name, n), *d;
    u32 c;
    if (e) {
        return (e[11] & ATTR_DIR) ? entry_cluster(e) : 0u;
    }
    if (!(c = alloc_cluster(f))) {
        return 0;
    }
    if (!dir_add(f, dir, name, n, ATTR_DIR, c, 0)) {
        fat_set(f, c, 0);
        return 0;
    }
    d = cluster_ptr(f, c);
    memset(d, ' ', 11);
    d[0] = '.';
    d[11] = ATTR_DIR;
    wr16(d + 22, DOS_TIME);
    wr16(d + 24, DOS_DATE);
    wr16(d + 26, c);
    d += DIRENT;
    memset(d, ' ', 11);
    d[0] = d[1] = '.';
    d[11] = ATTR_DIR;
    wr16(d + 22, DOS_TIME);
    wr16(d + 24, DOS_DATE);
    wr16(d + 26, dir);
    return c;
}

/* Walks path's directories, making them; *last and *last_n get the final
   name (unless dirs_only). Returns 1 and the directory in *dir. */
static int resolve(NgFat *f, const char *path, int dirs_only, u32 *dir, u16 *last, int *last_n)
{
    u32 d = 0;
    const char *p = path;
    for (;;) {
        const char *q;
        u16 name[MAX_NAME];
        int n;
        while (*p == '/' || *p == '\\') {
            p++;
        }
        if (!*p) {
            *dir = d;
            return dirs_only;
        }
        for (q = p; *q && *q != '/' && *q != '\\'; q++) {
        }
        n = utf8_to_ucs2(p, (int)(q - p), name);
        if (n <= 0 || (n == 1 && name[0] == '.') || (n == 2 && name[0] == '.' && name[1] == '.')) {
            return 0;
        }
        {
            const char *r = q;
            while (*r == '/' || *r == '\\') {
                r++;
            }
            if (!*r && !dirs_only) {
                memcpy(last, name, (size_t)n * sizeof *name);
                *last_n = n;
                *dir = d;
                return 1;
            }
        }
        if (!(d = subdir(f, d, name, n))) {
            return 0;
        }
        p = q;
    }
}

int ng_fat_mkdir(NgFat *f, const char *path)
{
    u32 dir;
    return resolve(f, path, 1, &dir, NULL, NULL);
}

int ng_fat_write(NgFat *f, const char *path, const u8 *data, u32 len)
{
    u16 name[MAX_NAME];
    int n;
    u32 dir, first = 0, prev = 0, done = 0, cb = cluster_bytes(f);
    if (!resolve(f, path, 0, &dir, name, &n) || dir_find(f, dir, name, n)) {
        return 0;
    }
    if ((u64)len > ng_fat_free(f)) {
        return 0;
    }
    while (done < len) {
        u32 c = alloc_cluster(f), k = len - done < cb ? len - done : cb;
        if (!c) {
            return 0;
        }
        if (prev) {
            fat_set(f, prev, c);
        } else {
            first = c;
        }
        memcpy(cluster_ptr(f, c), data + done, k);
        done += k;
        prev = c;
    }
    return dir_add(f, dir, name, n, ATTR_ARCHIVE, first, len) != NULL;
}

/* --- reading ---------------------------------------------------------- */

typedef struct Walk
{
    const NgFat *f;
    int (*visit)(void *ctx, const NgFatEntry *e);
    void *ctx;
    u64 bytes; /* all files' sizes so far */
    char path[MAX_PATH];
    u8 seen[(MAX_CLUSTERS + 2u + 7u) / 8u]; /* clusters of the directories walked */
} Walk;

/* Marks the clusters of the directory at cluster dir. Returns 0 if one is
   already part of a directory: on such a damaged card the walk would come
   by the same entries again and again. */
static int claim_dir(Walk *w, u32 dir)
{
    u32 c;
    for (c = dir; cluster_ok(w->f, c); c = fat_get(w->f, c)) {
        if (w->seen[c / 8u] & (1u << (c % 8u))) {
            return 0;
        }
        w->seen[c / 8u] |= (u8)(1u << (c % 8u));
    }
    return 1;
}

static int walk_dir(Walk *w, u32 dir, size_t len, int depth)
{
    DirIter it;
    if (depth > MAX_DEPTH || !claim_dir(w, dir)) {
        return 0;
    }
    memset(&it, 0, sizeof it);
    it.dir = dir;
    /* dir_next does not change the card: the cast only shares code with
       the writers. */
    while (dir_next((NgFat *)w->f, &it)) {
        NgFatEntry e;
        char name[3 * (MAX_NAME + 13) + 1];
        size_t n;
        ucs2_to_utf8(it.name, it.name_n, name);
        /* A name on a damaged card may hold the separator itself. */
        for (n = 0; name[n]; n++) {
            if (name[n] == '/') {
                name[n] = '\\';
            }
        }
        if (len + n + 2 > sizeof w->path) {
            return 0;
        }
        if (len) {
            w->path[len] = '/';
        }
        memcpy(w->path + len + (len ? 1 : 0), name, n + 1);
        e.path = w->path;
        e.is_dir = (it.e[11] & ATTR_DIR) != 0;
        e.size = e.is_dir ? 0u : rd32(it.e + 28);
        e.cluster = entry_cluster(it.e);
        if (e.cluster && !cluster_ok(w->f, e.cluster)) {
            return 0;
        }
        w->bytes += e.size;
        if (w->bytes > (u64)w->f->clusters * cluster_bytes(w->f)) {
            return 0; /* more than the volume has room for */
        }
        if (!w->visit(w->ctx, &e)) {
            return 0;
        }
        if (e.is_dir && e.cluster && !walk_dir(w, e.cluster, len + (len ? 1 : 0) + n, depth + 1)) {
            return 0;
        }
        w->path[len] = 0;
    }
    return 1;
}

int ng_fat_walk(const NgFat *f, int (*visit)(void *ctx, const NgFatEntry *e), void *ctx)
{
    Walk w;
    memset(&w, 0, sizeof w);
    w.f = f;
    w.visit = visit;
    w.ctx = ctx;
    return walk_dir(&w, 0, 0, 0);
}

int ng_fat_read(const NgFat *f, const NgFatEntry *e, u8 *out)
{
    u32 c = e->cluster, done = 0, cb = cluster_bytes(f), steps = 0;
    while (done < e->size) {
        u32 k = e->size - done < cb ? e->size - done : cb;
        if (!cluster_ok(f, c) || ++steps > f->clusters) {
            return 0;
        }
        memcpy(out + done, cluster_ptr(f, c), k);
        done += k;
        c = fat_get(f, c);
    }
    return 1;
}
