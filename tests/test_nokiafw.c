/* Nokia firmware file reader, on a small made-up file in the real format. */
#include "nokiafw.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static size_t put_be(u8 *p, u32 v, int n)
{
    int i;
    for (i = n - 1; i >= 0; i--, v >>= 8) {
        p[i] = (u8)v;
    }
    return (size_t)n;
}

static u8 sum8(const u8 *p, size_t n)
{
    u8 s = 0;
    while (n--) {
        s = (u8)(s + *p++);
    }
    return s;
}

/* Header with a name, a loader segment of one 4-byte chunk, then one data
 * block of 6 bytes at pa. Returns the size. */
static size_t make_file(u8 *f, u32 pa)
{
    static const u8 data[6] = { 1, 2, 3, 4, 5, 6 };
    size_t p = 0, h;
    f[p++] = 0xA2;
    p += put_be(f + p, 4 + 2 + 5, 4);
    p += put_be(f + p, 1, 4);
    f[p++] = 0xC3;
    f[p++] = 5;
    memcpy(f + p, "TEST", 5);
    p += 5;
    f[p++] = 0x25;
    memset(f + p, 0, 14);
    put_be(f + p + 5, 4, 4);
    p += 14;
    f[p++] = 0x20;
    p += put_be(f + p, 4, 4);
    f[p] = (u8)(0xFF - sum8(f + p - 4, 4));
    p++;
    memcpy(f + p, "LOAD", 4);
    p += 4;
    h = p;
    f[p++] = 0x14;
    p += put_be(f + p, pa, 4);
    f[p++] = (u8)-sum8(data, 6);
    p += put_be(f + p, 6, 3);
    f[p] = (u8)(0xFF - sum8(f + h + 1, 8));
    p++;
    memcpy(f + p, data, 6);
    p += 6;
    return p;
}

/* One 4-byte chunk of a Bluetooth module's firmware. */
static size_t put_chunk(u8 *f, const char *data)
{
    f[0] = 0x20;
    put_be(f + 1, 4, 4);
    f[5] = 0xFF - 4;
    memcpy(f + 6, data, 4);
    return 10;
}

/* The same as the RH-29's MCU file has it: the length alone, then the chunks
 * between the data blocks. */
static size_t make_file_qd(u8 *f, u32 pa)
{
    u8 old[128];
    size_t n = make_file(old, pa), p = 16;
    memcpy(f, old, p); /* the header */
    f[p++] = 0x21;
    p += put_be(f + p, 8, 4);
    f[p++] = 0xFF - 8;
    p += put_chunk(f + p, "LOAD");
    memcpy(f + p, old + n - 16, 16); /* the data block */
    p += 16;
    p += put_chunk(f + p, "MORE");
    return p;
}

void test_nokiafw(void)
{
    static u8 bt[NG_BT_FW_MAX];
    u8 f[128];
    char err[96];
    NgFwInfo info;
    u8 *image = (u8 *)malloc(NG_FLASH_IMAGE_SIZE);
    const NgModel *nem = ng_model(NG_MODEL_NEM4), *qd = ng_model(NG_MODEL_RH29);
    size_t n = make_file(f, 0x02000010u);

    CHECK_EQ("chip 1 offset", ng_model_offset(nem, 0x02000010u), 0x00800010);
    CHECK_EQ("no chip 3", ng_model_offset(nem, 0x06000000u), -1);
    CHECK_EQ("past a chip", ng_model_offset(nem, 0x00800000u), -1);
    CHECK_EQ("QD's chip 0", ng_model_offset(qd, 0x00FF0000u), 0x00FF0000);
    CHECK_EQ("QD's chip 1", ng_model_offset(qd, 0x02400000u), 0x01400000);
    CHECK_EQ("QD has no chip 2", ng_model_offset(qd, 0x04000000u), -1);
    CHECK_EQ("good file", ng_fw_check(f, n, &info, err, sizeof err), 1);
    CHECK_EQ("has loader", info.has_loader, 1);
    CHECK_EQ("one block", info.blocks, 1);
    CHECK_EQ("name", strcmp(info.name, "TEST"), 0);
    if (image) {
        memset(image, 0xFF, NG_FLASH_IMAGE_SIZE);
        ng_fw_apply(f, n, nem, image);
        CHECK_EQ("written", image[0x00800010 + 5], 6);
        CHECK_EQ("rest erased", image[0x00800010 + 6], 0xFF);
        CHECK_EQ("no coded area", ng_fw_decode(image, err, sizeof err), 0);
        {
            /* V4.03's ROM header words at 0x174, and the first coded words
             * of nem440.3c1 with what a phone holds there */
            static const u8 hdr[20] = { 0x00, 0xA0, 0x00, 0x00, 0x00, 0x30, 0x2B, 0x00, 0xC4, 0x0B,
                                        0x00, 0x00, 0xBC, 0x2D, 0x23, 0x61, 0x52, 0x43, 0x04, 0x80 };
            static const u8 coded[8] = { 0xFD, 0x8B, 0x9F, 0xB0, 0x3D, 0x78, 0x4B, 0x3A };
            static const u8 plain[8] = { 0xFE, 0x00, 0x82, 0x6A, 0x01, 0x01, 0x20, 0x20 };
            memcpy(image + 0x174, hdr, sizeof hdr);
            memcpy(image + 0xA000, coded, sizeof coded);
            CHECK_EQ("decodes", ng_fw_decode(image, err, sizeof err), 1);
            CHECK_EQ("plain words", memcmp(image + 0xA000, plain, sizeof plain), 0);
            /* the key words do not matter; the key id and the end do */
            image[0x174 + 12] ^= 1;
            CHECK_EQ("other key words", ng_fw_decode(image, err, sizeof err), 1);
            image[0x174 + 8] ^= 1;
            CHECK_EQ("unknown key id", ng_fw_decode(image, err, sizeof err), -1);
            image[0x174 + 8] ^= 1;
            image[0x174 + 6] = 0x2C; /* end 0x2C3000, past the known ones */
            CHECK_EQ("end too late", ng_fw_decode(image, err, sizeof err), -1);
            image[0x174 + 6] = 0x2B;
            image[0x174 + 5] = 0x10; /* V3.47's end, 0x2B1000 */
            memcpy(image + 0xA000, coded, sizeof coded);
            CHECK_EQ("earlier end", ng_fw_decode(image, err, sizeof err), 1);
            CHECK_EQ("same words", memcmp(image + 0xA000, plain, sizeof plain), 0);
        }
        free(image);
    }
    {
        static const char lprf[] = "V 4_06\n28-09-00\nLPRF\n(c) NMP.", nem4[] = "V 4.03\n26-11-2003\nNEM-4\n(c) NMP.",
                          rh29[] = "V SLSW_4_10\n03-09-2004\nRH-29\n(c) NMP.", bare[] = "\nNEM-4\n(c) NMP",
                          no_v[] = "4.03\n26-11-2003\nNEM-4\n(c) NMP";
        NgFwVersion v;
        u8 rom[256];
        memset(rom, 0xFF, sizeof rom);
        memcpy(rom + 3, lprf, sizeof lprf);
        CHECK_EQ("the Bluetooth module's version is not the phone's", ng_fw_version(rom, sizeof rom, &v), 0);
        CHECK_EQ("no model then", v.model[0], 0);
        memcpy(rom + 100, nem4, sizeof nem4);
        CHECK_EQ("version text", ng_fw_version(rom, sizeof rom, &v), 1);
        CHECK_EQ("model", strcmp(v.model, "NEM-4"), 0);
        CHECK_EQ("version", strcmp(v.version, "4.03"), 0);
        CHECK_EQ("date", strcmp(v.date, "26-11-2003"), 0);
        CHECK_EQ("cut short", ng_fw_version(rom, 100 + sizeof nem4 - 3, &v), 0);
        memcpy(rom + 100, rh29, sizeof rh29);
        CHECK_EQ("QD version text", ng_fw_version(rom, sizeof rom, &v), 1);
        CHECK_EQ("QD model", strcmp(v.model, "RH-29"), 0);
        CHECK_EQ("QD version", strcmp(v.version, "SLSW_4_10"), 0);
        {
            /* what the phone shows, UTF-16 at an odd place, comes first */
            static const char shown[] = "V 04.60\\n20-10-2005\\nRH-29\\n(c)NMP";
            size_t k;
            for (k = 0; k < sizeof shown; k++) {
                rom[151 + 2 * k] = (u8)shown[k];
                rom[152 + 2 * k] = 0;
            }
            CHECK_EQ("UTF-16 version text", ng_fw_version(rom, sizeof rom, &v), 1);
            CHECK_EQ("the version shown", strcmp(v.version, "04.60"), 0);
            CHECK_EQ("its date", strcmp(v.date, "20-10-2005"), 0);
            CHECK_EQ("its model", strcmp(v.model, "RH-29"), 0);
        }
        CHECK_EQ("at the image's start", ng_fw_version((const u8 *)bare, sizeof bare, &v), 0);
        CHECK_EQ("without V", ng_fw_version((const u8 *)no_v, sizeof no_v, &v), 0);
        CHECK_EQ("nothing", ng_fw_version(rom, 0, &v), 0);
    }
    f[n - 1] ^= 1;
    CHECK_EQ("data damaged", ng_fw_check(f, n, &info, err, sizeof err), 0);
    f[n - 1] ^= 1;
    CHECK_EQ("cut short", ng_fw_check(f, n - 1, &info, err, sizeof err), 0);
    n = make_file(f, 0x01FFFFFCu);
    CHECK_EQ("outside every chip", ng_fw_check(f, n, &info, err, sizeof err), 0);
    n = make_file(f, 0x027FFFFCu);
    CHECK_EQ("crosses a chip end", ng_fw_check(f, n, &info, err, sizeof err), 0);
    n = make_file(f, 0x00010000u);
    CHECK_EQ("either model", ng_fw_check(f, n, &info, err, sizeof err), 1);
    CHECK_EQ("model open", info.hw == NULL, 1);
    n = make_file(f, 0x007FFFFCu);
    CHECK_EQ("in the QD's larger chip", ng_fw_check(f, n, &info, err, sizeof err), 1);
    CHECK_EQ("a QD's file", info.hw == qd, 1);
    n = make_file(f, 0x04000000u);
    CHECK_EQ("in the third chip", ng_fw_check(f, n, &info, err, sizeof err), 1);
    CHECK_EQ("a NEM-4's file", info.hw == nem, 1);
    n = make_file_qd(f, 0x00F00000u);
    CHECK_EQ("interleaved Bluetooth firmware", ng_fw_check(f, n, &info, err, sizeof err), 1);
    CHECK_EQ("its size", info.bt_size, 8);
    CHECK_EQ("its bytes", ng_fw_bt_firmware(f, n, bt) == 8 && !memcmp(bt, "LOADMORE", 8), 1);
    CHECK_EQ("its chunk missing", ng_fw_check(f, n - 10, &info, err, sizeof err), 0);
    f[0] = 0x00;
    CHECK_EQ("not firmware", ng_fw_check(f, n, &info, err, sizeof err), 0);
}
