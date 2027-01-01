/* The Linux user interface's check of the memory card (device/phantomos/ui/fatcheck.h). */
#include "../device/phantomos/ui/fatcheck.h"
#include "test.h"

#define CHECK(what) CHECK_EQ("fatcheck: " #what, what, 1)

/* A card in memory: 2 sectors in a cluster; the files are A.TXT of three
 * clusters and in the folder SUB B.TXT of two. */
typedef struct Card
{
    unsigned char *b;
    unsigned int sectors, table, table_size, data, root;
    int wide, writes, fail_at;
} Card;

static int card_sector(void *with, unsigned int sector, unsigned char *b, int write)
{
    Card *c = (Card *)with;

    if (sector >= c->sectors || (c->fail_at && sector == (unsigned int)c->fail_at)) {
        return 1;
    }
    if (write) {
        memcpy(c->b + sector * 512, b, 512);
        c->writes++;
    } else {
        memcpy(b, c->b + sector * 512, 512);
    }
    return 0;
}

static void next_is(Card *c, unsigned int cluster, unsigned int v)
{
    unsigned int i, n = c->wide ? 4 : 2;

    for (i = 0; i < 2; i++) {
        fat_put(c->b + (c->table + i * c->table_size) * 512 + cluster * n, (int)n, v);
    }
}

static unsigned int next_of(const Card *c, unsigned int cluster, unsigned int copy)
{
    unsigned int n = c->wide ? 4 : 2;

    return fat_get(c->b + (c->table + copy * c->table_size) * 512 + cluster * n, (int)n);
}

static unsigned char *entry(unsigned char *at, const char *name, int kind, unsigned int start, unsigned int size)
{
    memcpy(at, name, 11);
    at[11] = (unsigned char)kind;
    fat_put(at + 26, 2, start);
    fat_put(at + 28, 4, size);
    return at + 32;
}

static unsigned char *cluster_at(const Card *c, unsigned int cluster)
{
    return c->b + (c->data + (cluster - 2) * 2) * 512;
}

static unsigned char *root_of(const Card *c)
{
    return c->wide ? cluster_at(c, 2) : c->b + c->root * 512;
}

static void card_new(Card *c, int wide)
{
    unsigned int clusters = wide ? 66000 : 5000, end = wide ? 0xfffffff : 0xffff;
    unsigned char *p;

    memset(c, 0, sizeof *c);
    c->wide = wide;
    c->table = wide ? 32 : 1;
    c->table_size = (clusters + 2 + (wide ? 127 : 255)) / (wide ? 128 : 256);
    c->root = c->table + 2 * c->table_size;
    c->data = c->root + (wide ? 0 : 32);
    c->sectors = c->data + clusters * 2;
    c->b = (unsigned char *)calloc(c->sectors, 512);
    p = c->b;
    fat_put(p + 11, 2, 512);
    p[13] = 2;
    fat_put(p + 14, 2, c->table);
    p[16] = 2;
    fat_put(p + 17, 2, wide ? 0 : 512);
    fat_put(p + 32, 4, c->sectors);
    fat_put(p + (wide ? 36 : 22), wide ? 4 : 2, c->table_size);
    if (wide) {
        fat_put(p + 44, 4, 2);
        fat_put(p + 48, 2, 1);
        fat_put(p + 512, 4, 0x41615252);
        fat_put(p + 512 + 488, 4, 1234);
    }
    p[wide ? 0x41 : 0x25] = 1; /* not unmounted */
    fat_put(p + 510, 2, 0xaa55);
    next_is(c, 0, end);
    next_is(c, 1, end);
    if (wide) {
        next_is(c, 2, end);
    }
    p = entry(root_of(c), "A       TXT", 0x20, 3, 2500);
    p = entry(p, "Along name\0", 0x0f, 0, 0xffffffff);
    entry(p, "SUB        ", 0x10, 6, 0);
    next_is(c, 3, 4);
    next_is(c, 4, 5);
    next_is(c, 5, end);
    next_is(c, 6, end);
    p = entry(cluster_at(c, 6), ".          ", 0x10, 6, 0);
    p = entry(p, "..         ", 0x10, 0, 0);
    entry(p, "B       TXT", 0x20, 7, 2048);
    next_is(c, 7, 9);
    next_is(c, 9, end);
}

static unsigned int marked(const Card *c)
{
    return c->b[c->wide ? 0x41 : 0x25];
}

static void both(int wide)
{
    Card c;
    unsigned char *before;
    unsigned int end = wide ? 0xfffffff : 0xffff;

    /* nothing wrong: only the mark goes */
    card_new(&c, wide);
    CHECK(fat_check(card_sector, &c) == FAT_CLEAN);
    CHECK(marked(&c) == 0 && next_of(&c, 4, 0) == 5 && next_of(&c, 9, 1) == end);
    /* and then it is not looked at again, unless somebody asks for it */
    c.writes = 0;
    next_is(&c, 100, 101);
    CHECK(fat_check(card_sector, &c) == FAT_CLEAN && !c.writes && next_of(&c, 100, 0) == 101);
    CHECK(fat_check_as(card_sector, &c, 1) == 1 && !next_of(&c, 100, 0));
    CHECK(fat_check_as(card_sector, &c, 1) == FAT_CLEAN);
    next_is(&c, 100, 101);
    /* as with the table's own mark */
    fat_put(c.b + c.table * 512 + (wide ? 4 : 2), wide ? 4 : 2, wide ? 0x7ffffff : 0x7fff);
    CHECK(fat_check(card_sector, &c) > 0 && next_of(&c, 1, 0) == end && next_of(&c, 100, 1) == 0);
    free(c.b);

    /* clusters of no file, a bad one stays */
    card_new(&c, wide);
    next_is(&c, 200, 201);
    next_is(&c, 201, end);
    next_is(&c, 300, end - 8);
    CHECK(fat_check(card_sector, &c) == 1);
    CHECK(!next_of(&c, 200, 0) && !next_of(&c, 201, 1) && next_of(&c, 300, 0) == end - 8);
    CHECK(next_of(&c, 3, 0) == 4 && next_of(&c, 7, 0) == 9);
    CHECK(!wide || fat_get(c.b + 512 + 488, 4) == 0xffffffff);
    free(c.b);

    /* A.TXT breaks off after two clusters */
    card_new(&c, wide);
    next_is(&c, 5, 0);
    CHECK(fat_check(card_sector, &c) == 2);
    CHECK(fat_get(root_of(&c) + 28, 4) == 2048 && next_of(&c, 4, 0) == end && fat_get(root_of(&c) + 26, 2) == 3);
    free(c.b);

    /* it has a size, but no cluster; B.TXT has too many */
    card_new(&c, wide);
    fat_put(root_of(&c) + 26, 2, 0);
    fat_put(cluster_at(&c, 6) + 64 + 28, 4, 1000);
    CHECK(fat_check(card_sector, &c) > 0);
    CHECK(fat_get(root_of(&c) + 28, 4) == 0 && !next_of(&c, 3, 0) && !next_of(&c, 5, 0));
    CHECK(next_of(&c, 7, 0) == end && !next_of(&c, 9, 0));
    free(c.b);

    /* the second copy of the table */
    card_new(&c, wide);
    fat_put(c.b + (c.table + c.table_size) * 512 + 4 * (wide ? 4 : 2), 2, 77);
    CHECK(fat_check(card_sector, &c) == 1 && next_of(&c, 4, 1) == 5);
    free(c.b);

    /* two files in one place, a folder that is none, one without its end, a
     * sector that cannot be read: nothing is written */
#define LEAVES_ALONE(result)                                   \
    before = (unsigned char *)malloc(c.sectors * 512);         \
    memcpy(before, c.b, c.sectors * 512);                      \
    CHECK(fat_check(card_sector, &c) == result);               \
    CHECK(!c.writes && !memcmp(before, c.b, c.sectors * 512)); \
    free(before);                                              \
    free(c.b)
    card_new(&c, wide);
    next_is(&c, 9, 4);
    fat_put(cluster_at(&c, 6) + 64 + 28, 4, 4000);
    LEAVES_ALONE(FAT_BROKEN);
    card_new(&c, wide);
    memset(cluster_at(&c, 6), 'x', 512);
    LEAVES_ALONE(FAT_BROKEN);
    card_new(&c, wide);
    next_is(&c, 6, 0);
    LEAVES_ALONE(FAT_BROKEN);
    card_new(&c, wide);
    next_is(&c, 200, end);
    c.fail_at = (int)(c.data + 4 * 2);
    LEAVES_ALONE(FAT_UNREADABLE);
}

void test_fatcheck(void)
{
    Card c;

    both(0);
    both(1);
    card_new(&c, 0);
    c.b[510] = 0;
    CHECK(fat_check(card_sector, &c) == FAT_UNKNOWN && !c.writes);
    free(c.b);
}
