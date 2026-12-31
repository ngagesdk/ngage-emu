/* Pocket Kingdom's save and the one at PhantomLink's server (its docs/SAVE_SYNC.md), so
 * that a game goes on with PhantomKingdom on another device, and back. Files and the
 * talk with the server; pksave.h has the formats, ui.c the pages.
 *
 * Only the game knows for certain with what it encrypts. So a save is written only when
 * the one in its place could be read, and then with the same key. */
#ifndef SYNC_H
#define SYNC_H

#include "pksave.h"
#include "store.h"
#include "tunnel.h"

#define SYNC_ACCOUNT STORE "link/account.txt"     /* name, password, "auto" or "manual" */
#define SYNC_STATE   STORE "link/save.txt"        /* name, folder, the server's number, the save's mark */
#define SYNC_BEFORE  STORE "link/save-before.dat" /* the phone's save that was replaced last, with the salt */
#define SYNC_NAME    32
#define SYNC_PASS    64
#define SYNC_FOLDER  240
#define SYNC_APP     "/System/Apps/6RAH/"                   /* the game */
#define SYNC_SAVE    "/nglinux/c/System/Apps/6RAH/save.dat" /* what it saves, on its own C: */
#define SYNC_SALT    "/nglinux/c/System/Shareddata/101fd3dd.ini"

static struct
{
    char name[SYNC_NAME + 1], pass[SYNC_PASS + 1]; /* of the account; empty: none */
    int by_hand;                                   /* not when the game starts and ends */
    char folder[SYNC_FOLDER];                      /* the game's */
    char imei[PK_IMEI + 1], key[PK_IMEI + 1];      /* the phone's, and what the game takes for it */
    unsigned char salt[PK_SALT];
    int empty, no_salt; /* there is no save on the phone, or not these four bytes */
    unsigned char raw[PK_SAVE], phone[PK_SAVE], server[PK_SAVE];
    char etag[PK_ETAG + 1]; /* empty: the server has none */
    PkArchive archive;
} sync_;

static unsigned char sync_out[PK_ARCHIVE + 1024], sync_in[PK_ARCHIVE + 1024];

static void sync_account_load(void)
{
    char line[SYNC_FOLDER];
    Store s;

    sync_.name[0] = sync_.pass[0] = 0;
    sync_.by_hand = 0;
    if (store_read(&s, SYNC_ACCOUNT)) {
        return;
    }
    if (store_line(&s, sync_.name, sizeof sync_.name) && store_line(&s, sync_.pass, sizeof sync_.pass)) {
        while (store_line(&s, line, sizeof line)) {
            sync_.by_hand |= !strcmp(line, "manual");
        }
    }
}

static int sync_begin(Store *s)
{
    if (store_begin(s)) {
        return -1;
    }
    mkdir(STORE "link", 0755);
    return 0;
}

static int sync_account_save(void)
{
    Store s;

    if (sync_begin(&s)) {
        return -1;
    }
    store_text(&s, sync_.name);
    store_text(&s, "\n");
    store_text(&s, sync_.pass);
    store_text(&s, sync_.by_hand ? "\nmanual\n" : "\nauto\n");
    return store_end(&s, SYNC_ACCOUNT, NULL);
}

/* Is this file there with n bytes? Then they are in b. */
static int sync_file(const char *path, unsigned char *b, int n)
{
    int fd = open(path, O_RDONLY), at = 0, k;
    char more;

    if (fd < 0) {
        return 0;
    }
    while (at < n && (k = (int)read(fd, b + at, (size_t)(n - at))) > 0) {
        at += k;
    }
    k = at == n && !read(fd, &more, 1);
    close(fd);
    return k;
}

static const char *sync_path(const char *name)
{
    static char path[SYNC_FOLDER + 60];

    snprintf(path, sizeof path, "%s%s", sync_.folder, name);
    return path;
}

/* The phone's own save. NULL, or what is wrong. */
static const char *sync_phone(void)
{
    static const char *const others[] = { "000000000000000", "" }; /* a game that is not told the IMEI */
    char b[32];
    int fd = open("/sys/module/uem/parameters/imei", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, sizeof b), i;

    if (fd >= 0) {
        close(fd);
    }
    sync_.imei[0] = 0;
    if (n >= PK_IMEI) {
        memcpy(sync_.imei, b, PK_IMEI);
        sync_.imei[PK_IMEI] = 0;
    }
    if (!pk_is_imei(sync_.imei)) {
        return "The phone's serial number (IMEI) cannot be read.";
    }
    sync_.empty = access(sync_path(SYNC_SAVE), F_OK) != 0;
    if (sync_.empty) { /* then the game takes what it finds later, with any four bytes */
        strlcpy(sync_.key, sync_.imei, sizeof sync_.key);
        sync_.no_salt = !sync_file(sync_path(SYNC_SALT), sync_.salt, PK_SALT);
        if (sync_.no_salt) {
            memcpy(sync_.salt, sync_.imei + PK_IMEI - PK_SALT, PK_SALT);
        }
        return NULL;
    }
    if (!sync_file(sync_path(SYNC_SAVE), sync_.raw, PK_SAVE)) {
        return "The phone's save has the wrong size. Nothing was changed.";
    }
    if (sync_file(sync_path(SYNC_SALT), sync_.salt, PK_SALT)) {
        for (i = -1; i < 2; i++) {
            strlcpy(sync_.key, i < 0 ? sync_.imei : others[i], sizeof sync_.key);
            if (pk_decrypt(sync_.phone, sync_.raw, sync_.key, sync_.salt)) {
                return NULL;
            }
        }
    }
    return "The phone's save cannot be read: it is from another phone, or from Symbian, which has a part of its key on C: (see CARD.md). Nothing was changed.";
}

/* One request, with the connection for it. The answer, or what is wrong. */
static const char *sync_request(int put, PkAnswer *a, int (*step)(void))
{
    char login[SYNC_NAME + SYNC_PASS + 2], code[(SYNC_NAME + SYNC_PASS + 1) / 3 * 4 + 8], *head = (char *)sync_out;
    static unsigned char zip[PK_ARCHIVE];
    int n, size = put ? pk_zip(zip, &sync_.archive) : 0;

    snprintf(login, sizeof login, "%s:%s", sync_.name, sync_.pass);
    pk_base64(code, login);
    snprintf(head, 1024, "%s /v1/phantom-kingdom/save HTTP/1.1\r\nHost: phantomlink\r\nConnection: close\r\nAuthorization: Basic %s\r\n", put ? "PUT" : "GET", code);
    n = (int)strlen(head);
    if (put) {
        snprintf(head + n, (size_t)(1024 - n), "Content-Type: application/octet-stream\r\nContent-Length: %d\r\n%s%s\r\n", size, sync_.etag[0] ? "If-Match: " : "If-None-Match: *", sync_.etag);
        n = (int)strlen(head);
    }
    memcpy(head + n, "\r\n", 2);
    memcpy(head + n + 2, zip, (size_t)size);
    n = tunnel_ask(TUNNEL_SAVES, sync_out, n + 2 + size, sync_in, sizeof sync_in, step);
    if (n == TUNNEL_STOPPED) {
        return "";
    }
    if (n == TUNNEL_CUT) {
        return "The server does not answer. It may not keep saves (sync_tunnel in its settings).";
    }
    if (n < 0 || !pk_answer(a, sync_in, n)) {
        return "The connection was lost.";
    }
    return a->status == 401   ? "The server does not know this account, or the password is wrong."
           : a->status == 412 ? "The server's save has just changed. Try again."
           : a->status == 413 ? "The save is too big for the bridge."
           : a->status == 429 ? "Too many wrong passwords. Wait a few minutes."
           : a->status >= 500 ? "The server has an error."
                              : NULL;
}

static const char *sync_connect(int (*step)(void))
{
    int r = tunnel_open(step);

    return !r                      ? NULL
           : r == TUNNEL_STOPPED   ? ""
           : r == TUNNEL_NO_BRIDGE ? "The bridge does not answer. Is it on and near?"
           : r == TUNNEL_NO_SERVER ? "The bridge does not reach the server."
           : r == TUNNEL_REFUSED   ? "The server refuses this bridge. Is the access key right?"
                                   : "The connection was lost.";
}

static void sync_base(PkBase *b)
{
    char name[SYNC_NAME + 1], folder[SYNC_FOLDER], mark[16], is[16];
    Store s;

    memset(b, 0, sizeof *b);
    if (store_read(&s, SYNC_STATE)) {
        return;
    }
    if (!store_line(&s, name, sizeof name) || !store_line(&s, folder, sizeof folder) || !store_line(&s, b->etag, sizeof b->etag) ||
        !store_line(&s, mark, sizeof mark)) {
        return;
    }
    close(s.fd);
    b->known = !strcmp(name, sync_.name) && !strcmp(folder, sync_.folder) && pk_is_etag(b->etag);
    for (b->mark = 0, folder[0] = 0; mark[(int)folder[0]]; folder[0]++) {
        int c = mark[(int)folder[0]];

        b->mark = b->mark << 4 | (unsigned int)(c >= 'a' ? c - 'a' + 10 : c - '0');
    }
    snprintf(is, sizeof is, "%x", b->mark);
    b->known &= !strcmp(is, mark);
}

/* Both sides have this save now. Without this file the next time only asks again. */
static void sync_same(const unsigned char *save)
{
    char mark[16];
    Store s;

    if (sync_begin(&s)) {
        return;
    }
    snprintf(mark, sizeof mark, "%x", pk_mark(save));
    store_text(&s, sync_.name);
    store_text(&s, "\n");
    store_text(&s, sync_.folder);
    store_text(&s, "\n");
    store_text(&s, sync_.etag);
    store_text(&s, "\n");
    store_text(&s, mark);
    store_text(&s, "\n");
    store_end(&s, SYNC_STATE, NULL);
}

/* The phone's save goes to the server, which has to be connected. */
static const char *sync_upload(int (*step)(void))
{
    const char *wrong;
    PkAnswer a;
    int created = !sync_.etag[0];

    if (created) { /* else the account keeps the IMEI that it has there */
        snprintf((char *)sync_.archive.identity, sizeof sync_.archive.identity, "imei=%s\n", sync_.imei);
        sync_.archive.identity_n = (int)strlen((char *)sync_.archive.identity);
    }
    memcpy(sync_.archive.save, sync_.phone, PK_SAVE);
    sync_.archive.save_n = PK_SAVE;
    wrong = sync_request(1, &a, step);
    if (wrong) {
        return wrong;
    }
    if (a.status != (created ? 201 : 200) || !a.etag[0]) {
        return "The server did not take the save.";
    }
    strlcpy(sync_.etag, a.etag, sizeof sync_.etag);
    sync_same(sync_.phone);
    return NULL;
}

static int sync_write(const char *path, const unsigned char *d, int n, const unsigned char *more, int more_n)
{
    char folder[SYNC_FOLDER + 60], *p;
    Store s;
    int i;

    if (sync_begin(&s)) {
        return -1;
    }
    strlcpy(folder, path, sizeof folder);
    for (p = strchr(folder + 1, '/'); p; p = strchr(p + 1, '/')) { /* the folders that it is in */
        *p = 0;
        mkdir(folder, 0755);
        *p = '/';
    }
    for (i = 0; i < n; i++) {
        store_char(&s, (char)d[i]);
    }
    for (i = 0; i < more_n; i++) {
        store_char(&s, (char)more[i]);
    }
    return store_end(&s, path, NULL);
}

/* The server's save goes to the phone. The old one is kept. */
static const char *sync_download(void)
{
    static unsigned char save[PK_SAVE], back[PK_SAVE];

    pk_encrypt(save, sync_.server, sync_.key, sync_.salt);
    if (sync_.empty ? sync_write(sync_path(SYNC_SALT), sync_.salt, PK_SALT, NULL, 0) : sync_write(SYNC_BEFORE, sync_.raw, PK_SAVE, sync_.salt, PK_SALT)) {
        return "The memory card cannot be written to. Nothing was changed.";
    }
    if (sync_write(sync_path(SYNC_SAVE), save, PK_SAVE, NULL, 0) || !sync_file(sync_path(SYNC_SAVE), back, PK_SAVE) || memcmp(save, back, PK_SAVE)) {
        return sync_.empty ? "The save could not be written." : "The save could not be written. The old one is save-before.dat in nglinux/link.";
    }
    sync_same(sync_.server);
    return NULL;
}

/* Everything, but for PK_ASK, which needs a decision: then sync_choice(). NULL, or what
 * is wrong; an empty text when the user stopped it. */
static const char *sync_run(PkAction *done, int (*step)(void))
{
    const char *wrong = sync_phone();
    PkAnswer a;
    PkBase base;

    if (wrong || (wrong = sync_connect(step))) {
        return wrong;
    }
    sync_.etag[0] = 0;
    wrong = sync_request(0, &a, step);
    if (!wrong && a.status == 200) {
        strlcpy(sync_.etag, a.etag, sizeof sync_.etag);
        if (!a.etag[0] || !pk_unzip(&sync_.archive, a.body, a.n) || !pk_open(&sync_.archive, sync_.server)) {
            wrong = "The server's save cannot be read. Nothing was changed.";
        }
    } else if (!wrong && a.status != 404) {
        wrong = "The server's answer is not known.";
    }
    if (!wrong && sync_.empty) {
        *done = sync_.etag[0] ? PK_DOWNLOAD : PK_SAME; /* or both have none */
        if (*done == PK_DOWNLOAD && sync_.no_salt && sync_.archive.save_n == PK_PHONE) {
            memcpy(sync_.salt, sync_.archive.save + PK_SAVE, PK_SALT); /* it is a phone's, with its own */
        }
    } else if (!wrong) {
        sync_base(&base);
        *done = pk_decide(sync_.phone, sync_.etag[0] ? sync_.server : NULL, sync_.etag, &base);
        if (*done == PK_UPLOAD) {
            wrong = sync_upload(step);
        } else if (*done == PK_SAME && (!base.known || strcmp(base.etag, sync_.etag))) {
            sync_same(sync_.phone);
        }
    }
    tunnel_close();
    return wrong || *done != PK_DOWNLOAD ? wrong : sync_download();
}

/* After PK_ASK */
static const char *sync_choice(int phone, int (*step)(void))
{
    const char *wrong;

    if (!phone) {
        return sync_download();
    }
    wrong = sync_connect(step);
    if (!wrong) {
        wrong = sync_upload(step);
        tunnel_close();
    }
    return wrong;
}

/* What a save is about, for the choice */
static void sync_about(char *to, int size, const unsigned char *save)
{
    char name[21];
    int i;

    for (i = 0; i < 20 && save[0x20 + i]; i++) {
        name[i] = save[0x20 + i] < ' ' || save[0x20 + i] > '~' ? '?' : (char)save[0x20 + i];
    }
    name[i] = 0;
    snprintf(to, (size_t)size, "%s\n%d points, %d loot", name, save[9] << 16 | save[10] << 8 | save[11], save[12] << 16 | save[13] << 8 | save[14]);
}

#endif
