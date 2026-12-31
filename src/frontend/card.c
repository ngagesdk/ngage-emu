/* ngage-emu: the memory card for a run. See card.h. */
#include "card.h"

#include "fatimg.h"
#include "log.h"
#include "zipread.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MB (1024u * 1024u)

/* [HYP] Room left on the card for what the phone and the game write. */
#define CARD_SPARE (16u * MB)

/* The largest card, and the most a folder or zip can put on it. */
#define CARD_MAX (2048u * (u64)MB)

/* Folders in folders read from the host: a link that points back up would
   go on without end. */
#define MAX_DEPTH 32

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') {
            x += 32;
        }
        if (y >= 'A' && y <= 'Z') {
            y += 32;
        }
        if (x != y) {
            return 0;
        }
    }
    return *a == *b;
}

static char *copy_str(const char *s, size_t n)
{
    char *d = (char *)malloc(n + 1);
    if (d) {
        memcpy(d, s, n);
        d[n] = 0;
    }
    return d;
}

/* Adds an entry; takes data. Returns 0 if out of memory. */
static int add(NgCard *c, const char *path, size_t len, u8 *data, u32 size, int is_dir)
{
    NgCardFile *f;
    while (len && path[len - 1] == '/') {
        len--;
    }
    while (len && path[0] == '/') {
        path++;
        len--;
    }
    if (!len) {
        free(data);
        return 1;
    }
    if (c->n == c->cap) {
        int cap = c->cap ? 2 * c->cap : 64;
        NgCardFile *nf = (NgCardFile *)realloc(c->files, (size_t)cap * sizeof *nf);
        if (!nf) {
            free(data);
            return 0;
        }
        c->files = nf;
        c->cap = cap;
    }
    f = &c->files[c->n];
    memset(f, 0, sizeof *f);
    if (!(f->path = copy_str(path, len))) {
        free(data);
        return 0;
    }
    f->data = data;
    f->size = size;
    f->is_dir = is_dir;
    c->n++;
    return 1;
}

/* Counts a file's size before it is read or unpacked, so that a folder or
   zip far too large for a card is refused before it fills the memory. */
static int fits(u64 *bytes, u64 size, char *err, int errlen)
{
    if (size > CARD_MAX - *bytes) {
        snprintf(err, (size_t)errlen, "the files do not fit a 2 GB card");
        return 0;
    }
    *bytes += size;
    return 1;
}

/* --- a folder ---------------------------------------------------------- */

typedef struct Scan
{
    NgCard *c;
    size_t root; /* length of the folder's path with its separator */
    u64 bytes;   /* of the files read so far */
    int depth;
    int failed;
    char *err;
    int errlen;
} Scan;

static SDL_EnumerationResult SDLCALL scan_entry(void *ctx, const char *dirname, const char *fname)
{
    Scan *s = (Scan *)ctx;
    char *full = NULL, *rel;
    SDL_PathInfo pi;
    size_t i;
    if (SDL_asprintf(&full, "%s%s", dirname, fname) < 0 || !SDL_GetPathInfo(full, &pi)) {
        snprintf(s->err, (size_t)s->errlen, "cannot read %s%s", dirname, fname);
        s->failed = 1;
        SDL_free(full);
        return SDL_ENUM_FAILURE;
    }
    rel = full + s->root;
    for (i = 0; rel[i]; i++) {
        if (rel[i] == '\\') {
            rel[i] = '/';
        }
    }
    if (pi.type == SDL_PATHTYPE_DIRECTORY) {
        if (s->depth == MAX_DEPTH) {
            snprintf(s->err, (size_t)s->errlen, "%s: too many folders in folders", full);
            s->failed = 1;
        } else if (!add(s->c, rel, strlen(rel), NULL, 0, 1)) {
            snprintf(s->err, (size_t)s->errlen, "out of memory reading %s", full);
            s->failed = 1;
        } else {
            char *sub = NULL;
            s->depth++;
            if (SDL_asprintf(&sub, "%s/", full) < 0 || !SDL_EnumerateDirectory(sub, scan_entry, s)) {
                s->failed = 1;
            }
            s->depth--;
            SDL_free(sub);
        }
    } else if (pi.type == SDL_PATHTYPE_FILE) {
        size_t size = 0;
        void *data;
        u8 *copy = NULL;
        if (!fits(&s->bytes, pi.size, s->err, s->errlen)) {
            s->failed = 1;
            SDL_free(full);
            return SDL_ENUM_FAILURE;
        }
        data = SDL_LoadFile(full, &size);
        if (!data || size > 0x7FFFFFFFu || (size && !(copy = (u8 *)malloc(size)))) {
            snprintf(s->err, (size_t)s->errlen, "cannot read %s", full);
            s->failed = 1;
        } else {
            if (size) {
                memcpy(copy, data, size);
            }
            if (!add(s->c, rel, strlen(rel), copy, (u32)size, 0)) {
                snprintf(s->err, (size_t)s->errlen, "out of memory reading %s", full);
                s->failed = 1;
            }
        }
        SDL_free(data);
    }
    SDL_free(full);
    return s->failed ? SDL_ENUM_FAILURE : SDL_ENUM_CONTINUE;
}

static int load_dir(NgCard *c, const char *path, char *err, int errlen)
{
    Scan s;
    char *root = NULL;
    size_t n = strlen(path);
    int ok;
    while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) {
        n--;
    }
    if (SDL_asprintf(&root, "%.*s/", (int)n, path) < 0) {
        snprintf(err, (size_t)errlen, "out of memory reading %s", path);
        return 0;
    }
    memset(&s, 0, sizeof s);
    s.c = c;
    s.root = strlen(root);
    s.err = err;
    s.errlen = errlen;
    snprintf(err, (size_t)errlen, "cannot read the folder %s", path);
    ok = SDL_EnumerateDirectory(root, scan_entry, &s) && !s.failed;
    SDL_free(root);
    return ok;
}

/* --- a zip file -------------------------------------------------------- */

/* The one folder every entry is in, if it is not the card's System folder
   (a zip of a game's folder rather than of the card). Its length with the
   slash, or 0. */
static size_t common_top(const NgZip *z)
{
    NgZipEntry e;
    u32 pos = 0;
    size_t top = 0;
    char first[1024];
    while (ng_zip_next(z, &pos, &e)) {
        const char *slash = strchr(e.name, '/');
        size_t len;
        if (!slash) {
            return 0; /* a file at the root */
        }
        len = (size_t)(slash - e.name) + 1u;
        if (!top) {
            top = len;
            memcpy(first, e.name, len);
        } else if (len != top || memcmp(first, e.name, len)) {
            return 0;
        }
    }
    if (top) {
        first[top - 1] = 0;
        if (ieq(first, "system")) {
            return 0;
        }
    }
    return top;
}

static int load_zip(NgCard *c, const char *path, char *err, int errlen)
{
    size_t size = 0, top;
    u8 *data = (u8 *)SDL_LoadFile(path, &size);
    NgZip z;
    NgZipEntry e;
    u32 pos = 0;
    u64 bytes = 0;
    int ok = 1;
    if (!data) {
        snprintf(err, (size_t)errlen, "cannot read %s", path);
        return 0;
    }
    if (!ng_zip_open(&z, data, size)) {
        snprintf(err, (size_t)errlen, "%s is not a zip file this emulator reads", path);
        SDL_free(data);
        return 0;
    }
    top = common_top(&z);
    while (ok && ng_zip_next(&z, &pos, &e)) {
        size_t n = strlen(e.name);
        const char *name = e.name + top;
        if (n <= top || !strncmp(e.name, "__MACOSX/", 9)) {
            continue;
        }
        if (e.name[n - 1] == '/') {
            if (!(ok = add(c, name, n - top, NULL, 0, 1))) {
                snprintf(err, (size_t)errlen, "out of memory unpacking %s", path);
            }
        } else if (!fits(&bytes, e.usize, err, errlen)) {
            ok = 0;
        } else {
            u8 *out = (u8 *)malloc(e.usize ? e.usize : 1u);
            if (!out || !ng_zip_extract(&z, &e, out)) {
                snprintf(err, (size_t)errlen, "%s: cannot unpack %s", path, e.name);
                free(out);
                ok = 0;
            } else if (!(ok = add(c, name, n - top, out, e.usize, 0))) {
                snprintf(err, (size_t)errlen, "out of memory unpacking %s", path);
            }
        }
    }
    if (ok && pos == NG_ZIP_DAMAGED) {
        snprintf(err, (size_t)errlen, "%s: its directory is damaged", path);
        ok = 0;
    }
    SDL_free(data);
    return ok;
}

/* An image's files and folders, by name only (for the log). */
static int list_entry(void *ctx, const NgFatEntry *e)
{
    return add((NgCard *)ctx, e->path, strlen(e->path), NULL, 0u, e->is_dir);
}

static int load_image(NgCard *c, const char *path, char *err, int errlen)
{
    NgFat fat;
    if (!ng_aaru_load(path, &c->real, err, errlen)) {
        return 0;
    }
    c->image = c->real.image;
    c->blocks = c->real.blocks;
    c->real.image = NULL;
    if (ng_fat_open(&fat, c->image, c->blocks)) {
        if (!ng_fat_walk(&fat, list_entry, c)) {
            ng_log(NG_LOG_WARN, "memory card %s: its directories are damaged, not all files were seen", path);
        }
    } else {
        ng_log(NG_LOG_INFO, "memory card %s: no FAT16 volume the emulator reads (the phone may)", path);
    }
    return 1;
}

int ng_card_load(NgCard *c, const char *path, char *err, int errlen)
{
    SDL_PathInfo pi;
    memset(c, 0, sizeof *c);
    if (!path) {
        c->source = copy_str("empty temporary card", strlen("empty temporary card"));
        if (!c->source) {
            snprintf(err, (size_t)errlen, "out of memory creating an empty card");
            return 0;
        }
        return 1;
    }
    if (!SDL_GetPathInfo(path, &pi)) {
        snprintf(err, (size_t)errlen, "%s does not exist", path);
        return 0;
    }
    if (!(c->source = copy_str(path, strlen(path)))) {
        snprintf(err, (size_t)errlen, "out of memory reading %s", path);
        return 0;
    }
    if (pi.type == SDL_PATHTYPE_DIRECTORY) {
        return load_dir(c, path, err, errlen);
    }
    if (ng_aaru_is_image(path)) {
        c->is_image = 1;
        return load_image(c, path, err, errlen);
    }
    c->is_zip = 1;
    return load_zip(c, path, err, errlen);
}

/* --- the card ---------------------------------------------------------- */

static int stage_file(NgCard *c, const char *host, const char *path, char *err, int errlen)
{
    size_t size = 0;
    void *data = SDL_LoadFile(host, &size);
    u8 *copy;
    if (!data || size > 0x7FFFFFFFu) {
        snprintf(err, (size_t)errlen, "cannot read %s", host);
        SDL_free(data);
        return 0;
    }
    copy = (u8 *)malloc(size ? size : 1u);
    if (!copy) {
        snprintf(err, (size_t)errlen, "out of memory staging %s", host);
        SDL_free(data);
        return 0;
    }
    memcpy(copy, data, size);
    SDL_free(data);
    if (!add(c, path, strlen(path), copy, (u32)size, 0)) {
        snprintf(err, (size_t)errlen, "out of memory staging %s", path);
        return 0;
    }
    return 1;
}

typedef struct AppCompanions
{
    NgCard *card;
    const char *stem;
    const char *directory;
    char *err;
    int errlen;
    int failed;
} AppCompanions;

static SDL_EnumerationResult SDLCALL stage_companion(void *ctx, const char *dirname, const char *name)
{
    AppCompanions *s = (AppCompanions *)ctx;
    const char *ext = strrchr(name, '.');
    size_t stemlen = strlen(s->stem), headlen;
    char head[256], dest[512];
    char *host = NULL;
    SDL_PathInfo info;
    int i, n;
    if (!ext || (!ieq(ext, ".rsc") && !ieq(ext, ".aif") && !ieq(ext, ".mbm"))) {
        return SDL_ENUM_CONTINUE;
    }
    headlen = (size_t)(ext - name);
    if (headlen >= sizeof head) {
        return SDL_ENUM_CONTINUE;
    }
    memcpy(head, name, headlen);
    head[headlen] = 0;
    if (!ieq(head, s->stem)) {
        if (headlen != stemlen + 8 || !ieq(head + stemlen, "_caption")) {
            return SDL_ENUM_CONTINUE;
        }
        head[stemlen] = 0;
        if (!ieq(head, s->stem)) {
            return SDL_ENUM_CONTINUE;
        }
    }
    n = snprintf(dest, sizeof dest, "%s%s", s->directory, name);
    if (n < 0 || (size_t)n >= sizeof dest || SDL_asprintf(&host, "%s%s", dirname, name) < 0) {
        snprintf(s->err, (size_t)s->errlen, "cannot stage application resource %s", name);
        s->failed = 1;
        return SDL_ENUM_FAILURE;
    }
    for (i = 0; i < s->card->n; i++) {
        if (ieq(dest, s->card->files[i].path)) {
            if (s->card->files[i].is_dir) {
                snprintf(s->err, (size_t)s->errlen, "--app: card contains a directory at %s", dest);
                s->failed = 1;
            }
            SDL_free(host);
            return s->failed ? SDL_ENUM_FAILURE : SDL_ENUM_CONTINUE;
        }
    }
    if (!SDL_GetPathInfo(host, &info)) {
        snprintf(s->err, (size_t)s->errlen, "cannot read %s", host);
        s->failed = 1;
    } else if (info.type == SDL_PATHTYPE_FILE && !stage_file(s->card, host, dest, s->err, s->errlen)) {
        s->failed = 1;
    }
    SDL_free(host);
    return s->failed ? SDL_ENUM_FAILURE : SDL_ENUM_CONTINUE;
}

int ng_card_stage_app(NgCard *c, const char *app, const char *recognizer, char *err, int errlen)
{
    const char *name = app, *p, *ext;
    char path[256], request[sizeof path + 3];
    const char *paths[3];
    u8 *data;
    int i, j, n;
    if (c->is_image) {
        snprintf(err, (size_t)errlen, "--app cannot modify a real card image");
        return 0;
    }
    for (p = app; *p; p++) {
        if (*p == '/' || *p == '\\') {
            name = p + 1;
        }
    }
    ext = strrchr(name, '.');
    if (!ext || ext == name || (!ieq(ext, ".exe") && !ieq(ext, ".app"))) {
        snprintf(err, (size_t)errlen, "--app requires an .exe or .app file");
        return 0;
    }
    for (p = name; *p; p++) {
        if ((unsigned char)*p < 32 || (unsigned char)*p > 126 || strchr("<>:\"|?*", *p)) {
            snprintf(err, (size_t)errlen, "--app requires an ASCII filename valid on the card");
            return 0;
        }
    }
    if (ieq(ext, ".app")) {
        n = snprintf(path, sizeof path, "system/apps/%.*s/%s", (int)(ext - name), name, name);
    } else {
        n = snprintf(path, sizeof path, "system/programs/%s", name);
    }
    if (n < 0 || (size_t)n + 4u >= sizeof path) {
        snprintf(err, (size_t)errlen, "--app filename is too long");
        return 0;
    }
    snprintf(request, sizeof request, "E:\\%s", path);
    for (p = request; *p; p++) {
        if (*p == '/') {
            request[p - request] = '\\';
        }
    }
    paths[0] = path;
    paths[1] = "system/recogs/ngagelink.mdl";
    paths[2] = "ngage-emu/launch.txt";
    for (i = 0; i < 3; i++) {
        for (j = 0; j < c->n; j++) {
            if (ieq(paths[i], c->files[j].path)) {
                snprintf(err, (size_t)errlen, "--app: card already contains %s", paths[i]);
                return 0;
            }
        }
    }
    if (!stage_file(c, app, paths[0], err, errlen) ||
        !stage_file(c, recognizer, paths[1], err, errlen)) {
        return 0;
    }
    n = (int)strlen(request);
    data = (u8 *)malloc((size_t)n);
    if (!data) {
        snprintf(err, (size_t)errlen, "out of memory staging launch request");
        return 0;
    }
    memcpy(data, request, (size_t)n);
    if (!add(c, paths[2], strlen(paths[2]), data, (u32)n, 0)) {
        snprintf(err, (size_t)errlen, "out of memory staging launch request");
        return 0;
    }
    if (ieq(ext, ".app")) {
        AppCompanions companions;
        char stem[256], directory[256];
        char *hostdir;
        size_t namelen = (size_t)(ext - name), dirlen = strlen(path) - strlen(name);
        memcpy(stem, name, namelen);
        stem[namelen] = 0;
        memcpy(directory, path, dirlen);
        directory[dirlen] = 0;
        hostdir = name == app ? copy_str("./", 2) : copy_str(app, (size_t)(name - app));
        if (!hostdir) {
            snprintf(err, (size_t)errlen, "out of memory finding application resources");
            return 0;
        }
        companions.card = c;
        companions.stem = stem;
        companions.directory = directory;
        companions.err = err;
        companions.errlen = errlen;
        companions.failed = 0;
        if (!SDL_EnumerateDirectory(hostdir, stage_companion, &companions)) {
            if (!companions.failed) {
                snprintf(err, (size_t)errlen, "cannot read application directory %s", hostdir);
            }
            free(hostdir);
            return 0;
        }
        free(hostdir);
    }
    return 1;
}

int ng_card_build(NgCard *c, char *err, int errlen)
{
    u64 need = CARD_SPARE, size = 32u * MB;
    NgFat fat;
    int i;
    if (c->is_image) {
        ng_log(NG_LOG_INFO, "memory card: %u MB, %d files and folders, image of a real card %s (read-only)",
               (unsigned)(c->blocks / 2048u), c->n, c->source);
        if (c->real.missing) {
            ng_log(NG_LOG_WARN, "memory card: the image lacks %llu of its %u blocks, which read as zeros",
                   (unsigned long long)c->real.missing, (unsigned)c->blocks);
        }
        return 1;
    }
    for (i = 0; i < c->n; i++) {
        /* at most a 32 KB cluster each, and a directory entry */
        need += ((u64)c->files[i].size + 32767u) / 32768u * 32768u + 32768u;
    }
    while (size < need + need / 16u && size < CARD_MAX) {
        size *= 2u;
    }
    if (need + need / 16u > size) {
        snprintf(err, (size_t)errlen, "the files do not fit a 2 GB card");
        return 0;
    }
    c->blocks = (u32)(size / NG_FAT_SECTOR);
    if (!(c->image = (u8 *)malloc((size_t)size)) || !ng_fat_format(&fat, c->image, c->blocks, "NGAGE")) {
        snprintf(err, (size_t)errlen, "cannot make a %u MB card", (unsigned)(size / MB));
        return 0;
    }
    for (i = 0; i < c->n; i++) {
        const NgCardFile *f = &c->files[i];
        if (f->is_dir ? !ng_fat_mkdir(&fat, f->path) : !ng_fat_write(&fat, f->path, f->data, f->size)) {
            snprintf(err, (size_t)errlen, "cannot put %s on the card", f->path);
            return 0;
        }
    }
    ng_log(NG_LOG_INFO, "memory card: %u MB, %d files and folders from %s%s", (unsigned)(size / MB), c->n, c->source,
           c->is_zip ? " (read-only zip)" : "");
    return 1;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

const NgCardFile *ng_card_file(const NgCard *c, const char *path)
{
    int i;
    for (i = 0; i < c->n; i++) {
        if (!c->files[i].is_dir && ieq(c->files[i].path, path)) {
            return &c->files[i];
        }
    }
    return NULL;
}

int ng_card_ecp(const NgCard *c, u8 token[NG_ECP_TOKEN], char *msg, int msglen)
{
    static const char *const set[4] = { "nc.dat", "cwivenc.dat", "cis.dat", "cwp.dat" };
    const NgCardFile *nc = NULL, *wb = NULL;
    u8 plain[16];
    int i, dirs = 0;
    msg[0] = 0;
    /* each folder holding nc.dat: does it hold the whole set? */
    for (i = 0; i < c->n; i++) {
        const NgCardFile *f = &c->files[i];
        size_t dlen = (size_t)(base_name(f->path) - f->path);
        int k, j, have = 0, apps = 0;
        const NgCardFile *n = NULL, *w = NULL;
        if (f->is_dir || !ieq(base_name(f->path), "nc.dat") || !strncmp(f->path, "nglinux/", 8)) {
            continue; /* PhantomOS has games in folders of their own: this is not their card */
        }
        for (j = 0; j < c->n; j++) {
            const NgCardFile *g = &c->files[j];
            const char *b = base_name(g->path);
            if (g->is_dir || (size_t)(b - g->path) != dlen || strncmp(g->path, f->path, dlen)) {
                continue;
            }
            for (k = 0; k < 4; k++) {
                if (ieq(b, set[k])) {
                    have |= 1 << k;
                    if (k == 0) {
                        n = g;
                    } else if (k == 1) {
                        w = g;
                    }
                }
            }
            {
                size_t bl = strlen(b);
                /* a classic E32 image: UID1 0x10000079 */
                if (bl > 4 && ieq(b + bl - 4, ".app") && g->size >= 4 && g->data[0] == 0x79 &&
                    g->data[1] == 0x00 && g->data[2] == 0x00 && g->data[3] == 0x10) {
                    apps++;
                }
            }
        }
        if (have == 15) {
            dirs++;
            nc = n;
            wb = w;
            if (apps != 1) {
                snprintf(msg, (size_t)msglen, "ECP files in %.*s, but %d programs (.app) beside them, not 1", (int)dlen,
                         f->path, apps);
                return -1;
            }
        }
    }
    if (!dirs) {
        return 0;
    }
    if (dirs > 1) {
        snprintf(msg, (size_t)msglen, "ECP files in %d folders, not 1", dirs);
        return -1;
    }
    if (!ng_ecp_decrypt(nc->data, nc->size, wb->data, wb->size, plain, msg, msglen) ||
        !ng_ecp_affine(plain, token, msg, msglen)) {
        return -1;
    }
    return 1;
}

/* --- writing back ------------------------------------------------------ */

typedef struct Save
{
    NgCard *c;
    const NgFat *fat;
    int ok, written, made;
    char *err;
    int errlen;
} Save;

static NgCardFile *find(NgCard *c, const char *path)
{
    int i;
    for (i = 0; i < c->n; i++) {
        if (ieq(c->files[i].path, path)) {
            return &c->files[i];
        }
    }
    return NULL;
}

/* Whether a name from the card may become one in the host's folder. The
   card is what the program in the phone made of it: a name such as "..",
   one with a separator in it, or on Windows a device or a stream of
   another file ("a.txt:b") would lead somewhere else. FAT allows none of
   these characters in a name. */
static int name_ok(const char *s, size_t n)
{
    size_t i;
    if (!n || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.')) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        if ((unsigned char)s[i] < 32 || strchr("\\:*?\"<>|", s[i])) {
            return 0;
        }
    }
#ifdef _WIN32
    {
        static const char *const device[] = { "con", "prn", "aux", "nul", "conin$", "conout$" };
        char stem[8];
        size_t k;
        if (s[n - 1] == '.' || s[n - 1] == ' ') {
            return 0; /* Windows leaves these out */
        }
        for (k = 0; k < n && s[k] != '.'; k++) {
        }
        while (k && s[k - 1] == ' ') {
            k--;
        }
        if (k >= sizeof stem) {
            return 1;
        }
        memcpy(stem, s, k);
        stem[k] = 0;
        for (i = 0; i < sizeof device / sizeof *device; i++) {
            if (ieq(stem, device[i])) {
                return 0;
            }
        }
        if (k > 3) {
            /* COM1 and LPT1 to 9, also with a superscript 1, 2 or 3 */
            const char *d = stem + 3;
            int digit = (k == 4 && *d >= '0' && *d <= '9') ||
                        (k == 5 && (!strcmp(d, "\xC2\xB9") || !strcmp(d, "\xC2\xB2") || !strcmp(d, "\xC2\xB3")));
            stem[3] = 0;
            if (digit && (ieq(stem, "com") || ieq(stem, "lpt"))) {
                return 0;
            }
        }
    }
#endif
    return 1;
}

int ng_card_path_ok(const char *path)
{
    for (;;) {
        size_t n = strcspn(path, "/");
        if (!name_ok(path, n)) {
            return 0;
        }
        if (!path[n]) {
            return 1;
        }
        path += n + 1;
    }
}

static int save_entry(void *ctx, const NgFatEntry *e)
{
    Save *s = (Save *)ctx;
    NgCardFile *old = find(s->c, e->path);
    char *host = NULL;
    u8 *data = NULL;
    int ok = 1;
    if (old) {
        old->seen = 1;
    } else if (!ng_card_path_ok(e->path)) {
        ng_log(NG_LOG_WARN, "memory card: %s is not written back: the name is not safe on this computer", e->path);
        return 1;
    }
    /* an entry the folder had keeps its name's case there */
    if (SDL_asprintf(&host, "%s/%s", s->c->source, old ? old->path : e->path) < 0) {
        snprintf(s->err, (size_t)s->errlen, "out of memory writing %s", e->path);
        s->ok = 0;
        return 0;
    }
    if (e->is_dir) {
        if (!old && !SDL_CreateDirectory(host)) {
            snprintf(s->err, (size_t)s->errlen, "cannot make the folder %s", host);
            ok = 0;
        }
        s->made += !old;
    } else if (!(data = (u8 *)malloc(e->size ? e->size : 1u)) || !ng_fat_read(s->fat, e, data)) {
        snprintf(s->err, (size_t)s->errlen, "the card's file %s is damaged", e->path);
        ok = 0;
    } else if (!old || old->is_dir || old->size != e->size || memcmp(old->data, data, e->size)) {
        if (!SDL_SaveFile(host, data, e->size)) {
            snprintf(s->err, (size_t)s->errlen, "cannot write %s", host);
            ok = 0;
        }
        s->written++;
    }
    free(data);
    SDL_free(host);
    if (!ok) {
        s->ok = 0;
    }
    return ok;
}

int ng_card_save(NgCard *c, char *err, int errlen)
{
    NgFat fat;
    Save s;
    int i, removed = 0;
    if (c->is_zip || c->is_image) {
        snprintf(err, (size_t)errlen, "a zip file or a card image is never written");
        return 0;
    }
    if (!ng_fat_open(&fat, c->image, c->blocks)) {
        snprintf(err, (size_t)errlen, "the phone left the card without a FAT16 volume: nothing written back");
        return 0;
    }
    for (i = 0; i < c->n; i++) {
        c->files[i].seen = 0;
    }
    memset(&s, 0, sizeof s);
    s.c = c;
    s.fat = &fat;
    s.ok = 1;
    s.err = err;
    s.errlen = errlen;
    if (!ng_fat_walk(&fat, save_entry, &s)) {
        if (s.ok) {
            snprintf(err, (size_t)errlen, "the card's directories are damaged: stopped writing back");
        }
        return 0;
    }
    /* files, then folders deepest first (they come after their parents) */
    for (i = c->n - 1; i >= 0; i--) {
        NgCardFile *f = &c->files[i];
        char *host = NULL;
        if (f->seen || f->is_dir) {
            continue;
        }
        if (SDL_asprintf(&host, "%s/%s", c->source, f->path) >= 0 && SDL_RemovePath(host)) {
            removed++;
        }
        SDL_free(host);
    }
    for (i = c->n - 1; i >= 0; i--) {
        NgCardFile *f = &c->files[i];
        char *host = NULL;
        if (f->seen || !f->is_dir) {
            continue;
        }
        if (SDL_asprintf(&host, "%s/%s", c->source, f->path) >= 0 && SDL_RemovePath(host)) {
            removed++;
        }
        SDL_free(host);
    }
    ng_log(NG_LOG_INFO, "memory card written back to %s: %d files written, %d folders made, %d removed", c->source,
           s.written, s.made, removed);
    return 1;
}

void ng_card_free(NgCard *c)
{
    int i;
    for (i = 0; i < c->n; i++) {
        free(c->files[i].path);
        free(c->files[i].data);
    }
    free(c->files);
    free(c->source);
    free(c->image);
    memset(c, 0, sizeof *c);
}
