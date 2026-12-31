/* Installs Symbian's SIS files, those of Symbian OS 6 to 8. Each goes into a folder of its
 * own in nglinux/games, which is the program's E: when it runs, so that it finds its
 * files there and nothing gets mixed. No screen here: what there is to ask goes through
 * the functions in Sis. The card has to be writable already.
 *
 * A file has a header, then a record for each line of the .pkg file, the last one first.
 * What they point to comes after that; each file is packed with zlib. */
#ifndef SIS_H
#define SIS_H

#include "files.h"
#include "inflate.h"

#define SIS_NOTE  "nglinux/sis.txt" /* in the folder: that it came from here (symbian/files.h) */
#define SIS_NAME  60
#define SIS_BUF   4096
#define SIS_NODES 4096   /* in one condition: a crafted one would take for ever */
#define SIS_FRESH ".new" /* added to a file's name until all of it is there */
#define SIS_DEEP  16     /* conditions in conditions, and in each */
#define SIS_MOST  20000  /* records */
#define SIS_INNER 3      /* SIS files in SIS files */
#define SIS_TEXTS 16384

enum
{
    SIS_OK,
    SIS_CANCEL,
    SIS_NOT,    /* it is something else */
    SIS_NEWER,  /* for Symbian 9 */
    SIS_BROKEN, /* it is not whole */
    SIS_FULL,
    SIS_FAILED,
    SIS_MEMORY
};

/* The kinds of a file, and of a text that is shown */
enum
{
    SIS_FILE,
    SIS_TEXT,
    SIS_PART,  /* another SIS file */
    SIS_RUN,   /* a program to run as it is installed: here it is only copied */
    SIS_LATER, /* one that the program makes itself */

    SIS_SKIPS = 1 /* no: without the next file. More: no installation */
};

typedef struct Sis
{
    /* To be set before */
    int phone;                                      /* the number of this phone's model, as conditions have it */
    int (*text)(char *s, int question);             /* shows a text: 0 for "no" */
    int (*option)(const char *name);                /* install this part? */
    int (*step)(const char *file, unsigned int kb); /* now and then: 1 to stop */
    char folder[FL_PATH];                           /* where it goes */

    /* What it is */
    char name[SIS_NAME];
    int major, minor, build;
    unsigned int files, kb; /* done so far */

    /* For itself */
    int fd, languages, language, flat, unicode, inner;
    unsigned int size, chosen[4]; /* a bit for each of its options */
    unsigned int options;         /* how many so far */
    unsigned char *work;          /* SIS_BUF, and twice PK_WINDOW */
    int out;                      /* the file that is written, or -1 */
    unsigned int left, wrote, whole, a, b;
    int nodes;  /* of a condition, so far */
    char *into; /* or it goes here, of into_n bytes */
    int into_n, error;
    char path[FL_PATH];
} Sis;

static int sis_read(Sis *s, unsigned int at, void *to, unsigned int n)
{
    return at <= s->size && n <= s->size - at && lseek(s->fd, (off_t)at, SEEK_SET) == (off_t)at && read(s->fd, to, n) == (long)n;
}

/* The number at that place; error is set if there is none */
static unsigned int sis_get(Sis *s, unsigned int at, int n)
{
    unsigned char b[4];

    if (!sis_read(s, at, b, (unsigned int)n)) {
        s->error = SIS_BROKEN;
        return 0;
    }
    return pk_get(b, n);
}

/* A string as Latin-1, which the card's names are: length and place are at that place */
static int sis_string(Sis *s, unsigned int n, unsigned int from, char *to, int max)
{
    unsigned char b[2 * 256];
    int i, wide = s->unicode ? 2 : 1;

    if (n > sizeof b || (int)n / wide >= max || !sis_read(s, from, b, n)) {
        s->error = SIS_BROKEN;
        return 0;
    }
    for (i = 0; i < (int)n / wide; i++) {
        unsigned int c = pk_get(b + i * wide, wide);

        to[i] = c && c < 256 ? (char)c : '_';
    }
    to[i] = 0;
    return i;
}

/* --- What is packed --- */

static Sis *sis_now; /* for the two functions that inflate.h calls */

static int sis_more(PkBits *b)
{
    Sis *s = sis_now;
    unsigned int n = s->left < SIS_BUF ? s->left : SIS_BUF;

    if (!n || read(s->fd, s->work, n) != (long)n) {
        return 0;
    }
    s->left -= n;
    b->in_at = 0;
    b->in_n = (int)n;
    return 1;
}

/* n bytes that came out: into the file or the memory */
static int sis_put(Sis *s, const unsigned char *p, unsigned int n)
{
    unsigned int i;

    for (i = 0; i < n; i++) { /* Adler-32 */
        s->a += p[i];
        s->b += s->a;
        if (i % 2048 == 2047 || i == n - 1) {
            s->a %= 65521;
            s->b %= 65521;
        }
    }
    if (!s->into && n > s->whole - s->wrote) { /* more than it says: before the card is full of it */
        s->error = SIS_BROKEN;
        return 0;
    }
    if (s->into) {
        if (s->wrote + n >= (unsigned int)s->into_n) {
            n = (unsigned int)s->into_n - 1 - s->wrote; /* a long text is cut */
        }
        memcpy(s->into + s->wrote, p, n);
        s->into[s->wrote + n] = 0;
    } else if (write(s->out, p, n) != (long)n) {
        s->error = SIS_FULL;
        return 0;
    }
    s->wrote += n;
    s->kb += n / 1024;
    if (s->step && s->step(s->into ? "" : strrchr(s->path, '/') + 1, s->kb)) {
        s->error = SIS_CANCEL;
        return 0;
    }
    return 1;
}

static int sis_room(PkBits *b)
{
    int n = b->out_at - PK_WINDOW;

    /* What is older than the window has been written, but for the first time */
    if (!sis_put(sis_now, b->out + PK_WINDOW, (unsigned int)n)) {
        return 0;
    }
    memmove(b->out, b->out + n, PK_WINDOW);
    b->out_at = PK_WINDOW;
    return 1;
}

/* Unpacks what is at that place into s->out or s->into */
static int sis_unpack(Sis *s, unsigned int at, unsigned int packed, unsigned int whole)
{
    unsigned char h[4];
    PkBits b;

    s->whole = whole;
    s->wrote = s->b = 0;
    s->a = 1;
    if (at > s->size || packed > s->size - at) {
        return s->error = SIS_BROKEN;
    }
    if (s->flat) {
        for (whole = 0; whole < packed && !s->error;) {
            unsigned int n = packed - whole < SIS_BUF ? packed - whole : SIS_BUF;

            if (!sis_read(s, at + whole, s->work, n)) {
                return s->error = SIS_BROKEN;
            }
            sis_put(s, s->work, n);
            whole += n;
        }
        return s->error;
    }
    if (packed < 6 || !sis_read(s, at + packed - 4, h, 4)) {
        return whole ? s->error = SIS_BROKEN : s->error;
    }
    memset(&b, 0, sizeof b);
    b.in = s->work;
    /* The first half is the window, empty at first */
    b.out = s->work + SIS_BUF;
    b.out_n = 2 * PK_WINDOW;
    b.out_at = PK_WINDOW;
    memset(b.out, 0, PK_WINDOW);
    b.more = sis_more;
    b.room = sis_room;
    sis_now = s;
    s->left = packed - 6;
    if (lseek(s->fd, (off_t)at + 2, SEEK_SET) < 0 || !pk_inflate_all(&b)) {
        return s->error = s->error ? s->error : SIS_BROKEN;
    }
    if (b.out_at > PK_WINDOW && !sis_put(s, b.out + PK_WINDOW, (unsigned int)(b.out_at - PK_WINDOW))) {
        return s->error;
    }
    if ((!s->into && s->wrote != whole) || (s->b << 16 | s->a) != ((unsigned int)h[0] << 24 | (unsigned int)h[1] << 16 | (unsigned int)h[2] << 8 | h[3])) {
        s->error = SIS_BROKEN;
    }
    return s->error;
}

/* --- Conditions --- */

/* Where a file of the .pkg goes: "!:\system\apps\X\X.app" is system/apps/X/X.app in the
 * folder, and so is one for C:. 0 for a name that it cannot have. */
static int sis_place(Sis *s, const char *name)
{
    int n = (int)strlen(s->folder), part = 0, dots = 0;
    const char *p = name;

    if (p[0] && p[1] == ':') {
        p += 2;
    }
    while (*p == '\\' || *p == '/') {
        p++;
    }
    if (!*p || n + (int)strlen(p) + 2 > FL_PATH) {
        return 0;
    }
    memcpy(s->path, s->folder, (size_t)n);
    s->path[n++] = '/';
    for (;; p++) {
        int c = (unsigned char)*p;

        if (!c || c == '\\' || c == '/') {
            if (!part || dots == part) { /* "", "." and ".." */
                return 0;
            }
            part = dots = 0;
            s->path[n++] = c ? '/' : 0;
            if (!c) {
                return 1;
            }
            continue;
        }
        if (c < ' ' || strchr(":*?\"<>|", c)) {
            return 0;
        }
        part++;
        dots += c == '.';
        s->path[n++] = (char)c;
    }
}

typedef struct SisValue
{
    unsigned int number, length, text; /* text: where one is, or 0 */
} SisValue;

static int sis_compare(Sis *s, const SisValue *x, const SisValue *y)
{
    char a[256], b[256];

    if (x->text && y->text) {
        sis_string(s, x->length, x->text, a, sizeof a);
        sis_string(s, y->length, y->text, b, sizeof b);
        return s->error ? 0 : strcmp(a, b);
    }
    return x->number < y->number ? -1 : x->number > y->number;
}

/* The expression at *at, which is after it then */
static SisValue sis_value(Sis *s, unsigned int *at, int deep)
{
    SisValue v = { 0, 0, 0 }, x, y;
    unsigned int kind = sis_get(s, *at, 4), n;
    struct stat st;
    char name[256];
    int c;

    *at += 4;
    s->nodes = deep ? s->nodes + 1 : 0;
    if (deep > SIS_DEEP || kind > 14 || s->nodes > SIS_NODES) {
        s->error = SIS_BROKEN;
    }
    if (s->error) {
        return v;
    }
    if (kind <= 7) {
        x = sis_value(s, at, deep + 1);
        y = sis_value(s, at, deep + 1);
        if (kind == 6 || kind == 7) {
            v.number = kind == 6 ? x.number && y.number : x.number || y.number;
            return v;
        }
        c = sis_compare(s, &x, &y);
        v.number = kind == 0 ? !c : kind == 1 ? c != 0
                                : kind == 2   ? c > 0
                                : kind == 3   ? c < 0
                                : kind == 4   ? c >= 0
                                              : c <= 0;
        return v;
    }
    if (kind <= 11) {
        x = sis_value(s, at, deep + 1);
        if (kind == 8) { /* is there this file? */
            v.number = x.text && sis_string(s, x.length, x.text, name, sizeof name) && sis_place(s, name) && !stat(s->path, &st);
        } else if (kind == 11) {
            v.number = !x.number;
        } /* else what the phone or the program can do: nothing that is known */
        return v;
    }
    n = sis_get(s, *at, 4);
    if (kind == 12) {
        v.length = n;
        v.text = sis_get(s, *at + 4, 4);
    } else if (kind == 14) {
        v.number = n;
    } else if (n == 5) { /* a variable: the phone's model */
        v.number = (unsigned int)s->phone;
    } else if (n > 0x2000 && n <= 0x2080) {
        n -= 0x2001;
        v.number = s->chosen[n / 32] >> n % 32 & 1;
    }
    *at += 8;
    return v;
}

/* --- The records --- */

/* The length of the record at that place, 0 if it is none */
static unsigned int sis_length(Sis *s, unsigned int at)
{
    unsigned int kind = sis_get(s, at, 4), n = 0;

    if (kind >= 2 && kind <= 4) {
        n = sis_get(s, at + 4, 4);
    }
    if (s->error || n > s->size) {
        return 0;
    }
    switch (kind) {
    case 0:
        return 28 + 12 + 8;
    case 1:
        return 28 + 12 * (unsigned int)s->languages + 8;
    case 2:
        return n > 128 ? 0 : 8 + 8 * (unsigned int)s->languages * n + 16;
    case 3:
    case 4:
        return 8 + n;
    case 5:
    case 6:
        return 4;
    default:
        return 0;
    }
}

static void sis_options(Sis *s, unsigned int at)
{
    unsigned int n = sis_get(s, at + 4, 4), i, l = (unsigned int)s->languages;
    char name[256];

    for (i = n; i-- && !s->error; s->options++) { /* the last one first here, too */
        unsigned int p = at + 8 + 8 * l * i + 4 * (unsigned int)s->language;

        sis_string(s, sis_get(s, p, 4), sis_get(s, p + 4 * l, 4), name, sizeof name);
        if (s->options < 128 && !s->error && (!s->option || s->option(name))) {
            s->chosen[s->options / 32] |= 1u << s->options % 32;
        }
    }
}

/* The folders on the way to s->path, from its character n on */
static void sis_folders(Sis *s, int n)
{
    char *p;

    for (p = s->path + n; (p = strchr(p, '/')) != NULL; p++) {
        *p = 0;
        mkdir(s->path, 0755);
        *p = '/';
    }
}

/* Texts are 16 bits a character or 8; to what the screen can show */
static void sis_plain(char *t, unsigned int n)
{
    unsigned int i, at = 0, wide = n > 1 && ((unsigned char)t[0] == 0xff || !t[1]) ? 2 : 1;

    for (i = wide == 2 && (unsigned char)t[0] == 0xff ? 2 : 0; i + wide <= n; i += wide) {
        unsigned int c = pk_get((unsigned char *)t + i, (int)wide);

        if (c == 0x2029 || c == 0x2028) {
            c = '\n';
        }
        if (c && c != '\r') {
            t[at++] = c < 256 ? (char)c : '?';
        }
    }
    t[at] = 0;
}

static int sis_install(Sis *s);

static int sis_file(Sis *s, unsigned int at, int *skip)
{
    unsigned int kind = sis_get(s, at + 4, 4), more = sis_get(s, at + 8, 4), l, packed, place, whole;
    int many = sis_get(s, at, 4) == 1;
    char name[256];

    l = many ? (unsigned int)s->languages : 1;
    place = at + 28 + 4 * (many ? (unsigned int)s->language : 0);
    packed = sis_get(s, place, 4);
    whole = sis_get(s, place + 8 * l, 4);
    place = sis_get(s, place + 4 * l, 4);
    sis_string(s, sis_get(s, at + 20, 4), sis_get(s, at + 24, 4), name, sizeof name);
    if (s->error || kind == SIS_LATER) {
        return s->error;
    }
    if (*skip) {
        *skip = 0;
        return 0;
    }
    if (kind == SIS_TEXT) {
        char *t = (char *)malloc(SIS_TEXTS);

        if (!t) {
            return s->error = SIS_MEMORY;
        }
        t[0] = 0;
        s->into = t;
        s->into_n = SIS_TEXTS;
        sis_unpack(s, place, packed, whole);
        s->into = NULL;
        sis_plain(t, s->wrote);
        if (!s->error && s->text && !s->text(t, more != 0)) {
            *skip = more == SIS_SKIPS;
            s->error = more > SIS_SKIPS ? SIS_CANCEL : 0;
        }
        free(t);
        return s->error;
    }
    if (kind == SIS_PART) {
        strcpy(name, "nglinux\\part0.sis");
        name[12] = (char)('0' + s->inner);
    }
    if (!sis_place(s, name)) { /* outside of the folder, or no name for a card */
        return kind == SIS_FILE ? s->error = SIS_BROKEN : 0;
    }
    sis_folders(s, (int)strlen(s->folder) + 1);
    l = (unsigned int)strlen(s->path);
    if (l + sizeof SIS_FRESH > sizeof s->path) {
        return s->error = SIS_BROKEN;
    }
    strcpy(s->path + l, SIS_FRESH); /* one that is there stays until this one is whole */
    s->out = open(s->path, O_RDWR | O_CREAT | O_TRUNC, 0755);
    if (s->out < 0) {
        return s->error = SIS_FAILED;
    }
    sis_unpack(s, place, packed, whole);
    if (!s->error && fsync(s->out)) {
        s->error = SIS_FULL;
    }
    if (kind == SIS_PART) {
        if (!s->error && s->inner < SIS_INNER) {
            Sis *t = (Sis *)malloc(sizeof *t);

            if (t) {
                *t = *s;
                t->fd = s->out;
                t->inner++;
                sis_install(t);
                s->error = t->error == SIS_NOT || t->error == SIS_NEWER ? SIS_BROKEN : t->error;
                s->files = t->files;
                s->kb = t->kb;
                free(t);
            } else {
                s->error = SIS_MEMORY;
            }
        }
        sis_place(s, name);
        strcpy(s->path + l, SIS_FRESH);
        close(s->out);
        unlink(s->path);
        return s->error;
    }
    close(s->out);
    if (!s->error) {
        char from[sizeof s->path];

        strcpy(from, s->path);
        s->path[l] = 0;
        if (syscall(__NR_rename, from, s->path)) {
            s->error = SIS_FAILED;
        }
        strcpy(s->path, from);
    }
    if (s->error) {
        unlink(s->path); /* a part of one is worse than none */
    }
    s->files++;
    return s->error;
}

/* What it is: fills name and version. s->fd is the file. */
static int sis_open(Sis *s)
{
    unsigned int i, p, l;

    s->error = 0;
    s->size = (unsigned int)lseek(s->fd, 0, SEEK_END);
    if (sis_get(s, 0, 4) == 0x10201a7a && !s->error) {
        return s->error = SIS_NEWER;
    }
    if (sis_get(s, 8, 4) != 0x10000419 || sis_get(s, 4, 4) != 0x10003a12 || s->error) {
        return s->error = SIS_NOT;
    }
    s->languages = (int)sis_get(s, 18, 2);
    i = sis_get(s, 36, 2);
    s->unicode = i & 1;
    s->flat = i >> 3 & 1;
    s->major = (int)sis_get(s, 40, 2);
    s->minor = (int)sis_get(s, 42, 2);
    s->build = (int)sis_get(s, 44, 4);
    if (s->languages < 1 || s->languages > 100) {
        return s->error = SIS_BROKEN;
    }
    l = (unsigned int)s->languages;
    s->language = s->languages - 1; /* the first in the .pkg, or English */
    p = sis_get(s, 48, 4);
    for (i = 0; i < l; i++) {
        if (sis_get(s, p + 2 * i, 2) == 1) {
            s->language = (int)i;
        }
    }
    p = sis_get(s, 64, 4) + 4 * (unsigned int)s->language;
    if (!s->inner) {
        char name[256];
        int k, n = 0;

        sis_string(s, sis_get(s, p, 4), sis_get(s, p + 4 * l, 4), name, sizeof name);
        for (k = 0; !s->error && name[k] && n < SIS_NAME - 1; k++) { /* it becomes the folder's */
            int c = (unsigned char)name[k];

            c = c < ' ' || c > 126 || strchr("\\/:*?\"<>|", c) ? ' ' : c;
            if (c != ' ' || (n && s->name[n - 1] != ' ')) {
                s->name[n++] = (char)c;
            }
        }
        while (n && (s->name[n - 1] == ' ' || s->name[n - 1] == '.')) {
            n--;
        }
        s->name[n] = 0;
        if (!n || s->name[0] == '.') {
            strcpy(s->name, "Program");
        }
    }
    return s->error;
}

static int sis_install(Sis *s)
{
    /* For each condition around: 0 none was true yet, 1 this part counts, 2 one before did */
    unsigned char state[SIS_DEEP];
    unsigned int *place, at, n, i;
    unsigned char *own = NULL;
    int deep = 0, skip = 0, off = 0;

    if (sis_open(s)) {
        return s->error;
    }
    s->options = 0;
    memset(s->chosen, 0, sizeof s->chosen);
    n = sis_get(s, 20, 2);
    at = sis_get(s, 52, 4);
    if (n > SIS_MOST) {
        return s->error = SIS_BROKEN;
    }
    place = (unsigned int *)malloc((n + 1) * sizeof *place);
    if (!s->inner) {
        s->work = own = (unsigned char *)malloc(SIS_BUF + 2 * PK_WINDOW);
    }
    if (!place || !s->work) {
        s->error = SIS_MEMORY;
    }
    for (i = 0; i < n && !s->error; i++) {
        unsigned int length = sis_length(s, at);

        if (!length) {
            s->error = SIS_BROKEN;
        }
        place[i] = at;
        at += length;
    }
    while (i-- && !s->error) {
        unsigned int kind = sis_get(s, place[i], 4);

        at = place[i] + 8;
        if (kind == 3) {
            if (deep == SIS_DEEP) {
                s->error = SIS_BROKEN;
                break;
            }
            /* In a part that does not count nothing does */
            state[deep] = off ? 2 : sis_value(s, &at, 0).number != 0;
            off += state[deep++] != 1;
        } else if (kind >= 4 && kind <= 6) {
            unsigned char *c;

            if (!deep) {
                s->error = SIS_BROKEN;
                break;
            }
            c = &state[deep - 1];
            off -= *c != 1;
            if (kind == 6) {
                deep--;
                continue;
            }
            if (*c) {
                *c = 2;
            } else {
                *c = kind == 5 || sis_value(s, &at, 0).number != 0;
            }
            off += *c != 1;
        } else if (!off && kind == 2) {
            sis_options(s, place[i]);
        } else if (!off) {
            sis_file(s, place[i], &skip);
        }
    }
    free(place);
    if (!s->inner) {
        free(own);
        s->work = NULL;
        if (!s->error) {
            static const char text[] = "Installed from a SIS file. What it looks for on C: is here, too.\r\n";
            int fd;

            sis_place(s, SIS_NOTE);
            sis_folders(s, (int)strlen(s->folder) + 1);
            fd = open(s->path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
            if (fd < 0 || write(fd, text, sizeof text - 1) != (long)sizeof text - 1 || fsync(fd)) {
                s->error = SIS_FULL;
            }
            if (fd >= 0) {
                close(fd);
            }
        }
    }
    return s->error;
}

#endif
