/* ngage-emu: the memory card for a run, from a folder, a zip file or an
 * image of a real card.
 *
 * A folder's or zip file's files are read into memory and laid out as a
 * FAT16 card image (fatimg.h) that the machine's MMC serves. An
 * AaruFormat image (aaruimg.h) is the real card: its blocks, and its CID,
 * CSD and OCR; its files are read from its FAT16 volume. The phone may
 * change the card; those changes stay in memory and are gone when the run
 * ends, unless the card was made writable (run --mmc-writable): then they
 * are written back to the folder at the end. A zip file or an image is
 * never written. */
#ifndef NG_CARD_H
#define NG_CARD_H

#include "aaruimg.h"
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
    int is_image;    /* a real card's image: real holds its registers */
    NgAaruCard real; /* (its image moved to image) */
    u8 *image;       /* the card, blocks * 512 bytes */
    u32 blocks;
} NgCard;

/* Reads a folder, a zip file or an AaruFormat image; NULL makes an empty card.
 * Returns 0 with a reason in err. */
int ng_card_load(NgCard *c, const char *path, char *err, int errlen);

/* Stage a host application and boot recognizer on a folder/zip card in memory. */
int ng_card_stage_app(NgCard *c, const char *app, const char *recognizer, char *err, int errlen);

/* Lays the files out as a card with room to spare (an image is a card
 * already). Returns 0 with a reason in err. */
int ng_card_build(NgCard *c, char *err, int errlen);

/* Looks for an ECP-protected game (a folder with nc.dat, cwivenc.dat,
 * cis.dat and cwp.dat, and one .app). Returns 1 with its token, 0 if there
 * is none, -1 if there is one whose token cannot be found (a reason in
 * msg). */
int ng_card_ecp(const NgCard *c, u8 token[NG_ECP_TOKEN], char *msg, int msglen);

/* A file on the card by its path (any case), or NULL. */
const NgCardFile *ng_card_file(const NgCard *c, const char *path);

/* Writes the phone's changes back to the folder: new and changed files,
 * and removes the files the phone deleted. Returns 0 with a reason in
 * err (what was written stays written). */
int ng_card_save(NgCard *c, char *err, int errlen);

/* Whether a path from the card ('/' between names) stays inside the folder
 * it is put into on this computer. ng_card_save leaves out new files whose
 * path does not. */
int ng_card_path_ok(const char *path);

void ng_card_free(NgCard *c);

#endif
