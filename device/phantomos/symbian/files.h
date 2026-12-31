/* The part of Symbian's file server that a program's file calls need. For epoc.c,
 * part of kernel.h's "kernel": all is done at once, also what a program asks for
 * with a request to wait for. How each call answers was compared with Symbian
 * (files.cpp).
 *
 * E: is the memory card, C: a folder on it, D: one in memory. The card is
 * writable only while a program writes to it, see ui/store.h. */
#include <errno.h>
#include <sys/mount.h>
#include <sys/stat.h>

#define CARD      "/card"
#define FILES     64
#define MAX_NAME  256
#define PATH_SIZE (MAX_NAME * 3 + 40)
#define HERE      0x80000000u /* as a position: where the file is at */
#define PENDING   0x80000001u /* a status: not yet */

enum
{
    E_GENERAL = -2,
    E_PATH_NOT_FOUND = -12,
    E_IN_USE = -14,
    E_NOT_READY = -18,
    E_ACCESS_DENIED = -21,
    E_EOF = -25,
    E_DISK_FULL = -26,
    E_BAD_NAME = -28
};
enum
{
    READ_ONLY = 1,
    HIDDEN = 2,
    SYSTEM = 4,
    FOLDER = 0x10,
    ARCHIVE = 0x20,
    MATCH_ONLY = 0x40000000,
    WITH_TYPES = 0x10000000
};

/* E: and C: of the program: the card, or the folder a game has for itself, see
 * own_card() */
static char card_folder[PATH_SIZE] = CARD, c_folder[PATH_SIZE] = CARD "/nglinux/c";

static const struct drive
{
    char letter;
    u8 type, attributes, media; /* as a phone reports them, see TDriveInfo */
    const char *folder;
} drives[] = {
    { 'C', 6, 0x91, 0x04, c_folder },
    { 'D', 5, 0x11, 0x05, "/tmp/epoc" },
    { 'E', 3, 0x21, 0x14, card_folder },
    { 'Z', 7, 0x12, 0x08, "/tmp/rom" } /* the ROM */
};
#define DRIVES (sizeof drives / sizeof drives[0])

/* An ECP game was sold on a card that cannot be written, and checks that. E: is one
 * then, as for the emulator; what follows from it is measured with Symbian there. */
static int card_protected;

static u32 media_of(const struct drive *d) { return d->letter == 'E' && card_protected ? 0x08 : d->media; }

struct session
{
    struct object *object;
    u16 path[MAX_NAME];
    int length;
};
static struct session sessions[48];

/* Who wants to be told of changes */
#define WATCHES 32
static struct
{
    struct object *session, *thread;
    u32 *status;
} watches[WATCHES];

static struct open
{
    int kind; /* 0: free */
    struct object *session;
    int fd, writes, share, position;
    u32 rom; /* where it is there */
    dev_t dev;
    ino_t ino;
    u16 name[MAX_NAME]; /* the whole one; of a folder with what to look for */
    int length;
    /* A folder: */
    DIR *folder;
    u32 mask, types[3];
    int kept; /* an entry was read, but there was no room for it */
    struct dirent entry;
} opened[FILES];
enum
{
    A_FILE = 1,
    A_FOLDER
};

/* --- Names --- */

/* TParseBase: a name in parts, each from position to position + length */
struct parse
{
    u32 wild;
    struct
    {
        u8 position, length, present, filler;
    } part[4];
    u16 name[MAX_NAME];
    int length;
};
enum
{
    DRIVE,
    FOLDERS,
    BASE,
    EXTENSION
};

static int letter(u32 c) { return upper(c) >= 'A' && upper(c) <= 'Z'; }
static int same(const u16 *a, const u16 *b, int n)
{
    while (n > 0 && upper(*a) == upper(*b)) {
        a++;
        b++;
        n--;
    }
    return n <= 0;
}

/* Cuts a name into its parts. 0, or an error. */
static int cut(const u16 *s, int n, const u16 *part[4], int length[4])
{
    int i, from = 0, slash = -1, dot = -1;

    memset(length, 0, 4 * sizeof length[0]);
    if (n >= 2 && s[1] == ':') {
        if (!letter(s[0])) {
            return E_BAD_NAME;
        }
        part[DRIVE] = s;
        length[DRIVE] = 2;
        from = 2;
    }
    for (i = from; i < n; i++) {
        if (s[i] == '\\') {
            slash = i;
        }
    }
    if (slash >= 0) {
        if (s[from] != '\\') {
            return E_BAD_NAME; /* a folder counts from the root, or is not given */
        }
        part[FOLDERS] = s + from;
        length[FOLDERS] = slash + 1 - from;
        from = slash + 1;
    }
    for (i = from; i < n; i++) {
        if (s[i] == '.') {
            dot = i;
        }
    }
    part[BASE] = s + from;
    length[BASE] = (dot < 0 ? n : dot) - from;
    if (dot >= 0) {
        part[EXTENSION] = s + dot;
        length[EXTENSION] = n - dot;
    }
    return 0;
}

/* A name; what it does not say comes from the related one and the session's path */
static int parse(struct parse *p, struct session *s, u32 *name, const u16 *related, int related_length)
{
    const u16 *part[3][4];
    int length[3][4], i, k, r;

    memset(p, 0, sizeof *p);
    if (length_of(name) > MAX_NAME) {
        return E_BAD_NAME;
    }
    r = cut(text_of(name), length_of(name), part[0], length[0]);
    if (!r) {
        r = cut(related, related_length, part[1], length[1]);
    }
    if (r) {
        return r;
    }
    cut(s->path, s->length, part[2], length[2]);
    for (i = 0; i < 4; i++) {
        for (k = 0; k < 2 && !length[k][i]; k++) {
        }
        if (p->length + length[k][i] > MAX_NAME) {
            return E_BAD_NAME;
        }
        p->part[i].position = (u8)p->length;
        p->part[i].length = (u8)length[k][i];
        p->part[i].present = !k;
        memcpy(p->name + p->length, part[k][i], (u32)length[k][i] * 2);
        p->length += length[k][i];
        for (r = 0; i >= BASE && r < length[k][i]; r++) {
            u32 c = part[k][i][r];
            if (c == '*' || c == '?') {
                p->wild |= (i == BASE ? 1u : 2u) | 4u | (c == '?' ? 0x10u : 0x20u);
            }
        }
    }
    if (p->part[FOLDERS].length == 1) {
        p->wild |= 8;
    }
    return 0;
}

/* Is each part of the name one that a file or folder can have? */
static int valid(const u16 *s, int n)
{
    int i, start = 2;
    for (i = 2; i <= n; i++) {
        u32 c = i < n ? s[i] : '\\';
        if (c == '\\') {
            int k = i - start;
            if ((!k && i > 2 && i < n) || (k == 1 && s[start] == '.') || (k == 2 && s[start] == '.' && s[start + 1] == '.')) {
                return 0;
            }
            start = i + 1;
        } else if (c < 0x20 || c == '*' || c == '?' || c == '<' || c == '>' || c == '"' || c == '/' || c == '|' || c == ':') {
            return 0;
        }
    }
    return 1;
}

static const struct drive *drive_of(u32 c)
{
    u32 i;
    for (i = 0; i < DRIVES; i++) {
        if ((u32)drives[i].letter == upper(c)) {
            return &drives[i];
        }
    }
    return 0;
}

static int is_name(u32 *d, const char *name) /* which is in capitals */
{
    const u16 *s = text_of(d);
    int i, n = length_of(d);
    for (i = 0; i < n && name[i] && upper(s[i]) == (u8)name[i]; i++) {
    }
    return i == n && !name[i];
}

/* --- The ROM's files. When they are asked for Linux gets files with their names and
 * sizes, for all but reading them --- */

/* The ROM's file system: a table of root folders (one here); a folder is its size
 * in bytes and entries: size, address, attributes, length of the name, the name.
 * Finds a file by its name in a folder. */
static u32 rom_file(u32 folder, const u16 *name, int length)
{
    u32 at = folder + 4, end = folder + 4 + *(u32 *)folder;
    while (at < end) {
        u8 *e = (u8 *)at;
        if (e[9] == length && same((u16 *)(e + 10), name, length)) {
            return ((u32 *)at)[1];
        }
        at += (10u + e[9] * 2u + 3u) & ~3u;
    }
    return 0;
}

static u32 rom_path(const char *path) /* "system/libs" */
{
    u32 at = rom_root;
    u16 name[80];
    int n;
    while (at && *path) {
        for (n = 0; *path && *path != '/'; path++) {
            name[n++] = (u8)*path;
        }
        path += *path == '/';
        at = rom_file(at, name, n);
    }
    return at;
}

/* Where a file of the ROM is; 0: it is not one */
static u32 in_rom(const u16 *s, int n)
{
    u32 at = rom_root;
    int i, k;
    if (upper(s[0]) != 'Z') {
        return 0;
    }
    for (i = 3; at && i < n; i = k + 1) {
        for (k = i; k < n && s[k] != '\\'; k++) {
        }
        at = rom_file(at, s + i, k - i);
    }
    return at;
}

/* write(), which refuses the ROM where that is the kernel's */
static int put(int fd, const void *from, u32 size)
{
    static u8 copy[4096];
    u32 done = 0, n;
    int k;
    if ((u32)from < ROM_HEADER) {
        return (int)write(fd, from, size);
    }
    for (; done < size; done += (u32)k) {
        n = size - done < sizeof copy ? size - done : sizeof copy;
        memcpy(copy, (const u8 *)from + done, n);
        k = (int)write(fd, copy, n);
        if (k <= 0) {
            return done ? (int)done : k;
        }
    }
    return (int)done;
}

/* It only gets its size: what is in it is read from the ROM itself, which is
 * memory already. */
static void rom_stub(const char *path, u32 size)
{
    struct stat t;
    int fd;
    if (stat(path, &t)) {
        fd = open(path, O_CREAT | O_WRONLY, 0644);
        my_syscall2(__NR_ftruncate, fd, size);
        close(fd);
        chmod(path, 0444);
    }
}

/* Appends the name of something in the ROM to Linux' path, and makes the file or
 * the folder, or with a \\ at the end all that is in the folder. */
static void from_rom(char *to, const u16 *s, int n)
{
    u32 folder = rom_root, at = 0, file, end;
    char *p = to + strlen(to);
    u8 *e = 0;
    int i, k, all = s[n - 1] == '\\';

    mkdir(to, 0755);
    for (i = 3; i < n; i = k + 1) {
        for (k = i; k < n && s[k] != '\\'; k++) {
        }
        for (at = folder + 4, end = at + (folder ? *(u32 *)folder : 0), e = 0; at < end; at += (10u + e[9] * 2u + 3u) & ~3u, e = 0) {
            e = (u8 *)at;
            if (e[9] == k - i && same((u16 *)(e + 10), s + i, k - i)) {
                break;
            }
        }
        *p++ = '/';
        if (!e) {
            for (; i < k; i++) {
                *p++ = s[i] < 0x100 ? (char)s[i] : '?'; /* U+012E is no dot */
            }
            *p = 0;
            folder = 0;
            continue;
        }
        for (; i < k; i++) {
            *p++ = (char)*(u16 *)(e + 10 + 2 * (e[9] - (k - i)));
        }
        *p = 0;
        file = ((u32 *)at)[1];
        folder = e[8] & FOLDER ? file : 0;
        if (folder) {
            mkdir(to, 0755);
        } else {
            rom_stub(to, *(u32 *)at);
        }
    }
    if (all && folder) {
        for (at = folder + 4, end = at + *(u32 *)folder; at < end; at += (10u + e[9] * 2u + 3u) & ~3u) {
            e = (u8 *)at;
            *p = '/';
            for (i = 0; i < e[9]; i++) {
                p[i + 1] = (char)*(u16 *)(e + 10 + 2 * i);
            }
            p[i + 1] = 0;
            if (e[8] & FOLDER) {
                mkdir(to, 0755);
            } else {
                rom_stub(to, *(u32 *)at);
            }
        }
        *p = 0;
    }
}

/* What a SIS file installed is all in the program's folder, its E:, what it had for C:,
 * too (ui/sis.h). So a file or folder that is not on such a program's C: is looked for
 * there, and so is the folder of a new one. */
static void installed_path(char *path)
{
    static int from_sis = -1;
    static char other[PATH_SIZE], up[PATH_SIZE];
    u32 n = (u32)strlen(c_folder);
    struct stat t;
    char *p;
    int i;

    if (from_sis < 0) {
        snprintf(other, sizeof other, "%s/nglinux/sis.txt", card_folder);
        from_sis = !stat(other, &t);
    }
    if (!from_sis || !path[n] || !stat(path, &t) || snprintf(other, sizeof other, "%s%s", card_folder, path + n) >= (int)sizeof other) {
        return;
    }
    if (stat(other, &t)) {
        for (i = 0; i < 2; i++) { /* the folder: on C:, then on E: */
            strlcpy(up, i ? other : path, sizeof up);
            p = strrchr(up, '/');
            *p = 0;
            if ((stat(up, &t) == 0) != i) {
                return;
            }
        }
    }
    strlcpy(path, other, PATH_SIZE);
}

/* Linux' path for the first n characters of a whole name */
static int linux_path(char *to, const u16 *s, int n)
{
    const struct drive *d = drive_of(s[0]);
    char *p;
    int i;

    if (!valid(s, n)) {
        return E_BAD_NAME;
    }
    if (!d) {
        return E_NOT_READY;
    }
    strlcpy(to, d->folder ? d->folder : "/nowhere", PATH_SIZE);
    if (upper(s[0]) == 'Z') {
        from_rom(to, s, n);
        return 0;
    }
    p = to + strlen(to);
    while (n > 3 && s[n - 1] == '\\') {
        n--;
    }
    for (i = 2; i < n; i++) { /* the card's names are Latin-1 for Linux */
        *p++ = s[i] == '\\' ? '/' : s[i] < 0x100 ? (char)s[i]
                                                 : '?';
    }
    *p = 0;
    if (upper(s[0]) == 'C') {
        installed_path(to);
    }
    return s[0] ? 0 : E_BAD_NAME;
}

/* Of a file: it has a name and no wildcards */
static int file_path(char *to, struct parse *p, struct session *s, u32 *name)
{
    int r = parse(p, s, name, 0, 0);
    if (r) {
        return r;
    }
    return p->part[BASE].length + p->part[EXTENSION].length ? linux_path(to, p->name, p->length) : E_BAD_NAME;
}

/* The one with the last folder left out: does it exist? */
static int no_parent(const char *path)
{
    char up[PATH_SIZE];
    char *p;
    struct stat t;
    strlcpy(up, path, sizeof up);
    p = strrchr(up, '/');
    if (p) {
        *p = 0;
    }
    return stat(up, &t) != 0;
}

/* Why the last call failed */
static int error(const char *path)
{
    switch (errno) {
    case ENOENT:
    case ENOTDIR:
        return no_parent(path) ? E_PATH_NOT_FOUND : E_NOT_FOUND;
    case EEXIST:
        return E_ALREADY_EXISTS;
    case ENOTEMPTY:
    case EBUSY:
        return E_IN_USE;
    case EACCES:
    case EPERM:
    case EROFS:
    case EISDIR:
        return E_ACCESS_DENIED;
    case ENOSPC:
        return E_DISK_FULL;
    case ENOMEM:
    case EMFILE:
        return E_NO_MEMORY;
    case EINVAL:
    case ENAMETOOLONG:
        return E_BAD_NAME;
    }
    return E_GENERAL;
}

/* --- Writing to the card --- */

static u64 written; /* when the card was made writable; 0: it is not */

static int remount(u32 flags)
{
    return my_syscall5(__NR_mount, "none", CARD, 0, MS_REMOUNT | MS_NOATIME | flags, 0);
}

/* Before a change. Everything that follows until settle() is one. Not 0: it may not. */
static int writable(const char *path)
{
    u32 e = (u32)strlen(card_folder), c = (u32)strlen(c_folder);

    if (card_protected && !strncmp(path, card_folder, e) && (!path[e] || path[e] == '/') && strncmp(path, c_folder, c)) {
        return E_ACCESS_DENIED;
    }
    if (!strncmp(path, CARD "/", sizeof CARD)) {
        if (!remount(0)) { /* else the change fails, and says why */
            written = now() | 1;
        }
    }
    return 0;
}

/* When the program waits, has ended or wrote a while ago */
static void settle(void)
{
    int i;
    if (!written) {
        return;
    }
    for (i = 0; i < FILES; i++) {
        if (opened[i].kind == A_FILE && opened[i].writes) {
            written = now() | 1;
            return;
        }
    }
    /* Not while another program writes: later again, not with each call of the kernel */
    written = remount(MS_RDONLY) ? now() | 1 : 0;
}

/* --- Attributes, times and entries --- */

#define FAT_GET 0x80047210u
#define FAT_SET 0x40047211u

static u32 attributes(int fd, struct stat *t)
{
    u32 a;
    if (my_syscall3(__NR_ioctl, fd, FAT_GET, &a)) {
        a = S_ISDIR(t->st_mode) ? 0 : ARCHIVE; /* not on a card */
    }
    return (a & (READ_ONLY | HIDDEN | SYSTEM | ARCHIVE)) | (S_ISDIR(t->st_mode) ? FOLDER : 0);
}

/* nolibc has no division of 64-bit numbers */
static u32 seconds(u64 t)
{
    u32 r = 0, i;
    if (t < YEAR_1970) {
        return 0;
    }
    t -= YEAR_1970;
    for (i = 32; i--;) {
        if (t >= (u64)1000000 << i) {
            t -= (u64)1000000 << i;
            r |= 1u << i;
        }
    }
    return r;
}

static int set_attributes(int fd, u32 set, u32 clear)
{
    u32 a, new;
    if (my_syscall3(__NR_ioctl, fd, FAT_GET, &a)) {
        return 0;
    }
    new = ((a | set) & ~clear & (READ_ONLY | HIDDEN | SYSTEM | ARCHIVE)) | (a & ~(u32)(READ_ONLY | HIDDEN | SYSTEM | ARCHIVE));
    return new != a &&my_syscall3(__NR_ioctl, fd, FAT_SET, &new) ? E_ACCESS_DENIED : 0;
}

static int set_time(int fd, const char *path, u64 time)
{
    struct
    {
        long long s, ns;
    } t[2];
    if (!time) {
        return 0;
    }
    t[0].s = t[1].s = seconds(time);
    t[0].ns = t[1].ns = 0;
    return my_syscall4(__NR_utimensat_time64, path ? -100 : fd, path, t, 0) ? E_ACCESS_DENIED : 0;
}

/* A TEntry, but for the name: attributes, size, time, types */
static int entry(u32 *e, const char *path, int types)
{
    struct stat t;
    u64 time;
    int fd;

    if (stat(path, &t)) {
        return error(path);
    }
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        return error(path);
    }
    e[0] = attributes(fd, &t);
    e[1] = e[0] & FOLDER ? 0 : (u32)t.st_size;
    time = YEAR_1970 + (u64)t.st_mtime * 1000000;
    memcpy(e + 2, &time, 8);
    memset(e + 4, 0, 12);
    if (types && !(e[0] & FOLDER) && e[1] >= 12) {
        if (!strncmp(path, "/tmp/rom/", 9)) { /* reading the file itself takes memory, and it is empty */
            u32 at = rom_path(path + 9);
            memcpy(e + 4, at ? (void *)at : e + 4, 12);
        } else if (read(fd, e + 4, 12) != 12) {
            e[4] = 0;
        }
        if (e[4] >> 8 != 0x100000) {
            memset(e + 4, 0, 12);
        }
    }
    close(fd);
    return 0;
}

/* The name's capitals as they are on the card */
static void real_name(char *path, u16 *name)
{
    struct dirent e, *found;
    char *last = strrchr(path, '/');
    DIR *d;
    int i;

    *last = 0;
    d = opendir(path);
    *last++ = '/';
    while (d && !readdir_r(d, &e, &found) && found) {
        for (i = 0; last[i] && upper((u8)last[i]) == upper((u8)e.d_name[i]); i++) {
        }
        if (!last[i] && !e.d_name[i]) {
            while (i--) {
                name[i] = (u8)e.d_name[i];
            }
            break;
        }
    }
    if (d) {
        closedir(d);
    }
}

/* Puts an entry after what is in the descriptor. How many bytes, 0 without room. */
static int put_entry(u32 *d, u32 *e, const u16 *name, int length, int more)
{
    int n = 32 + length * 2, at = more ? length_of(d) : 0;
    u8 *to = (u8 *)text_of(d) + at;
    if (at + ((n + 3) & ~3) > (int)d[1]) {
        return 0;
    }
    memcpy(to, e, 28);
    memcpy(to + 28, &length, 4);
    memcpy(to + 32, name, (u32)length * 2);
    set_length(d, at + ((n + 3) & ~3));
    return n;
}

/* --- Files --- */

static struct open *sub(struct object *session, u32 number, int kind)
{
    struct open *o = &opened[(number - 1) % FILES];
    return number - 1 < FILES && o->kind == kind && o->session == session ? o : 0;
}

static struct open *is_open(const char *path)
{
    struct stat t;
    int i;
    if (stat(path, &t)) {
        return 0;
    }
    for (i = 0; i < FILES; i++) {
        if (opened[i].kind == A_FILE && opened[i].ino == t.st_ino && opened[i].dev == t.st_dev) {
            return &opened[i];
        }
    }
    return 0;
}

static struct open *free_one(void)
{
    int i;
    for (i = 0; i < FILES; i++) {
        if (!opened[i].kind) {
            memset(&opened[i], 0, sizeof opened[i]);
            return &opened[i];
        }
    }
    return 0;
}

/* For CreateSubSession: its number goes back through the fourth argument */
static int subsession(struct open *o, int kind, struct object *session, u32 *to)
{
    u32 number = (u32)(o - opened) + 1;
    o->kind = kind;
    o->session = session;
    memcpy(text_of(to), &number, 4);
    set_length(to, 4);
    return 0;
}

static void close_open(struct open *o)
{
    if (o->kind == A_FILE) {
        close(o->fd);
    } else if (o->kind == A_FOLDER) {
        closedir(o->folder);
    }
    o->kind = 0;
}

enum
{
    OPEN = 0x1b,
    CREATE = 0x1c,
    REPLACE = 0x1d
};

static int open_file(struct object *session, int how, struct parse *p, const char *path, u32 mode, u32 *to)
{
    int share = (int)(mode & 0xff), writes = how != OPEN || (mode & 0x200), exists;
    struct open *o = free_one(), *other;
    struct stat t;

    if (share > 2 || (share == 1 && writes)) {
        return E_ARGUMENT;
    }
    if (!o) {
        return E_NO_MEMORY;
    }
    if (writes && writable(path)) {
        return E_ACCESS_DENIED;
    }
    exists = !stat(path, &t);
    if (exists && how == CREATE) {
        return E_ALREADY_EXISTS;
    }
    if (exists && S_ISDIR(t.st_mode)) {
        return E_ACCESS_DENIED;
    }
    other = exists ? is_open(path) : 0;
    if (other && (how != OPEN || !share || other->share != share)) {
        return E_IN_USE;
    }
    if (exists && writes) { /* root may write to read-only files, Symbian's programs may not */
        u32 e[7];
        if (!entry(e, path, 0) && e[0] & READ_ONLY) {
            return E_ACCESS_DENIED;
        }
    }
    o->fd = open(path, (writes ? O_RDWR : O_RDONLY) | (how == OPEN ? 0 : O_CREAT) | (how == REPLACE ? O_TRUNC : 0), 0644);
    if (o->fd < 0) {
        return error(path);
    }
    if (stat(path, &t)) {
        close(o->fd);
        return error(path);
    }
    o->dev = t.st_dev;
    o->ino = t.st_ino;
    o->writes = writes;
    o->share = share;
    o->rom = in_rom(p->name, p->length);
    memcpy(o->name, p->name, sizeof o->name);
    o->length = p->length;
    return subsession(o, A_FILE, session, to);
}

static int size_of(struct open *o)
{
    int n = (int)lseek(o->fd, 0, SEEK_END);
    return n < 0 ? 0 : n;
}

static long read_at(int fd, void *to, u32 n, int position)
{
    return __sysret(my_syscall6(__NR_pread64, fd, to, n, 0, position, 0));
}

/* From or to a descriptor, at a position; from the ROM if the file is there. Bytes,
 * or an error. */
static int transfer(int fd, u32 rom, int write_it, u8 *at, int n, int position)
{
    int got = 0, k;
    let_touch(); /* Linux itself may not write there either */
    if (rom) {
        k = (int)lseek(fd, 0, SEEK_END) - position;
        n = n < k ? n : k < 0 ? 0
                              : k;
        memcpy(at, (void *)(rom + (u32)position), (u32)n);
        return n;
    }
    if (write_it && lseek(fd, position, SEEK_SET) < 0) {
        return E_GENERAL;
    }
    while (got < n && (k = (int)(write_it ? put(fd, at + got, (u32)(n - got)) : read_at(fd, at + got, (u32)(n - got), position + got))) != 0) {
        if (k < 0) {
            return errno == ENOSPC ? E_DISK_FULL : E_GENERAL;
        }
        got += k;
    }
    return got;
}

static int read_or_write(struct open *o, int write_it, u32 *a)
{
    u32 *d = (u32 *)a[0];
    int n = (int)a[1], at = a[2] == HERE ? o->position : (int)a[2], room = write_it ? length_of(d) : (int)d[1];

    if (write_it && !o->writes) {
        return E_ACCESS_DENIED;
    }
    if (n < 0) {
        return E_ARGUMENT;
    }
    if (n > room) {
        n = room;
    }
    if (write_it || at < 0) {
        int size = size_of(o);
        at = at > size ? size : at;
    }
    n = transfer(o->fd, o->rom, write_it, text_of(d), n, at);
    if (!write_it) {
        set_length(d, n < 0 ? 0 : n);
    }
    if (n < 0) {
        return n;
    }
    o->position = n || write_it || !at ? at + n : at > size_of(o) ? size_of(o)
                                                                  : at;
    return 0;
}

static int seek(struct open *o, u32 *a)
{
    int offset = (int)a[0], size = size_of(o), at;
    if (!a[1]) { /* the address in the ROM */
        u32 rom = o->rom + a[0];
        if (o->rom) {
            memcpy(text_of((u32 *)a[2]), &rom, 4);
            return 0;
        }
    }
    if (a[1] < 1 || a[1] > 3) {
        return E_NOT_SUPPORTED;
    }
    if (a[1] == 1 && offset < 0) {
        return E_ARGUMENT;
    }
    at = a[1] == 1 ? 0 : a[1] == 2 ? o->position
                                   : size;
    at = offset > size - at ? size : at + offset < 0 ? 0
                                                     : at + offset;
    o->position = at;
    if (a[1] != 1) { /* there it stays what the program asked for */
        memcpy(text_of((u32 *)a[2]), &at, 4);
    }
    return 0;
}

static void answer(u32 *d, const void *value, int n)
{
    memcpy(text_of(d), value, (u32)n);
    set_length(d, n);
}

/* --- Folders --- */

static int match(const u16 *w, int n, const u16 *s, int length, int fold)
{
    for (; n; w++, n--) {
        if (*w == '*') {
            for (; length >= 0; s++, length--) {
                if (match(w + 1, n - 1, s, length, fold)) {
                    return 1;
                }
            }
            return 0;
        }
        if (!length || (*w != '?' && *w != *s && (!fold || upper(*w) != upper(*s)))) {
            return 0;
        }
        s++;
        length--;
    }
    return !length;
}

/* "*.*" is all, also what has no dot */
static int all(const u16 *w, int n) { return n == 3 && w[0] == '*' && w[1] == '.' && w[2] == '*'; }

static int open_folder(struct session *s, u32 *a)
{
    struct open *o = free_one();
    struct parse p;
    char path[PATH_SIZE];
    int folder, r = parse(&p, s, (u32 *)a[0], 0, 0);

    if (r) {
        return r;
    }
    if (!o) {
        return E_NO_MEMORY;
    }
    folder = p.part[BASE].position;
    r = linux_path(path, p.name, folder);
    if (r) {
        return r;
    }
    o->folder = opendir(path);
    if (!o->folder) {
        return E_PATH_NOT_FOUND;
    }
    memcpy(o->name, p.name, sizeof o->name);
    o->length = p.length;
    if (folder == p.length && folder < MAX_NAME) {
        o->name[o->length++] = '*';
    }
    o->position = folder;
    o->mask = a[1];
    memcpy(o->types, text_of((u32 *)a[2]), 12);
    return subsession(o, A_FOLDER, s->object, (u32 *)a[3]);
}

/* The next entry that is wanted */
static int next_entry(struct open *o, u32 *e, u16 *name, int *length)
{
    char path[PATH_SIZE];
    struct dirent *found;
    int n, i, r = linux_path(path, o->name, o->position);

    if (r) {
        return r;
    }
    n = (int)strlen(path);
    if (path[n - 1] != '/') {
        path[n++] = '/';
    }
    for (;;) {
        if (!o->kept && (readdir_r(o->folder, &o->entry, &found) || !found)) {
            return E_EOF;
        }
        o->kept = 0;
        for (i = 0; o->entry.d_name[i] && i < MAX_NAME; i++) {
            name[i] = (u8)o->entry.d_name[i];
        }
        *length = i;
        if ((i == 1 && name[0] == '.') || (i == 2 && name[0] == '.' && name[1] == '.') ||
            !(match(o->name + o->position, o->length - o->position, name, i, 1) || all(o->name + o->position, o->length - o->position)) || n + i >= PATH_SIZE) {
            continue;
        }
        strlcpy(path + n, o->entry.d_name, sizeof path - (u32)n);
        if (entry(e, path, (o->mask & WITH_TYPES) != 0)) {
            continue;
        }
        if ((o->mask & WITH_TYPES) && !(e[0] & FOLDER) && e[1] >= 12 && upper(o->name[0]) == 'Z') {
            /* A file of the ROM is empty for Linux until it is opened */
            u32 folder = in_rom(o->name, o->position), rom = folder ? rom_file(folder, name, *length) : 0;
            if (rom && *(u32 *)rom >> 8 == 0x100000) {
                memcpy(e + 4, (void *)rom, 12);
            }
        }
        i = (int)(e[0] & (HIDDEN | SYSTEM | FOLDER));
        if (o->mask & MATCH_ONLY ? !(e[0] & o->mask) : i & ~(int)o->mask) {
            continue;
        }
        for (i = 0; i < 3 && (!o->types[i] || o->types[i] == e[4 + i]); i++) {
        }
        if (i == 3) {
            return 0;
        }
    }
}

static int read_folder(struct open *o, u32 *d, int many)
{
    u16 name[MAX_NAME];
    u32 e[7];
    int n, r;

    set_length(d, 0);
    while ((r = next_entry(o, e, name, &n)) == 0) {
        if (!put_entry(d, e, name, n, many)) {
            o->kept = 1;
            return 0;
        }
        if (!many) {
            return 0;
        }
    }
    return r;
}

/* --- Whole files --- */

static int make_folder(struct session *s, u32 *name, int all)
{
    struct parse p;
    char path[PATH_SIZE], *c;
    int r = parse(&p, s, name, 0, 0);

    if (!r) {
        r = linux_path(path, p.name, p.part[BASE].position);
    }
    if (r) {
        return r;
    }
    if (upper(p.name[0]) == 'Z') {
        return E_ACCESS_DENIED;
    }
    if (writable(path)) {
        return E_ACCESS_DENIED;
    }
    for (c = path + strlen(drive_of(p.name[0])->folder) + 1; all && (c = strchr(c, '/')) != 0; c++) {
        *c = 0;
        mkdir(path, 0755);
        *c = '/';
    }
    return mkdir(path, 0755) ? error(path) : 0;
}

static int remove_folder(struct session *s, u32 *name)
{
    struct parse p;
    char path[PATH_SIZE];
    int r = parse(&p, s, name, 0, 0);

    if (!r) {
        r = linux_path(path, p.name, p.part[BASE].position);
    }
    if (r) {
        return r;
    }
    if (p.wild & 8) {
        return E_IN_USE; /* the root */
    }
    if (!access(path, F_OK) && writable(path)) {
        return E_ACCESS_DENIED;
    }
    return rmdir(path) ? error(path) : 0;
}

/* Is it there, and may it be changed? */
static int changeable(const char *path, int folders)
{
    u32 e[7];
    int r = entry(e, path, 0);
    if (r) {
        return r;
    }
    if (e[0] & FOLDER) {
        return folders ? 0 : E_ACCESS_DENIED;
    }
    if (is_open(path)) {
        return E_IN_USE;
    }
    return e[0] & READ_ONLY && !folders ? E_ACCESS_DENIED : 0; /* a new name it may get */
}

static int delete_file(struct session *s, u32 *name)
{
    struct parse p;
    char path[PATH_SIZE];
    int r = file_path(path, &p, s, name);

    if (!r) {
        r = changeable(path, 0);
    }
    if (r) {
        return r;
    }
    if (writable(path)) {
        return E_ACCESS_DENIED;
    }
    return unlink(path) ? error(path) : 0;
}

static int rename_path(const char *from, const char *to, int replace)
{
    struct stat a, b;
    char other[PATH_SIZE];
    int n = (int)strlen(from);

    if (!strncmp(from, to, (u32)n) && to[n] == '/') {
        return E_IN_USE; /* into itself */
    }
    if (no_parent(to)) {
        return E_PATH_NOT_FOUND;
    }
    if (writable(to) || writable(from)) {
        return E_ACCESS_DENIED;
    }
    if (!stat(from, &a) && !stat(to, &b)) {
        if (a.st_ino == b.st_ino && a.st_dev == b.st_dev) {
            /* Only capitals change, which Linux would not do on a card */
            if (n + 5 >= PATH_SIZE) {
                return E_BAD_NAME;
            }
            strlcpy(other, from, sizeof other);
            strcpy(other + n, ".~0");
            while (!stat(other, &b) && other[n + 2] < '9') { /* a file of the program's */
                other[n + 2]++;
            }
            if (!stat(other, &b) || my_syscall2(__NR_rename, from, other)) {
                return E_GENERAL;
            }
            if (my_syscall2(__NR_rename, other, to)) {
                my_syscall2(__NR_rename, other, from);
                return E_GENERAL;
            }
            return 0;
        }
        if (!replace) {
            return E_ALREADY_EXISTS;
        }
    }
    n = my_syscall2(__NR_rename, from, to);
    if (n) {
        errno = -n;
        return errno == EXDEV ? E_NOT_SUPPORTED : error(from);
    }
    return 0;
}

static int rename_file(struct session *s, u32 *name, u32 *to, int replace)
{
    struct parse p, q;
    char from[PATH_SIZE], path[PATH_SIZE];
    int r = parse(&p, s, name, 0, 0);

    if (!r) {
        r = linux_path(from, p.name, p.length);
    }
    if (!r) {
        r = parse(&q, s, to, 0, 0);
    }
    if (!r) {
        r = linux_path(path, q.name, q.length);
    }
    if (!r) {
        r = changeable(from, !replace);
    }
    if (!r && replace) {
        r = changeable(path, 0);
        r = r == E_NOT_FOUND ? 0 : r;
    }
    return r ? r : rename_path(from, path, replace);
}

static int rename_open(struct session *s, struct open *o, u32 *name)
{
    struct parse p;
    char from[PATH_SIZE], path[PATH_SIZE];
    int r;

    if (o->share || !o->writes) {
        return E_ACCESS_DENIED;
    }
    r = parse(&p, s, name, o->name, o->length);
    if (!r) {
        r = linux_path(path, p.name, p.length);
    }
    if (!r) {
        r = linux_path(from, o->name, o->length);
    }
    if (!r) {
        r = rename_path(from, path, 0);
    }
    if (!r) {
        memcpy(o->name, p.name, sizeof o->name);
        o->length = p.length;
    }
    return r;
}

static int temporary(struct session *s, u32 *a)
{
    static u32 number;
    struct parse p;
    char path[PATH_SIZE], local[16];
    int i, r;

    for (;;) {
        r = parse(&p, s, (u32 *)a[0], 0, 0);
        if (r) {
            return r;
        }
        p.length = p.part[BASE].position;
        snprintf(local, sizeof local, "%08x.TMP", (u32)now() + ++number);
        for (i = 0; local[i] && p.length < MAX_NAME; i++) {
            p.name[p.length++] = (u8)local[i];
        }
        for (i = 0; i < p.length; i++) {
            p.name[i] = (u16)upper(p.name[i]);
        }
        r = linux_path(path, p.name, p.length);
        if (!r) {
            r = open_file(s->object, CREATE, &p, path, a[1], (u32 *)a[3]);
        }
        if (r != E_ALREADY_EXISTS) {
            break;
        }
    }
    if (!r) {
        write16((u32 *)a[2], p.name, p.length);
    }
    return r;
}

/* --- Drives --- */

/* RFs::SetDefaultPath: where every new session begins, also when the one that set it has ended */
static u16 first_path[MAX_NAME] = { 'C', ':', '\\' };
static int first_length = 3;

static const struct drive *drive_number(struct session *s, u32 n) { return drive_of(n == 0x7fffffff ? s->path[0] : 'A' + n); }

static int volume(struct session *s, u32 *d, u32 number)
{
    const struct drive *v = drive_number(s, number);
    struct /* statfs64 */
    {
        u32 type, block;
        u64 blocks, free, available, files, files_free;
        u32 id[2], name, fragment, flags, spare[4];
    } __attribute__((packed, aligned(4))) f;
    u32 i[9] = { 0 };
    u64 size, room;

    if (!v) {
        return E_NOT_READY;
    }
    i[0] = v->type;
    i[2] = v->attributes;
    i[3] = media_of(v);
    if (v->folder && !my_syscall3(__NR_statfs64, v->letter == 'D' ? "/tmp" : CARD, sizeof f, &f)) {
        size = f.blocks * f.block;
        room = f.available * f.block;
        /* Some games take only the lower half, with its sign. The cards of the time had less than 2 GB */
        size = size > 0x7fff8000u ? 0x7fff8000u : size;
        room = room > 0x7fff0000u ? 0x7fff0000u : room;
        memcpy(i + 5, &size, 8);
        memcpy(i + 7, &room, 8);
    }
    memset(text_of(d), 0, 40);
    memcpy(text_of(d), i, sizeof i);
    set_length(d, (int)d[1]);
    return 0;
}

/* --- The requests --- */

static struct session *session_of(struct object *o)
{
    u32 i;
    for (i = 0; i < sizeof sessions / sizeof sessions[0] && sessions[i].object != o; i++) {
    }
    return i < sizeof sessions / sizeof sessions[0] ? &sessions[i] : 0;
}

/* The active profile's settings, as a new phone has them: a phone's own programs
 * copy them to C: when it starts for the first time. Games ask SharedDataServer
 * whether the phone may vibrate, and some end if nobody has said so. */
static void first_profile(void)
{
    static int looked;
    static const char text[] = "RingType=0\r\nRingVol=7\r\nVibrAlert=1\r\nKeyVolume=2\r\nWarnTone=1\r\nMsgAlert=1\r\n";
    u16 wide[sizeof text];
    char path[PATH_SIZE];
    struct stat t;
    int i, fd;

    if (looked++ || !with_interface || snprintf(path, sizeof path, "%s/System/Shareddata/100058fa.ini", c_folder) >= (int)sizeof path ||
        (!stat(path, &t) && t.st_size) || writable(path)) { /* the server leaves an empty one if there was none */
        return;
    }
    for (i = (int)strlen(c_folder) + 1; path[i]; i++) {
        if (path[i] == '/') {
            path[i] = 0;
            mkdir(path, 0755);
            path[i] = '/';
        }
    }
    wide[0] = 0xfeff;
    for (i = 0; text[i]; i++) {
        wide[i + 1] = (u8)text[i];
    }
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        put(fd, wide, (u32)(i + 1) * 2);
        close(fd);
    }
}

static int new_session(struct object *o)
{
    struct session *s = session_of(0);
    struct stat t;
    if (!s) {
        return E_NO_MEMORY;
    }
    mkdir("/tmp", 0755);
    mkdir(drives[1].folder, 0755);
    if (stat(drives[0].folder, &t)) {
        writable(drives[0].folder);
        *strrchr(c_folder, '/') = 0;
        mkdir(c_folder, 0755);
        c_folder[strlen(c_folder)] = '/';
        mkdir(drives[0].folder, 0755);
    }
    first_profile();
    s->object = o;
    memcpy(s->path, first_path, sizeof s->path);
    s->length = first_length;
    return 0;
}

static void end_session(struct object *o)
{
    struct session *s = session_of(o);
    int i;
    for (i = 0; i < FILES; i++) {
        if (opened[i].kind && opened[i].session == o) {
            close_open(&opened[i]);
        }
    }
    for (i = 0; i < WATCHES; i++) {
        if (watches[i].session == o) {
            watches[i].session = 0;
        }
    }
    if (s) {
        s->object = 0;
    }
}

/* With a file of its own */
static int file_request(struct session *s, struct open *o, u32 number, u32 *a)
{
    struct stat t;
    u64 time;
    u32 v;
    char path[PATH_SIZE];
    int r;

    r = linux_path(path, o->name, o->length);
    if (r) {
        return r;
    }
    if (!o->writes && (number == 0x26 || number == 0x28 || number == 0x2a || number == 0x2b)) {
        return E_ACCESS_DENIED;
    }
    switch (number) {
    case 0x1f:
    case 0x20:
        return read_or_write(o, number == 0x20, a);
    case 0x21: /* parts are locked against other programs, of which there are none */
    case 0x22:
        return 0;
    case 0x23:
        return seek(o, a);
    case 0x24:
        return o->writes && my_syscall1(__NR_fsync, o->fd) ? E_GENERAL : 0;
    case 0x25:
        r = size_of(o);
        answer((u32 *)a[0], &r, 4);
        return 0;
    case 0x26:
        if ((r = my_syscall2(__NR_ftruncate, o->fd, a[0])) != 0) {
            return r == -ENOSPC ? E_DISK_FULL : E_GENERAL;
        }
        if (o->position > (int)a[0]) {
            o->position = (int)a[0];
        }
        return 0;
    case 0x27:
    case 0x29:
        if (stat(path, &t)) {
            return error(path);
        }
        if (number == 0x27) {
            v = attributes(o->fd, &t);
            answer((u32 *)a[0], &v, 4);
        } else {
            time = YEAR_1970 + (u64)t.st_mtime * 1000000;
            answer((u32 *)a[0], &time, 8);
        }
        return 0;
    case 0x28:
        return set_attributes(o->fd, a[0], a[1]);
    case 0x2a:
    case 0x2b:
        memcpy(&time, text_of((u32 *)a[0]), 8);
        r = set_time(o->fd, 0, time);
        return r || number == 0x2a ? r : set_attributes(o->fd, a[1], a[2]);
    case 0x2c:
        o->share = (int)(a[0] & 0xff);
        return 0;
    case 0x2d:
        return rename_open(s, o, (u32 *)a[0]);
    case 0x50:
    { /* which drive it is on, and what the drive is */
        const struct drive *d = drive_of(o->name[0]);
        u32 at = d ? (u32)d->letter - 'A' : 0, info[4] = { 0 };
        if (d) {
            info[0] = d->type;
            info[2] = d->attributes;
            info[3] = media_of(d);
        }
        answer((u32 *)a[0], &at, 4);
        answer((u32 *)a[1], info, 16);
        return 0;
    }
    }
    return E_NOT_SUPPORTED;
}

static int file_server(struct object *object, u32 number, u32 *a)
{
    struct session *s = session_of(object);
    const struct drive *d;
    struct parse p;
    struct open *o;
    char path[PATH_SIZE];
    u32 v[7], i;
    u64 time;
    int r, fd;
    u8 list[26];

    if (number == 0xffffffffu) {
        return 0; /* the connection itself */
    }
    if (!s) {
        return E_BAD_HANDLE;
    }
    if ((number >= 0x1f && number <= 0x2d) || number == 0x50) {
        o = sub(object, a[3], A_FILE);
        return o ? file_request(s, o, number, a) : E_BAD_HANDLE;
    }
    switch (number) {
    case 0x03: /* to be told of changes: that never happens here */
    case 0x45:
    case 0x4e: /* or when the card is nearly full */
        for (i = 0; i < WATCHES && watches[i].session; i++) {
        }
        if (i == WATCHES) {
            return E_NO_MEMORY;
        }
        watches[i].session = object;
        watches[i].thread = current;
        watches[i].status = (u32 *)a[number == 0x03 ? 1 : 2];
        return 0;
    case 0x04:
    case 0x46:
    case 0x4f:
        for (i = 0; i < WATCHES; i++) {
            if (watches[i].session == object && (number == 0x04 || watches[i].status == (u32 *)a[0])) {
                watches[i].session = 0;
                done(watches[i].thread, watches[i].status, (u32)E_CANCEL);
            }
        }
        return 0;
    case 0x05:
        for (i = 0; i < 26; i++) {
            d = drive_of('A' + i);
            list[i] = d ? d->attributes : 0;
        }
        answer((u32 *)a[0], list, 26);
        return 0;
    case 0x06:
        d = drive_number(s, a[1]);
        v[0] = d ? d->type : 0;
        v[1] = 0;
        v[2] = d ? d->attributes : 0;
        v[3] = d ? media_of(d) : 0;
        answer((u32 *)a[0], v, 16);
        return 0;
    case 0x07:
        return volume(s, (u32 *)a[0], a[1]);
    case 0x09: /* no drive stands for a folder, but for programs C: is a real one */
        set_length((u32 *)a[0], 0);
        return 0;
    case 0x0c:
        write16((u32 *)a[0], first_path, first_length);
        return 0;
    case 0x0e:
        write16((u32 *)a[0], s->path, s->length);
        return 0;
    case 0x0d:
    case 0x0f:
        r = parse(&p, s, (u32 *)a[0], 0, 0);
        if (!r && (!valid(p.name, p.length) || p.part[BASE].length + p.part[EXTENSION].length)) {
            r = E_BAD_NAME;
        }
        if (!r) {
            memcpy(s->path, p.name, sizeof s->path);
            s->length = p.length;
            if (number == 0x0d) {
                memcpy(first_path, p.name, sizeof first_path);
                first_length = p.length;
            }
        }
        return r;
    case 0x10:
        return make_folder(s, (u32 *)a[0], a[1] != 0);
    case 0x11:
        return remove_folder(s, (u32 *)a[0]);
    case 0x12:
        r = parse(&p, s, (u32 *)a[0], a[1] ? text_of((u32 *)a[1]) : 0, a[1] ? length_of((u32 *)a[1]) : 0);
        if (!r) { /* a TParse: what is here, the table of its methods, the name */
            u32 *to = text_of((u32 *)a[2]);
            memcpy(to, &p, 20);
            to[6] = (to[6] & 0xf0000000u) | (u32)p.length;
            memcpy(to + 8, p.name, (u32)p.length * 2);
        }
        return r;
    case 0x13:
        return delete_file(s, (u32 *)a[0]);
    case 0x14:
    case 0x15:
        return rename_file(s, (u32 *)a[0], (u32 *)a[1], number == 0x15);
    case 0x16:
    case 0x17:
        r = parse(&p, s, (u32 *)a[0], 0, 0);
        if (!r && p.length <= 3) {
            r = E_BAD_NAME;
        }
        if (!r) {
            r = linux_path(path, p.name, p.length);
        }
        if (!r) {
            r = entry(v, path, 1);
        }
        if (r) {
            return r;
        }
        if (number == 0x16) {
            r = p.length - (p.name[p.length - 1] == '\\');
            for (fd = r; fd > 3 && p.name[fd - 1] != '\\'; fd--) {
            }
            real_name(path, p.name + fd);
            return put_entry((u32 *)a[1], v, p.name + fd, r - fd, 0) ? 0 : E_ARGUMENT;
        }
        if (writable(path)) {
            return E_ACCESS_DENIED;
        }
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            return error(path);
        }
        memcpy(&time, text_of((u32 *)a[1]), 8);
        r = set_time(fd, path, time);
        if (!r) {
            r = set_attributes(fd, a[2], a[3]);
        }
        close(fd);
        return r;
    case 0x1a:
        o = a[3] - 1 < FILES ? &opened[a[3] - 1] : 0;
        if (o && o->kind && o->session == object) {
            close_open(o);
        }
        return 0;
    case OPEN:
    case CREATE:
    case REPLACE:
        r = file_path(path, &p, s, (u32 *)a[0]);
        return r ? r : open_file(object, (int)number, &p, path, a[1], (u32 *)a[3]);
    case 0x1e:
        return temporary(s, a);
    case 0x2e:
        return open_folder(s, a);
    case 0x2f:
    case 0x30:
        o = sub(object, a[3], A_FOLDER);
        return o ? read_folder(o, (u32 *)a[0], number == 0x30) : E_BAD_HANDLE;
    case 0x3b: /* the long name of a file is its name */
        r = file_path(path, &p, s, (u32 *)a[0]);
        if (!r) {
            r = p.part[BASE].position;
            write16((u32 *)a[1], p.name + r, p.length - r);
            r = 0;
        }
        return r;
    case 0x3c:
        r = file_path(path, &p, s, (u32 *)a[0]);
        if (!r) {
            r = entry(v, path, 0);
        }
        if (!r) {
            v[0] = is_open(path) != 0;
            answer((u32 *)a[1], v, 4);
        }
        return r;
    case 0x3e:
        v[0] = 1;
        answer((u32 *)a[0], v, 4);
        return 0;
    case 0x3f:
        return 0;
    case 0x40:
        r = parse(&p, s, (u32 *)a[0], 0, 0);
        v[0] = r ? 0 : in_rom(p.name, p.length);
        answer((u32 *)a[1], v, 4);
        return 0;
    case 0x41:
        return file_path(path, &p, s, (u32 *)a[0]) == E_BAD_NAME ? E_BAD_NAME : 0;
    case 0x44: /* a part of a file: name, position, length, where to */
        r = file_path(path, &p, s, (u32 *)a[0]);
        if (r) {
            return r;
        }
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            return error(path);
        }
        r = transfer(fd, in_rom(p.name, p.length), 0, text_of((u32 *)a[3]), (int)a[2], (int)a[1]);
        close(fd);
        set_length((u32 *)a[3], r < 0 ? 0 : r);
        return r < 0 ? r : 0;
    }
    say("file server: request %x is missing\n", number);
    return E_NOT_SUPPORTED;
}
