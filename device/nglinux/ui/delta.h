/* Makes a new system out of the one on the card and a patch, which has only what is
 * different. The kernel in an image is packed, and hardly a byte of it stays the same
 * when something in front changes. So the patch is for what is unpacked, and pack.h
 * packs the result just as the build did: the image is the same to the last byte.
 *
 * A patch, all numbers with 32 bits and the lowest byte first:
 *   "NGP1", of the old image: size, checksum, where its gzip begins; of the new one:
 *   size, checksum, where its gzip begins, how long that is unpacked, what is behind it;
 *   then for each of three parts its length packed (Deflate) and unpacked; the parts.
 * The parts are steps, changes and new bytes. Steps are numbers with 7 bits in a byte:
 *   how many new bytes; how many come from the old image, unpacked; how far that is from
 *   where the last ones ended (its sign lowest); and for those, until all are there: how
 *   many stay as they are, and to how many after these the next changes are added.
 * tools/patch.c makes patches, and packs the kernel. */
#ifndef DELTA_H
#define DELTA_H

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include "inflate.h"
#include "pack.h"

#define DELTA_HEAD 60
#define DELTA_MOST (1 << 24)

typedef struct Delta
{
    unsigned int table[256];
    int fd, to; /* the old image, unpacked, and the new one */
    unsigned char *part[3];
    int part_n[3], at[3];
    int fresh, same, plain, changed; /* what is left of a step */
    int from, left;                  /* of the old image; of what is to come */
    int bad, buffer_at, buffer_n;
    unsigned int crc, packed_crc;
    int size;
    unsigned char buffer[16384];
    Pack pack;
} Delta;

static void delta_table(Delta *d)
{
    unsigned int i, c;
    int k;

    for (i = 0; i < 256; i++) {
        for (c = i, k = 0; k < 8; k++) {
            c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
        }
        d->table[i] = c;
    }
}

static unsigned int delta_crc(const Delta *d, unsigned int crc, const unsigned char *p, int n)
{
    for (crc = ~crc; n > 0; n--) {
        crc = crc >> 8 ^ d->table[(crc ^ *p++) & 255];
    }
    return ~crc;
}

static int delta_write(Delta *d, const unsigned char *p, int n)
{
    d->packed_crc = delta_crc(d, d->packed_crc, p, n);
    d->size += n;
    return write(d->to, p, (size_t)n) == n;
}

static int delta_byte(Delta *d, int part)
{
    if (d->at[part] >= d->part_n[part]) {
        d->bad = 1;
        return 0;
    }
    return d->part[part][d->at[part]++];
}

static int delta_number(Delta *d)
{
    unsigned int v = 0;
    int c, shift = 0;

    do {
        c = delta_byte(d, 0);
        v |= (unsigned int)(c & 127) << shift;
        shift += 7;
    } while (c & 128 && shift < 28);
    return (int)v;
}

/* A byte of the old image, unpacked */
static int delta_old(Delta *d)
{
    if (d->from < d->buffer_at || d->from >= d->buffer_at + d->buffer_n) {
        d->buffer_at = d->from & ~4095;
        d->buffer_n = 0;
        if (d->from >= 0 && lseek(d->fd, d->buffer_at, SEEK_SET) == d->buffer_at) {
            d->buffer_n = (int)read(d->fd, d->buffer, sizeof d->buffer);
        }
        if (d->from < 0 || d->from >= d->buffer_at + d->buffer_n) {
            d->buffer_n = 0;
            d->bad = 1;
            return 0;
        }
    }
    return d->buffer[d->from++ - d->buffer_at];
}

/* The next bytes of the new one, unpacked; what pack.h asks for */
static int delta_get(void *with, unsigned char *to, int n)
{
    Delta *d = with;
    int i, v;

    n = n < d->left ? n : d->left;
    for (i = 0; i < n && !d->bad; i++) {
        while (!d->fresh && !d->same && !d->bad) {
            d->fresh = delta_number(d);
            d->same = delta_number(d);
            v = delta_number(d);
            d->from += v & 1 ? -(v >> 1) - 1 : v >> 1;
            d->plain = d->changed = 0;
        }
        if (d->fresh) {
            d->fresh--;
            to[i] = (unsigned char)delta_byte(d, 2);
            continue;
        }
        while (!d->plain && !d->changed && !d->bad) {
            d->plain = delta_number(d);
            d->changed = delta_number(d);
        }
        d->same--;
        v = delta_old(d);
        if (d->plain) {
            d->plain--;
        } else {
            d->changed--;
            v += delta_byte(d, 1);
        }
        to[i] = (unsigned char)v;
    }
    if (d->bad) {
        return 0;
    }
    d->left -= n;
    d->crc = delta_crc(d, d->crc, to, n);
    return n;
}

static int delta_put(void *with, const unsigned char *from, int n) { return delta_write(with, from, n); }

/* So much as it is, not packed */
static int delta_plain(Delta *d, int n)
{
    unsigned char b[512];
    int k;

    for (d->left = n; d->left;) {
        k = delta_get(d, b, sizeof b);
        if (k <= 0 || !delta_write(d, b, k)) {
            return 0;
        }
    }
    return 1;
}

/* Unpacking the old image: PkBits with files at both ends */
typedef struct DeltaIn
{
    PkBits bits;
    int from, to, bad;
    unsigned char in[8192], out[2 * PK_WINDOW];
} DeltaIn;

static int delta_more(PkBits *b)
{
    DeltaIn *i = (DeltaIn *)(void *)b;

    b->in_n = (int)read(i->from, i->in, sizeof i->in);
    b->in_at = 0;
    b->in_n = b->in_n < 0 ? 0 : b->in_n;
    return b->in_n > 0;
}

static int delta_room(PkBits *b)
{
    DeltaIn *i = (DeltaIn *)(void *)b;

    if (write(i->to, i->out, PK_WINDOW) != PK_WINDOW) {
        return 0;
    }
    memmove(i->out, i->out + PK_WINDOW, PK_WINDOW);
    b->out_at -= PK_WINDOW;
    return 1;
}

/* What is in front of the gzip, that unpacked, and what is behind it. gzip is where the
 * unpacked data begins, behind a head of 10 bytes. */
static int delta_unpack(const char *image, int gzip, const char *plain)
{
    DeltaIn *i = malloc(sizeof *i);
    int n, k, ok = 0;

    if (!i) {
        return 0;
    }
    memset(i, 0, sizeof *i);
    i->from = open(image, O_RDONLY);
    i->to = open(plain, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (i->from >= 0 && i->to >= 0) {
        for (n = gzip + 10; n > 0; n -= k) { /* with the head, which does no harm */
            k = (int)read(i->from, i->in, n < (int)sizeof i->in ? (size_t)n : sizeof i->in);
            if (k <= 0 || write(i->to, i->in, (size_t)k) != k) {
                break;
            }
        }
        i->bits.in = i->in;
        i->bits.out = i->out;
        i->bits.out_n = sizeof i->out;
        i->bits.more = delta_more;
        i->bits.room = delta_room;
        ok = !n && pk_inflate_all(&i->bits) && write(i->to, i->out, (size_t)i->bits.out_at) == i->bits.out_at;
        while (ok && (i->bits.in_at < i->bits.in_n || delta_more(&i->bits))) {
            k = i->bits.in_n - i->bits.in_at;
            ok = write(i->to, i->in + i->bits.in_at, (size_t)k) == k;
            i->bits.in_at = i->bits.in_n;
        }
    }
    if (i->from >= 0) {
        close(i->from);
    }
    if (i->to >= 0) {
        ok &= !close(i->to);
    }
    free(i);
    return ok;
}

static int delta_is(const Delta *d, const char *path, int size, unsigned int crc)
{
    unsigned char b[4096];
    unsigned int is = 0;
    int fd = open(path, O_RDONLY), n = 0, k;

    if (fd < 0) {
        return 0;
    }
    while ((k = (int)read(fd, b, sizeof b)) > 0) {
        is = delta_crc(d, is, b, k);
        n += k;
    }
    close(fd);
    return n == size && is == crc;
}

/* 1 if fresh is the new image now. plain is a file for the meantime. */
static int delta_apply(const char *old, const char *patch, const char *plain, const char *fresh)
{
    static const unsigned char gzip[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 2, 3 };
    Delta *d = malloc(sizeof *d);
    unsigned char *p = malloc(DELTA_HEAD), *more, end[8];
    int fd = open(patch, O_RDONLY), n = fd < 0 ? 0 : (int)lseek(fd, 0, SEEK_END), at = DELTA_HEAD, i, ok;
    unsigned int h[14], size;

    if (d) {
        memset(d, 0, sizeof *d);
        d->fd = d->to = -1;
    }
    ok = d && p && n >= DELTA_HEAD && n < DELTA_MOST && !lseek(fd, 0, SEEK_SET) && read(fd, p, DELTA_HEAD) == DELTA_HEAD && !memcmp(p, "NGP1", 4);
    for (i = 0; ok && i < 14; i++) {
        h[i] = pk_get(p + 4 + 4 * i, 4);
        ok = i == 1 || i == 4 || h[i] < DELTA_MOST;
    }
    if (ok) {
        delta_table(d);
        ok = delta_is(d, old, (int)h[0], h[1]);
    }
    for (i = 0; ok && i < 3; i++) {
        size = h[8 + 2 * i];
        more = malloc(size + 1);
        d->part[i] = malloc(h[9 + 2 * i] + 1);
        d->part_n[i] = (int)h[9 + 2 * i];
        at += (int)size;
        ok = more && d->part[i] && at <= n && read(fd, more, size) == (int)size && pk_inflate(more, (int)size, d->part[i], d->part_n[i]);
        free(more);
    }
    if (ok) {
        ok = delta_unpack(old, (int)h[2], plain);
        d->fd = open(plain, O_RDONLY);
        d->to = open(fresh, O_WRONLY | O_CREAT | O_TRUNC, 0755);
        ok &= d->fd >= 0 && d->to >= 0 && delta_plain(d, (int)h[5]) && delta_write(d, gzip, sizeof gzip);
    }
    if (ok) {
        d->crc = 0;
        d->left = (int)h[6];
        d->pack.get = delta_get;
        d->pack.put = delta_put;
        d->pack.with = d;
        ok = pack_all(&d->pack) && !d->bad && !d->left;
        for (i = 0; i < 4; i++) {
            end[i] = (unsigned char)(d->crc >> 8 * i);
            end[4 + i] = (unsigned char)(h[6] >> 8 * i);
        }
        ok = ok && delta_write(d, end, sizeof end) && delta_plain(d, (int)h[7]) && !fsync(d->to);
        ok &= d->size == (int)h[3] && d->packed_crc == h[4];
    }
    if (fd >= 0) {
        close(fd);
    }
    if (d) {
        for (i = 0; i < 3; i++) {
            free(d->part[i]);
        }
        if (d->fd >= 0) {
            close(d->fd);
        }
        if (d->to >= 0) {
            ok &= !close(d->to);
        }
        ok = ok && delta_is(d, fresh, (int)h[3], h[4]); /* as the card has it */
    }
    unlink(plain);
    if (!ok) {
        unlink(fresh);
    }
    free(d);
    free(p);
    return ok;
}

#endif
