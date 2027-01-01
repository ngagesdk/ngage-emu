/* Checks the memory card's file system, FAT16 or FAT32, after it was not
 * unmounted. Goes through it twice: the first time it only looks, and only if it
 * understands all that it finds, it corrects in the second. What it corrects:
 * - clusters that belong to no file are free again;
 * - a file whose chain of clusters breaks off, or is shorter than its size, ends
 *   there, and one with a longer chain gives the rest back;
 * - the second copy of the table is as the first.
 * It leaves alone a card with a broken folder, or with two files in one place.
 * No Linux in here: the emulator's tests use it, too. */
#ifndef FATCHECK_H
#define FATCHECK_H

#include <stdlib.h>
#include <string.h>

/* Reads or writes one sector of 512 bytes; not 0: it could not. */
typedef int FatSector(void *with, unsigned int sector, unsigned char *b, int write);

typedef enum FatResult
{
    FAT_CLEAN = 0,    /* else how many corrections */
    FAT_UNKNOWN = -1, /* not FAT16 or FAT32, or no memory for it */
    FAT_BROKEN = -2,  /* more than this can correct; nothing was written */
    FAT_UNREADABLE = -3
} FatResult;

typedef struct FatCheck
{
    FatSector *sector;
    void *with;
    int wide; /* FAT32 */
    int repair;
    int fixed, broken, failed;
    unsigned int table, table_size, tables, root, root_size, data, per_cluster, clusters, info;
    unsigned int cached; /* sector of the table in b */
    int changed;
    unsigned char b[512], entry[512], other[512];
    unsigned char *used; /* a bit for each cluster */
    unsigned int *folders;
    unsigned int n_folders, max_folders;
} FatCheck;

static unsigned int fat_get(const unsigned char *p, int n)
{
    unsigned int v = 0;

    while (n--) {
        v = v << 8 | p[n];
    }
    return v;
}

static void fat_put(unsigned char *p, int n, unsigned int v)
{
    for (; n--; v >>= 8) {
        *p++ = (unsigned char)v;
    }
}

static void fat_io(FatCheck *f, unsigned int sector, unsigned char *b, int write)
{
    if (!f->failed && (!write || f->repair) && f->sector(f->with, sector, b, write)) {
        f->failed = 1;
    }
    if (f->failed && !write) {
        memset(b, 0, 512);
    }
}

static void fat_flush(FatCheck *f)
{
    unsigned int i;

    for (i = 0; f->changed && i < f->tables; i++) {
        fat_io(f, f->cached + i * f->table_size, f->b, 1);
    }
    f->changed = 0;
}

static unsigned char *fat_at(FatCheck *f, unsigned int cluster)
{
    unsigned int at = cluster * (f->wide ? 4 : 2), sector = f->table + at / 512;

    if (sector != f->cached) {
        fat_flush(f);
        f->cached = sector;
        fat_io(f, sector, f->b, 0);
    }
    return f->b + at % 512;
}

/* What follows a cluster: 0 free, 1 the end, 2 on: another one; 0xfffffff7: bad */
static unsigned int fat_next(FatCheck *f, unsigned int cluster)
{
    unsigned int v = fat_get(fat_at(f, cluster), f->wide ? 4 : 2);

    if (f->wide) {
        v &= 0xfffffff;
        return v >= 0xffffff8 ? 1 : v == 0xffffff7 ? 0xfffffff7
                                : v == 1           ? 0
                                                   : v;
    }
    return v >= 0xfff8 ? 1 : v == 0xfff7 ? 0xfffffff7
                         : v == 1        ? 0
                                         : v;
}

/* Only in memory while it just looks, and not even there: a later look at the
 * same sector is to see what is on the card. */
static void fat_set(FatCheck *f, unsigned int cluster, unsigned int v)
{
    unsigned char *p = fat_at(f, cluster);

    if (!f->repair) {
        return;
    }
    if (f->wide) {
        fat_put(p, 4, (fat_get(p, 4) & 0xf0000000) | (v & 0xfffffff));
    } else {
        fat_put(p, 2, v);
    }
    f->changed = 1;
}

static int fat_valid(const FatCheck *f, unsigned int cluster)
{
    return cluster >= 2 && cluster < f->clusters + 2;
}

/* Marks a chain as used, at most most clusters of it; returns how many. More
 * than that are left for the search for clusters without a file. */
static unsigned int fat_chain(FatCheck *f, unsigned int cluster, unsigned int most, int folder)
{
    unsigned int n = 0, last = 0, next;

    while (fat_valid(f, cluster) && n < most) {
        if (f->used[cluster / 8] & 1 << cluster % 8) {
            f->broken = 1; /* in two chains, or in a circle */
            return n;
        }
        next = fat_next(f, cluster);
        if (next == 0 || next == 0xfffffff7) { /* a chain does not go on into a free cluster */
            break;
        }
        f->used[cluster / 8] |= 1 << cluster % 8;
        n++;
        last = cluster;
        cluster = next;
    }
    if (cluster == 1 && last) {
        return n;
    }
    if (folder) {
        f->broken = 1; /* what the rest of it had would look like nobody's */
    } else if (last) {
        fat_set(f, last, 0xfffffff);
        f->fixed++;
    }
    return n;
}

static void fat_folder(FatCheck *f, unsigned int cluster)
{
    if (f->n_folders == f->max_folders) {
        unsigned int *more = (unsigned int *)realloc(f->folders, (f->max_folders + 256) * sizeof *more);

        if (!more) {
            f->broken = 1;
            return;
        }
        f->folders = more;
        f->max_folders += 256;
    }
    f->folders[f->n_folders++] = cluster;
}

/* One sector of a folder; 0 after its last entry. */
static int fat_entries(FatCheck *f, unsigned int sector, int first)
{
    int i, changed = 0, more = 1;

    fat_io(f, sector, f->entry, 0);
    if (first && (memcmp(f->entry, ".          ", 11) || memcmp(f->entry + 32, "..         ", 11))) {
        f->broken = 1; /* no folder */
        return 0;
    }
    for (i = first ? 64 : 0; i < 512 && more; i += 32) {
        unsigned char *e = f->entry + i;
        unsigned int start, size, bytes = f->per_cluster * 512, need, n;

        if (!e[0]) {
            more = 0;
            break;
        }
        if (e[0] == 0xe5 || (e[11] & 0x3f) == 0x0f || e[11] & 8) { /* deleted, a long name, the card's name */
            continue;
        }
        start = fat_get(e + 26, 2) | (f->wide ? fat_get(e + 20, 2) << 16 : 0);
        size = fat_get(e + 28, 4);
        if (e[11] & 0x10) {
            if (!fat_valid(f, start)) {
                f->broken = 1;
            } else if (fat_chain(f, start, f->clusters, 1)) {
                fat_folder(f, start);
            }
            continue;
        }
        need = size / bytes + (size % bytes != 0);
        n = need ? fat_chain(f, start, need, 0) : 0;
        if (n < need) {
            size = n * bytes;
            fat_put(e + 28, 4, size);
            f->fixed++;
            changed = 1;
        }
        if (!n && start) {
            fat_put(e + 26, 2, 0);
            fat_put(e + 20, 2, f->wide ? 0 : fat_get(e + 20, 2));
            f->fixed += n == need;
            changed = 1;
        }
    }
    if (changed) {
        fat_io(f, sector, f->entry, 1);
    }
    return more;
}

static void fat_pass(FatCheck *f)
{
    unsigned int i, k, c, n;

    memset(f->used, 0, f->clusters / 8 + 1);
    f->n_folders = 0;
    f->fixed = 0;
    if (f->wide) {
        if (!fat_valid(f, f->root) || !fat_chain(f, f->root, f->clusters, 1)) {
            f->broken = 1;
        }
        fat_folder(f, f->root);
    } else {
        for (i = 0; i < f->root_size && fat_entries(f, f->root + i, 0); i++) {
        }
    }
    for (k = 0; k < f->n_folders && !f->broken && !f->failed; k++) {
        int more = 1;

        c = f->folders[k];
        for (n = 0; fat_valid(f, c) && more && n <= f->clusters; n++) {
            for (i = 0; i < f->per_cluster && more && !f->broken; i++) {
                more = fat_entries(f, f->data + (c - 2) * f->per_cluster + i, !n && !i && (!f->wide || k));
            }
            c = fat_next(f, c);
        }
    }
    if (f->broken || f->failed) {
        return;
    }
    for (c = 2, n = 0; c < f->clusters + 2; c++) {
        if (!(f->used[c / 8] & 1 << c % 8)) {
            unsigned int v = fat_next(f, c);

            if (v && v != 0xfffffff7) {
                fat_set(f, c, 0);
                n = 1;
            }
        }
    }
    f->fixed += (int)n;
    fat_flush(f);
    f->cached = 0;
    for (i = 0, n = 0; i < f->table_size && f->tables > 1; i++) {
        fat_io(f, f->table + i, f->b, 0);
        for (k = 1; k < f->tables; k++) {
            fat_io(f, f->table + k * f->table_size + i, f->other, 0);
            if (memcmp(f->b, f->other, 512)) {
                fat_io(f, f->table + k * f->table_size + i, f->b, 1);
                n = 1;
            }
        }
    }
    f->fixed += (int)n;
}

/* The mark that Linux sets while it can write, in the sector where the file
 * system starts. Symbian's and the PC's, in the table, counts as well. */
static int fat_marked(FatCheck *f)
{
    unsigned char *p;

    fat_io(f, 0, f->entry, 0);
    p = fat_at(f, 1);
    return f->entry[f->wide ? 0x41 : 0x25] & 1 || !(p[f->wide ? 3 : 1] & (f->wide ? 8 : 0x80));
}

/* always: also a card without the mark */
static int fat_check_as(FatSector *sector, void *with, int always)
{
    static FatCheck f;
    unsigned int all, size;
    int r;

    memset(&f, 0, sizeof f);
    f.sector = sector;
    f.with = with;
    fat_io(&f, 0, f.entry, 0);
    if (f.failed) {
        return FAT_UNREADABLE;
    }
    f.per_cluster = f.entry[13];
    f.table = fat_get(f.entry + 14, 2);
    f.tables = f.entry[16];
    f.root_size = (fat_get(f.entry + 17, 2) * 32 + 511) / 512;
    all = fat_get(f.entry + 19, 2);
    all = all ? all : fat_get(f.entry + 32, 4);
    f.table_size = fat_get(f.entry + 22, 2);
    f.wide = !f.table_size;
    f.table_size = f.wide ? fat_get(f.entry + 36, 4) : f.table_size;
    if (fat_get(f.entry + 510, 2) != 0xaa55 || fat_get(f.entry + 11, 2) != 512 || !f.per_cluster || f.per_cluster & (f.per_cluster - 1) || !f.table || !f.tables || f.tables > 2 || !f.table_size || f.table_size > 0x100000 || (f.wide && (f.root_size || fat_get(f.entry + 40, 2) & 0x80))) {
        return FAT_UNKNOWN;
    }
    f.root = f.table + f.tables * f.table_size;
    f.data = f.root + f.root_size;
    if (all <= f.data) {
        return FAT_UNKNOWN;
    }
    f.clusters = (all - f.data) / f.per_cluster;
    size = f.table_size * (f.wide ? 128 : 256);
    if (f.wide) {
        f.root = fat_get(f.entry + 44, 4);
        f.info = fat_get(f.entry + 48, 2);
    }
    if (f.wide ? f.clusters < 65525 : f.clusters < 4085 || f.clusters >= 65525) {
        return FAT_UNKNOWN;
    }
    if (size < f.clusters + 2) {
        return FAT_UNKNOWN;
    }
    if (!fat_marked(&f) && !always) {
        return f.failed ? FAT_UNREADABLE : FAT_CLEAN;
    }
    f.used = (unsigned char *)malloc(f.clusters / 8 + 1);
    if (!f.used) {
        return FAT_UNKNOWN;
    }
    fat_pass(&f);
    if (!f.broken && !f.failed) {
        f.repair = 1;
        f.cached = 0;
        fat_pass(&f);
        if (!f.failed && f.wide && f.info && f.info != 0xffff) { /* how many are free: not known */
            fat_io(&f, f.info, f.entry, 0);
            if (fat_get(f.entry, 4) == 0x41615252) {
                fat_put(f.entry + 488, 4, 0xffffffff);
                fat_io(&f, f.info, f.entry, 1);
            }
        }
        if (!f.failed) { /* last: the marks */
            unsigned char *p;

            f.cached = 0;
            p = fat_at(&f, 1);
            p[f.wide ? 3 : 1] |= f.wide ? 8 : 0x80;
            f.changed = 1;
            fat_flush(&f);
            fat_io(&f, 0, f.entry, 0);
            f.entry[f.wide ? 0x41 : 0x25] &= (unsigned char)~1;
            fat_io(&f, 0, f.entry, 1);
        }
    }
    r = f.failed ? FAT_UNREADABLE : f.broken ? FAT_BROKEN
                                             : f.fixed;
    free(f.used);
    free(f.folders);
    return r;
}

__attribute__((unused)) static int fat_check(FatSector *sector, void *with) { return fat_check_as(sector, with, 0); }

#endif
