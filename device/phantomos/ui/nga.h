/* An app that has its source code with it: a file .nga in nglinux/apps. phantomos.py --app
 * makes it, and only builds from the files that it puts in. Linux starts it like any other
 * program, as what comes after the program does not matter to it:
 *
 *   the program (ELF), the sources, packed with Deflate, NgaEnd, AppLabel (apps.h)
 *
 * The sources are one after the other: the name and a line end, the size and a line end, and
 * the file. Only such an app can be sent to somebody with Arena. That there are sources can
 * be seen here, but not that the program was made of them: phantomos.py --verify builds it
 * again and compares. */
#ifndef NGA_H
#define NGA_H

#include "inflate.h"

#define NGA_MARK  "NGASRC1" /* and a zero */
#define NGA_LABEL 512
#define NGA_MOST  (2 * 1024 * 1024) /* of source code */

typedef struct NgaEnd
{
    unsigned int program, packed, whole, crc; /* of the whole sources */
} NgaEnd;

#define NGA_END 32 /* bytes in the file: the mark, these four, and eight that are 0 */

static int nga_end(NgaEnd *e, const unsigned char *b, unsigned int size)
{
    if (memcmp(b, NGA_MARK, 8)) {
        return 0;
    }
    e->program = pk_get(b + 8, 4);
    e->packed = pk_get(b + 12, 4);
    e->whole = pk_get(b + 16, 4);
    e->crc = pk_get(b + 20, 4);
    return e->program > 52 && e->program < size && e->packed && e->packed < size && e->whole && e->whole <= NGA_MOST &&
           !pk_get(b + 24, 4) && !pk_get(b + 28, 4) && e->program + e->packed + NGA_END + NGA_LABEL == size;
}

/* A name that stays below the folder where it is unpacked */
static int nga_name(const char *s, int n)
{
    int i, begins = 1;

    for (i = 0; i < n; i++) {
        if ((unsigned char)s[i] < ' ' || strchr("\\:*?\"<>|\177", s[i]) || (begins && (s[i] == '.' || s[i] == '/' || s[i] == ' '))) {
            return 0;
        }
        begins = s[i] == '/';
    }
    return n > 0 && n < 100 && !begins;
}

/* The file at *at of n bytes: where its name and it begin, or 0 at the end or if it is none */
static int nga_next(const char *all, int n, int *at, const char **name, int *name_n, const char **file, int *file_n)
{
    int i = *at, size = 0, digits = 0;

    *name = all + i;
    for (; i < n && all[i] != '\n'; i++) {
    }
    *name_n = i - *at;
    if (i == n || !nga_name(*name, *name_n)) {
        return 0;
    }
    for (i++; i < n && all[i] >= '0' && all[i] <= '9' && digits < 8; i++, digits++) {
        size = size * 10 + all[i] - '0';
    }
    if (!digits || i == n || all[i] != '\n' || size > n - i - 1) {
        return 0;
    }
    *file = all + i + 1;
    *file_n = size;
    *at = i + 1 + size;
    return 1;
}

static int nga_is_code(const char *name, int n)
{
    static const char *const ends[] = { ".c", ".h", ".S", ".s", ".cpp", ".cc", ".rs", ".zig", ".pas", ".asm" };
    int i, k;

    for (i = 0; i < (int)(sizeof ends / sizeof ends[0]); i++) {
        k = (int)strlen(ends[i]);
        if (n > k && !memcmp(name + n - k, ends[i], (size_t)k)) {
            return 1;
        }
    }
    return 0;
}

/* How many files, or 0 if there is anything else, or no code */
static int nga_count(const char *all, int n)
{
    const char *name, *file;
    int at = 0, files = 0, code = 0, name_n, file_n, i;

    while (at < n) {
        if (!nga_next(all, n, &at, &name, &name_n, &file, &file_n)) {
            return 0;
        }
        files++;
        if (nga_is_code(name, name_n)) {
            for (i = 0; i < file_n; i++) {
                code += file[i] > ' ';
            }
        }
    }
    return code >= 20 ? files : 0;
}

#endif
