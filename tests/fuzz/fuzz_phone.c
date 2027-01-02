/* The parts of PhantomOS that read what others have written: pictures, packages, text
 * messages, contacts, updates, the Arena, what a program prints, a card's file system.
 * Each input is a copy of just its size, so that a read behind it is found, too. */
#define _GNU_SOURCE                                  /* memfd_create */
#pragma clang diagnostic ignored "-Wunused-function" /* the headers are of programs that use all of them */
#pragma clang diagnostic ignored "-Wc11-extensions"  /* glibc's own macros */
#pragma clang diagnostic ignored "-Wsign-conversion" /* int is as long as size_t on the phone */
#pragma clang diagnostic ignored "-Wshorten-64-to-32"
#include "fuzz.h"

#include <dirent.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>

/* As the phone's C library has it; glibc warns about its own */
static int next_entry(DIR *d, struct dirent *e, struct dirent **p)
{
    *p = readdir(d);
    if (*p) {
        *e = **p;
    }
    return 0;
}
#define readdir_r next_entry

#include "../../device/phantomos/ui/arena.h"
#include "../../device/phantomos/ui/cable.h"
#include "../../device/phantomos/ui/calc.h"
#include "../../device/phantomos/ui/contacts.h"
#include "../../device/phantomos/ui/delta.h"
#include "../../device/phantomos/ui/fatcheck.h"
#include "../../device/phantomos/ui/image.h"
#include "../../device/phantomos/ui/nga.h"
#include "../../device/phantomos/ui/pksave.h"
#include "../../device/phantomos/ui/share.h"
#include "../../device/phantomos/ui/sis.h"
#include "../../device/phantomos/ui/term.h"
#include "../../device/phantomos/ui/vcard.h"
#include "../../device/phantomos/ui/words.h"

#define COUNT(a) ((u32)(sizeof(a) / sizeof *(a)))

static u8 *copy; /* what is left of the input */
static size_t copy_n;

static void take(void)
{
    copy_n = fz_n;
    copy = malloc(copy_n ? copy_n : 1);
    memcpy(copy, fz_p, copy_n);
    fz_n = 0;
}

/* --- pictures --- */

static size_t given;

static int give(void *with, unsigned char *b, int max)
{
    size_t n = copy_n - given < (size_t)max ? copy_n - given : (size_t)max;

    (void)with;
    memcpy(b, copy + given, n);
    given += n;
    return (int)n;
}

static void fuzz_image(void)
{
    static const u8 start[3][8] = { { 'B', 'M' }, { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 }, { 0xFF, 0xD8 } };
    static const size_t start_n[3] = { 2, 8, 2 };
    u32 kind = fz8() % 4u;
    Image m;
    int w, h, x, y;

    memset(&m, 0, sizeof m);
    take();
    if (kind < 3u && copy_n >= start_n[kind]) {
        memcpy(copy, start[kind], start_n[kind]);
    }
    given = 0;
    m.read = give;
    if (!image_load(&m)) {
        image_shown(&m, &w, &h);
        for (y = 0; y < h; y += h > 9 ? h / 9 : 1) {
            for (x = 0; x < w; x += w > 9 ? w / 9 : 1) {
                (void)image_pixel(&m, x, y);
            }
        }
        (void)image_pixel(&m, w - 1, h - 1);
        image_free(&m);
    }
    free(copy);
}

/* --- packages --- */

static int sis_yes(char *s, int question)
{
    (void)s;
    return !question || fz8() & 1u;
}

static int sis_want(const char *name) { return name[0] & 1; }

static int sis_steps(const char *file, unsigned int kb)
{
    static unsigned int n;

    (void)file;
    (void)kb;
    return ++n % 5000u == 0;
}

static void fuzz_sis(void)
{
    static const u8 head[] = { 0x57, 0x34, 0x12, 0x01, 0x12, 0x3a, 0x00, 0x10, 0x19, 0x04, 0x00, 0x10 };
    static Sis s;

    memset(&s, 0, sizeof s);
    s.phone = 0x101f8c19;
    s.text = sis_yes;
    s.option = sis_want;
    s.step = sis_steps;
    s.fd = memfd_create("sis", 0);
    snprintf(s.folder, sizeof s.folder, "/dev/shm/ngfuzz-%d", (int)getpid());
    mkdir(s.folder, 0700);
    if (s.fd < 0 || write(s.fd, head, sizeof head) < 0 || write(s.fd, fz_p, fz_n) < 0) {
        abort();
    }
    sis_install(&s);
    close(s.fd);
    snprintf(fl.from, sizeof fl.from, "/dev/shm/ngfuzz-%d", (int)getpid());
    fl_delete();
}

/* --- the telephone, contacts --- */

static void fuzz_sms(void)
{
    u32 way = fz8();

    ph.fd = -1;
    ph.status = -1;
    memset(&sms, 0, sizeof sms);
    take();
    if (way & 1u && copy_n) { /* the message, as in its block */
        copy_n = copy_n > 255u ? 255u : copy_n;
        sms_deliver(copy, (int)copy_n);
    } else if (copy_n >= 4) { /* as ph_read() has it */
        u8 *b = calloc(1, 1100);
        size_t n = copy_n > 1091u ? 1091u : copy_n;
        memcpy(b, copy, n);
        sms_read(way & 2u ? PH_SMS : PH_POWER, b, (int)n);
        ph_event(b, (int)n);
        ph_network(b, (int)n);
        ph_sim(b);
        free(b);
    }
    free(copy);
}

static void fuzz_vcard(void)
{
    static VCard v;
    char *text = malloc(VC_TEXT), name[VC_NAME + 16];
    size_t i;
    int k, done;

    memset(&v, 0, sizeof v);
    for (i = 0; i <= fz_n; i++) {
        done = vc_char(&v, i < fz_n ? fz_p[i] : -1);
        for (k = 0; done && k < v.n; k++) {
            vc_name_of(&v, k, name);
            vcard_text(text, name, v.tel[k].number);
        }
    }
    free(text);
}

/* --- updates --- */

static int is_file(const char *path, const u8 *d, size_t n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600), ok = fd >= 0 && write(fd, d, n) == (ssize_t)n;

    if (fd >= 0) {
        close(fd);
    }
    return ok;
}

static void fuzz_update(void)
{
    char old[64], patch[64], plain[64], fresh[64];
    static unsigned char out[70000];
    u32 at, n;
    static Delta d;

    take();
    pk_inflate(copy, (int)copy_n, out, (int)sizeof out);
    snprintf(old, sizeof old, "/dev/shm/ngfuzz-%d.old", (int)getpid());
    snprintf(patch, sizeof patch, "/dev/shm/ngfuzz-%d.patch", (int)getpid());
    snprintf(plain, sizeof plain, "/dev/shm/ngfuzz-%d.plain", (int)getpid());
    snprintf(fresh, sizeof fresh, "/dev/shm/ngfuzz-%d.new", (int)getpid());
    /* The first part is the old image, with its right checksum in the patch. */
    if (copy_n > DELTA_HEAD + 1u) {
        n = (u32)(copy_n * copy[0] / 256u);
        n = n > copy_n - DELTA_HEAD ? (u32)copy_n - DELTA_HEAD : n;
        delta_table(&d);
        at = delta_crc(&d, 0, copy, (int)n);
        memcpy(copy + n, "NGP1", 4);
        memcpy(copy + n + 4, &n, 4);
        memcpy(copy + n + 8, &at, 4);
        if (is_file(old, copy, n) && is_file(patch, copy + n, copy_n - n)) {
            delta_apply(old, patch, plain, fresh);
        }
        unlink(old);
        unlink(patch);
        unlink(fresh);
    }
    free(copy);
}

/* The server's answer; else an archive, right but for a few bytes */
static void fuzz_saves(void)
{
    static PkArchive a, b;
    static unsigned char plain[70000];
    PkAnswer w;
    char imei[16];
    u32 changes, i;

    if (fz8() & 1u) {
        take();
        pk_answer(&w, copy, (int)copy_n);
        free(copy);
        return;
    }
    changes = fz8() % 8u;
    a.save_n = (int)(fz16() % (sizeof a.save + 1u));
    a.identity_n = (int)(fz16() % (sizeof a.identity + 1u));
    memset(a.save, 1, sizeof a.save);
    memset(a.identity, '\n', sizeof a.identity);
    copy = malloc(PK_ARCHIVE);
    copy_n = (size_t)pk_zip(copy, &a);
    copy = realloc(copy, copy_n);
    for (i = 0; i < changes; i++) { /* mostly in the list at the end */
        u32 at = fz8(), v = fz8();
        copy[at & 0x80u ? (at & 0x7Fu) % copy_n : copy_n - 1u - at] = (u8)v;
    }
    i = copy_n > fz_n ? (u32)fz_n : 0;
    memcpy(copy + 38, fz_p, i > (u32)a.save_n ? (size_t)a.save_n : i);
    if (pk_unzip(&b, copy, (int)copy_n) && pk_identity(&b, imei)) {
        pk_open(&b, plain);
    }
    memset(&b, 0, sizeof b);
    b.identity_n = (int)(fz_n > sizeof b.identity ? sizeof b.identity : fz_n);
    b.save_n = PK_PHONE;
    memcpy(b.identity, fz_p, (size_t)b.identity_n);
    if (pk_identity(&b, imei)) {
        pk_open(&b, plain);
    }
    free(copy);
}

/* --- the Arena, as it comes in pieces: bytes from 0x80 on are whole words --- */

static void fuzz_arena(void)
{
    Offer offer;
    static const char *const word[] = {
        "<iq type='set' id='7'>",
        "<query xmlns='phantomlink:login' state='ok' name='",
        "<query xmlns='phantomlink:login' state='",
        "created' time='20261227T15:20:00' name='",
        "<query xmlns='phantomlink:directory' total='9' next='5'>",
        "<query xmlns='phantomlink:directory' total='",
        "<user name='",
        "' online='1'/>",
        "' online='0'/>",
        "<message from='",
        "@ngage-auth/x' type='chat'>",
        "<message xmlns='phantomlink:message' state='",
        "kept'/>",
        "<body>",
        "</body>",
        "</message>",
        "<x stamp='20261227T15:20:00'/>",
        "&amp;",
        "&#10;",
        "&quot;",
        "Log 1/2 #7\n",
        "<message from='a@ngage-auth/x' type='chat'><body>",
        "Log 1/3 #8 p\n",
        "Log 2/3 #8 p\n",
        "Log 3/3 #8 p\n",
        "Log 60/60 #5 p\n",
        "Log 1/1 #9 r\n2 3 99 ",
        "0rr910000000000",
        "<message from='a@ngage-auth/x' type='chat'><body>Cable #7 ",
        "i GAME",
        "y",
        "b 3 255",
        "a 255 7",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "</stream:stream>",
        "'>",
    };
    size_t n, i, room;
    int sent = 0;

    memset(&arena, 0, sizeof arena);
    memset(&tunnel, 0, sizeof tunnel);
    memset(&pic_in, 0, sizeof pic_in);
    memset(&pic_out, 0, sizeof pic_out);
    tunnel.fd = -1;
    strcpy(arena.name, "me");
    arena_mail("a", "Log 1/3 #9 p\n", MAIL_DELIVERED);
    memset(&share_in, 0, sizeof share_in);
    if (offer_read(&offer, "Log 1/1 #8 s\ng 2000 4000 1a2b3c4d z\na.gb\nA")) { /* one that is on its way here */
        arena_mail("a", "Log 1/1 #8 s\ng 2000 4000 1a2b3c4d z\na.gb\nA", MAIL_READ);
        share_get("a", &offer);
    }
    offer_read(&offer, arena.mail[0].text);
    arena.wanted = 1;
    arena.state = fz8() & 1u ? ARENA_ONLINE : ARENA_ASKS;
    while (fz_n && arena.state >= ARENA_ASKS) {
        for (n = fz8() * 8u + 1u; n && fz_n; n--) {
            u32 c = fz8();
            const char one[2] = { (char)c, 0 }, *t = c < 0x80u ? one : c < 0xE0u ? word[c % COUNT(word)]
                                                                                 : one;
            i = c ? strlen(t) : 1u;
            room = (size_t)(ARENA_IN - tunnel.n);
            i = i > room ? room : i;
            memcpy(arena.in + tunnel.n, t, i);
            tunnel.n += (int)i;
        }
        i = (size_t)tunnel.n;
        arena_read();
        if (arena.state == ARENA_ONLINE && !sent) {
            arena_write("a", "Hello <there> & 'you'");
            arena_post();
            sent = 1;
        }
        if (i == ARENA_IN && (size_t)tunnel.n == i) {
            break; /* no room: arena_work() has to end this */
        }
        arena_ask();
        share_work();
    }
    for (i = 0; i < (size_t)arena.mails; i++) { /* as the pages show them */
        static unsigned char b[ARENA_PIECES * ARENA_PIECE];
        static unsigned short px[SMALL_MOST_W * SMALL_MOST_H];
        static Small small;
        int w, h;

        arena_percent(&arena.mail[i]);
        small_read(&small, b, arena_pic_get(&arena.mail[i], b, (int)sizeof b), px, &w, &h);
    }
}

/* A picture that came, and back to what made it */
static void fuzz_small(void)
{
    static unsigned char b[90000];
    static unsigned short px[SMALL_MOST_W * SMALL_MOST_H], again[SMALL_MOST_W * SMALL_MOST_H];
    static Small small;
    unsigned char *came = malloc(fz_n ? fz_n : 1);
    int w, h, n;

    memcpy(came, fz_p, fz_n);
    if (small_read(&small, came, (int)fz_n, px, &w, &h)) {
        n = small_make(&small, px, w, h, b, (int)sizeof b);
        if (!n || !small_read(&small, b, n, again, &w, &h) || memcmp(px, again, sizeof *px * (size_t)(w * h))) {
            abort();
        }
    }
    free(came);
}

/* --- a terminal, the calculator, writing --- */

static void fuzz_term(void)
{
    static Term t;
    int w = 1 + (int)(fz8() % TERM_W), h = 1 + (int)(fz8() % TERM_H_), y;

    term_start(&t, w, h);
    take();
    term_write(&t, (const char *)copy, (int)(copy_n / 2u));
    term_size(&t, 1 + (int)(copy_n % TERM_W), 1 + (int)(copy_n % TERM_H_));
    term_write(&t, (const char *)copy + copy_n / 2u, (int)(copy_n - copy_n / 2u));
    for (y = 0; y < t.h; y++) {
        (void)term_line(&t, y, t.olds)[t.w - 1];
    }
    free(copy);
}

static void fuzz_calc(void)
{
    static const int base[] = { 0, 2, 8, 10, 16 };
    Calc c;
    char *text = malloc(64);

    memset(&c, 0, sizeof c);
    calc_clear(&c);
    while (fz_n) {
        u32 k = fz8();
        if (k >= 0xF8u) {
            calc_base(&c, base[k % 5u]);
        } else {
            calc_key(&c, k & 0x20u ? (CalcKey)(CALC_DIGIT + (k & 15u)) : (CalcKey)(k % (CALC_CLEAR + 1u)));
        }
        calc_text(&c, text);
        calc_first_text(&c, text);
    }
    free(text);
}

static void fuzz_write(void)
{
    static const char keys[] = "0123456789*#";
    static OwnWords own;
    u32 max = 1u + fz8() % 200u, n = fz8() * 2u;
    char *s = calloc(1, max + 1u), word[WORD_MAX + 200];
    Words words, none;
    Writer w;

    memset(&own, 0, sizeof own);
    memset(&none, 0, sizeof none);
    n = n > fz_n ? (u32)fz_n : n;
    copy = malloc(n ? n : 1u);
    memcpy(copy, fz_p, n);
    fz_p += n;
    fz_n -= n;
    if (n >= 4u) {
        memcpy(copy, "NGW1", 4);
    }
    if (!words_open(&words, copy, (int)n)) {
        words = none;
    }
    writer_begin(&w, s, (int)max, &words, &none, &own, (WriteMode)(fz8() % 5u));
    while (fz_n) {
        u32 k = fz8() % 18u;
        writer_key(&w, k < 12u ? keys[k] : k == 17u ? WRITE_OK
                                                    : (int)(k - 11u));
        writer_word(&w, word, 0);
        if (strlen(s) > max) {
            abort();
        }
    }
    free(copy);
    free(s);
}

/* --- the card's file system: FAT16, its many clusters are the same 40 --- */

static u8 *check_at(unsigned int sector)
{
    return copy + 512u * (sector < 19u ? sector : 19u + (sector - 19u) % 40u);
}

static int fuzz_sector(void *with, unsigned int sector, unsigned char *b, int write)
{
    (void)with;
    if (write) {
        memcpy(check_at(sector), b, 512);
    } else {
        memcpy(b, check_at(sector), 512);
    }
    return 0;
}

static void fuzz_check(void)
{
    static const u8 boot[] = { 0xEB, 0x3C, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0', 0, 2, 1, 1, 0, 1, 16, 0, 0x7C, 0x10, 0xF8, 17, 0 };
    u32 i;

    copy_n = 59u * 512u;
    copy = calloc(1, copy_n);
    memcpy(copy, boot, sizeof boot);
    copy[0x25] = 1; /* not put away */
    copy[510] = 0x55;
    copy[511] = 0xAA;
    copy[512] = 0xF8;
    copy[513] = copy[514] = copy[515] = 0xFF;
    for (i = 0; i < 120u && fz_n > 200u; i++) {
        copy[516u + i] = (u8)fz8();
    }
    for (i = 18u * 512u; i < copy_n && fz_n; i++) {
        copy[i] = (u8)fz8();
    }
    fat_check(fuzz_sector, NULL);
    free(copy);
}

const FuzzTarget fuzz_phone[] = {
    { "image", fuzz_image }, { "sis", fuzz_sis }, { "sms", fuzz_sms }, { "vcard", fuzz_vcard }, { "update", fuzz_update }, { "saves", fuzz_saves }, { "arena", fuzz_arena }, { "small", fuzz_small }, { "term", fuzz_term }, { "calc", fuzz_calc }, { "write", fuzz_write }, { "check", fuzz_check }, { NULL, NULL }
};
