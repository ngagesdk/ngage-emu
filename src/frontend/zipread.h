/* ngage-emu: reading zip files (PKWARE APPNOTE 6.3: the central directory,
 * stored and deflated entries, RFC 1951). Only reads: a zip given as the
 * memory card is never written to. No zip64, no encryption, no
 * multi-part archives. */
#ifndef NG_ZIPREAD_H
#define NG_ZIPREAD_H

#include "ng_types.h"

#include <stddef.h>

typedef struct NgZip
{
    const u8 *data; /* the whole file */
    size_t size;
    u32 entries;
    u32 dir, dir_size; /* the central directory */
} NgZip;

typedef struct NgZipEntry
{
    char name[1024]; /* UTF-8, '/' between names; directories end in '/' */
    u32 method;      /* 0 stored, 8 deflated */
    u32 csize, usize, crc;
    u32 local; /* offset of the local header */
} NgZipEntry;

/* Finds the central directory. Returns 0 if data is not a zip file this
 * reader takes. */
int ng_zip_open(NgZip *z, const u8 *data, size_t size);

/* The central directory's entries in order: start with *pos = 0; each
 * call fills e and moves on. Returns 0 at the end, or if an entry is
 * damaged or its name too long (then *pos is NG_ZIP_DAMAGED). */
#define NG_ZIP_DAMAGED 0xFFFFFFFFu
int ng_zip_next(const NgZip *z, u32 *pos, NgZipEntry *e);

/* Unpacks an entry into out (e->usize bytes) and checks its CRC. Returns
 * 0 if the method is not supported or the data is damaged. */
int ng_zip_extract(const NgZip *z, const NgZipEntry *e, u8 *out);

/* Inflates raw deflate data (RFC 1951) of n bytes into out, exactly
 * out_n bytes. Returns 1 on success. */
int ng_inflate(const u8 *in, size_t n, u8 *out, size_t out_n);

/* CRC-32 (ISO-HDLC, as zip uses it) of n bytes. */
u32 ng_crc32(const u8 *p, size_t n);

#endif
