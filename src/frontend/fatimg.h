/* ngage-emu: a FAT16 memory card image in memory.
 *
 * The card the phone sees is built from a folder or a zip file on the
 * host: an MBR with one FAT16 partition (type 06h) starting at sector 32,
 * 512-byte sectors, two FATs, 512 root directory entries, long file names
 * (VFAT) where a name is not a plain upper-case 8.3 name. The same code
 * reads the image back after a run, to write the phone's changes to a
 * folder; it also reads a card the phone has formatted itself, with or
 * without an MBR (FAT16 only). */
#ifndef NG_FATIMG_H
#define NG_FATIMG_H

#include "ng_types.h"

#define NG_FAT_SECTOR 512u

typedef struct NgFat
{
    u8 *img;          /* the whole card, sectors * 512 bytes */
    u32 sectors;      /* of the card */
    u32 part;         /* first sector of the FAT16 volume */
    u32 spc;          /* sectors per cluster */
    u32 fat;          /* first sector of the first FAT */
    u32 fat_sectors;  /* of each FAT */
    u32 nfats;        /* FATs */
    u32 root;         /* first sector of the root directory */
    u32 root_entries; /* in the root directory */
    u32 data;         /* first sector of cluster 2 */
    u32 clusters;     /* data clusters (numbered from 2) */
    u32 next_free;    /* allocation hint */
} NgFat;

/* Writes an empty card: MBR, boot sector, FATs, root directory with the
 * volume label (up to 11 characters, upper case). sectors must be at least
 * 16384 (8 MB). Returns 0 if the size is not usable. */
int ng_fat_format(NgFat *f, u8 *img, u32 sectors, const char *label);

/* Takes an existing card image. Returns 0 if it holds no FAT16 volume. */
int ng_fat_open(NgFat *f, u8 *img, u32 sectors);

/* Creates directory path ("System/Apps/Game", '/' or '\\' between names)
 * and any missing parents; an existing one is fine. Returns 0 if the card
 * is full or a name is not allowed. */
int ng_fat_mkdir(NgFat *f, const char *path);

/* Writes a file of len bytes at path, creating its directories. The file
 * must not exist yet. Returns 0 if the card is full or a name is not
 * allowed. */
int ng_fat_write(NgFat *f, const char *path, const u8 *data, u32 len);

/* An entry found by ng_fat_walk. */
typedef struct NgFatEntry
{
    const char *path; /* from the root, '/' between names */
    int is_dir;
    u32 size;    /* bytes, files only */
    u32 cluster; /* first cluster, 0 if none */
} NgFatEntry;

/* Calls visit for every directory and file, parents before what is in
 * them. Stops and returns 0 when visit returns 0 or the card is damaged
 * (a loop, a cluster out of range or files larger than the volume); 1 when
 * all were visited. The names are the card's, whatever wrote it: check them
 * before using one as a path on the host. A '/' in a name comes as '\\'. */
int ng_fat_walk(const NgFat *f, int (*visit)(void *ctx, const NgFatEntry *e), void *ctx);

/* Copies a file's contents (e->size bytes) to out. Returns 0 if its
 * cluster chain is shorter than its size. */
int ng_fat_read(const NgFat *f, const NgFatEntry *e, u8 *out);

/* Bytes the data area has free. */
u64 ng_fat_free(const NgFat *f);

#endif
