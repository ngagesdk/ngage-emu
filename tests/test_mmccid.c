/* MMC CID parsing and CRC7. */
#include "mmccid.h"
#include "test.h"

#include <string.h>

void test_mmccid(void)
{
    static const u8 cmd0[5] = { 0x40, 0, 0, 0, 0 };
    static const u8 game_id[NG_CID_BYTES] = { 0x06, 0x00, 0x04, 0x00, 0x0B, 0x37, 0xD8, 0x17,
                                              0xD8, 0x01, 0x18, 0xA9, 0x4A, 0x60, 0x96, 0x6F };
    u8 cid[NG_CID_BYTES];
    char err[96];
    /* the well-known CRC of CMD0 (GO_IDLE_STATE): 0x95 with the end bit */
    CHECK_EQ("crc7 cmd0", (ng_crc7(cmd0, 5) << 1) | 1, 0x95);
    CHECK_EQ("default crc", ng_cid_default[15], ((ng_crc7(ng_cid_default, 15) << 1) | 1));
    CHECK_EQ("30 digits", ng_cid_parse("00 4E47 4E47454D5520 10 00000001 16", cid, err, sizeof err), 1);
    CHECK_EQ("crc added", memcmp(cid, ng_cid_default, NG_CID_BYTES), 0);
    CHECK_EQ("32 digits", ng_cid_parse("004E474E47454D552010000000011645", cid, err, sizeof err), 1);
    CHECK_EQ("bad crc", ng_cid_parse("004E474E47454D552010000000011644", cid, err, sizeof err), 0);
    CHECK_EQ("too short", ng_cid_parse("1234", cid, err, sizeof err), 0);
    /* A game archive's name: words last first, without leading zeros. */
    CHECK_EQ("name id", ng_cid_from_name("Game (v1.0) (MMC-ID 4a60966f-d80118a9-b37d817-6000400).zip", cid), 1);
    CHECK_EQ("name id bytes", memcmp(cid, game_id, NG_CID_BYTES), 0);
    CHECK_EQ("name without id", ng_cid_from_name("Game (v1.0).zip", cid), 0);
    /* A hand-edited ID with a wrong CRC byte: used, the CRC corrected. */
    CHECK_EQ("name id bad crc", ng_cid_from_name("x (MMC-ID 4a60966e-d80118a9-b37d817-6000400)", cid), 2);
    CHECK_EQ("name id crc corrected", memcmp(cid, game_id, NG_CID_BYTES), 0);
    CHECK_EQ("name id serial kept",
             ng_cid_from_name("x (MMC-ID 5678573b-86011234-b7dd975-6000400)", cid) == 2 && cid[10] == 0x12 &&
                 cid[13] == 0x78 && cid[14] == 0x57 && cid[15] == 0xA3,
             1);
    CHECK_EQ("name id too long", ng_cid_from_name("x (MMC-ID 14a60966f-d80118a9-b37d817-6000400)", cid), -1);
    CHECK_EQ("name id not an id", ng_cid_from_name("x (MMC-ID unknown)", cid), -1);
    CHECK_EQ("not hex", ng_cid_parse("004E474E47454D55201000000001164Z", cid, err, sizeof err), 0);
}
