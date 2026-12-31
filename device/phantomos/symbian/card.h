/* The driver "MmcIf": what a program can ask about the memory card in the phone
 *
 * Games compare the card's number (CID) with one that they know. A game's folder
 * has it in its name, as for the emulator. An ECP game (see ecp.h) also has a
 * part of it in its own files, and that part counts if the name has another or
 * none. For all others it is the number of the card that is in the phone. The
 * requests are those of d_mmcif.h in Symbian's SDK.
 */
#ifndef CARD_H
#define CARD_H

#include "../../../src/core/mmccid.c"
#include "../../../src/frontend/ecp.c"

enum
{
    CARD_SELECT = 4,
    CARD_STACK = 5,
    CARD_INFO = 6
};

static u8 card_number[NG_CID_BYTES];
static u32 card_type;       /* 0: a card that cannot be written, as games were sold on; 1: another */
static int number_is_known; /* from the folder's name */

/* A file beside the program, all of it */
static u8 *beside(const char *path, const char *name, int *size)
{
    static char file[PATH_SIZE + 60];
    u8 *p = 0;
    int fd, k, n;

    k = (int)(strrchr(path, '/') + 1 - path);
    memcpy(file, path, (size_t)k);
    strlcpy(file + k, name, sizeof file - (size_t)k);
    fd = open(file, O_RDONLY);
    *size = fd < 0 ? 0 : (int)lseek(fd, 0, SEEK_END);
    if (*size > 0 && *size < 1024 * 1024 && (p = malloc((size_t)*size)) != 0) {
        lseek(fd, 0, SEEK_SET);
        for (k = 0; k < *size && (n = (int)read(fd, p + k, (size_t)(*size - k))) > 0; k += n) {
        }
        if (k < *size) {
            free(p);
            p = 0;
        }
    }
    if (fd >= 0) {
        close(fd);
    }
    return p;
}

/* Read only the original game's card root, not the APP's directory or
 * the host phone's card. Require exactly one case-insensitive filename
 * match and exactly 20 bytes. A missing or malformed file is not evidence. */
static int ecp_root_digest(const char *folder, u8 digest[20])
{
    static const char wanted[] = "NOKIA.DAT";
    struct dirent entry, *found;
    char name[sizeof wanted], file[PATH_SIZE + 60];
    DIR *dir = opendir(folder);
    int i, hits = 0, fd, n, rc;
    u8 extra;
    if (!dir) {
        return 0;
    }
    while (!(rc = readdir_r(dir, &entry, &found)) && found) {
        for (i = 0; i < (int)sizeof wanted - 1 &&
                    upper((u8)entry.d_name[i]) == (u32)wanted[i];
             i++) {
        }
        if (i == (int)sizeof wanted - 1 && !entry.d_name[i]) {
            memcpy(name, entry.d_name, sizeof name);
            hits++;
        }
    }
    closedir(dir);
    if (rc || hits != 1 ||
        snprintf(file, sizeof file, "%s/%s", folder, name) >= (int)sizeof file) {
        return 0;
    }
    fd = open(file, O_RDONLY);
    if (fd < 0) {
        return 0;
    }
    n = (int)read(fd, digest, 20);
    i = (int)read(fd, &extra, 1);
    close(fd);
    return n == 20 && i == 0;
}

static void ecp_number(const char *folder, const char *path)
{
    static const char *const others[] = { "cis.dat", "cwp.dat" };
    u8 plain[16], token[NG_ECP_TOKEN], digest[20], *nc, *tables;
    char text[100] = "a file is missing";
    int i, n, m, status = NG_ECP_NO_IDENTITY, mid = -1, has_digest;

    nc = beside(path, "nc.dat", &n);
    if (!nc) {
        return;
    }
    card_protected = 1;
    tables = beside(path, "cwivenc.dat", &m);
    for (i = 0; i < 2 && tables; i++) {
        int k;
        u8 *p = beside(path, others[i], &k);
        if (!p) {
            free(tables);
            tables = 0;
        }
        free(p);
    }
    if (tables && ng_ecp_decrypt(nc, (size_t)n, tables, (size_t)m, plain, text, sizeof text)) {
        has_digest = ecp_root_digest(folder, digest);
        status = ng_ecp_identity(plain, has_digest ? digest : NULL, has_digest ? sizeof digest : 0,
                                 token, &mid, text, sizeof text);
    }
    free(nc);
    free(tables);
    if (status == NG_ECP_NO_IDENTITY) {
        say("an ECP game, but %s\n", text);
        return;
    }
    card_type = 0;
    if (status == NG_ECP_VERIFIED_NOKIA_DAT) {
        say("ECP CID: %s (manufacturer %02X)\n", text, (unsigned)mid);
        if (card_number[0] != (u8)mid || !ng_ecp_matches(card_number, token)) {
            card_number[0] = (u8)mid;
            ng_ecp_apply(card_number, token, number_is_known);
            say("ECP CID: verified manufacturer and product identity applied\n");
        }
        return;
    }
    say("ECP CID: %s\n", text);
    if (ng_ecp_matches(card_number, token)) {
        say("an ECP game, and the card's number fits\n");
    } else {
        say("an ECP game: its part goes into the card's number\n");
        ng_ecp_apply(card_number, token, number_is_known);
    }
}

static void read_card_number(const char *folder, const char *path)
{
    char text[33], error[80];
    const char *name = strrchr(folder, '/');
    int fd;

    memcpy(card_number, ng_cid_default, sizeof card_number);
    number_is_known = name && ng_cid_from_name(name, card_number) > 0;
    if (!number_is_known) {
        fd = open("/sys/block/mmcblk0/device/cid", O_RDONLY);
        if (fd >= 0) {
            if (read(fd, text, 32) == 32) {
                text[32] = 0;
                ng_cid_parse(text, card_number, error, sizeof error);
            }
            close(fd);
        }
        card_type = 1;
    }
    ecp_number(folder, path);
}

static int card_driver(struct object *o, u32 number, u32 *a)
{
    u8 *info = (u8 *)a;
    int i;

    switch (number) {
    case CARD_SELECT: /* the first of the two that a slot could have */
        o->count = a == 0;
        return a ? E_NOT_FOUND : 0;
    case CARD_STACK:
        *a = 1;
        return 0;
    case CARD_INFO:
        if (!o->count) {
            return E_GENERAL;
        }
        for (i = 0; i < 16; i++) {
            info[i] = card_number[15 - i];
        }
        memcpy(info + 16, &card_type, 4);
        return 0;
    }
    say("card driver: request %x is missing\n", number);
    return E_NOT_SUPPORTED;
}

#endif
