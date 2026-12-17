/* ngage-emu: the memory card for a run, from a folder or a zip file.
 *
 * The files are read into memory and laid out as a FAT16 card image
 * (fatimg.h) that the machine's MMC serves. The phone may change the
 * image; those changes stay in memory and are gone when the run ends,
 * unless the card was made writable (run --mmc-writable): then they are
 * written back to the folder at the end. A zip file is never written. */
#ifndef NG_CARD_H
#define NG_CARD_H

#include "ecp.h"
#include "ng_types.h"

#include <stddef.h>

typedef struct NgCardFile
{
    char *path; /* from the card's root, '/' between names */
    u8 *data;   /* NULL for a directory */
    u32 size;
    int is_dir;
    int seen; /* scratch, while writing back */
} NgCardFile;

typedef struct NgCard
{
    NgCardFile *files;
    int n, cap;
    char *source; /* the folder or zip file */
    int is_zip;
    u8 *image; /* the card, blocks * 512 bytes */
    u32 blocks;
} NgCard;

/* Reads a folder or a zip file. Returns 0 with a reason in err. */
int ng_card_load(NgCard *c, const char *path, char *err, int errlen);

/* Lays the files out as a card with room to spare. Returns 0 with a
 * reason in err. */
int ng_card_build(NgCard *c, char *err, int errlen);

/* Looks for an ECP-protected game (a folder with nc.dat, cwivenc.dat,
 * cis.dat and cwp.dat, and one .app). Returns 1 with its token, 0 if there
 * is none, -1 if there is one whose token cannot be found (a reason in
 * msg). */
int ng_card_ecp(const NgCard *c, u8 token[NG_ECP_TOKEN], char *msg, int msglen);

/* Writes the phone's changes back to the folder: new and changed files,
 * and removes the files the phone deleted. Returns 0 with a reason in
 * err (what was written stays written). */
int ng_card_save(NgCard *c, char *err, int errlen);

void ng_card_free(NgCard *c);

#endif
