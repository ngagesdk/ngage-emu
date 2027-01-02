/* What a phone with PhantomOS offers another one (device/phantomos/ui/offer.h). */
#include "../device/phantomos/ui/offer.h"
#include "test.h"

void test_offer(void)
{
    static const char good[] = "Log 1/1 #123456 s\ng 181204 524288 1a2b3c4d z\nGame.gb\nA game";
    static const char *const bad[] = {
        "", "Log 1/1 #123456 p\n", "Log 1/2 #123456 s\ng 1 2 1a2b3c4d z\nGame.gb\nA", "Log 1/1 #0 s\ng 1 2 1a2b3c4d z\nGame.gb\nA",
        "Log 1/1 #5 s\nx 1 2 1a2b3c4d z\nGame.gb\nA", "Log 1/1 #5 s\ng 0 2 1a2b3c4d z\nGame.gb\nA", "Log 1/1 #5 s\ng 1 0 1a2b3c4d z\nGame.gb\nA",
        "Log 1/1 #5 s\ng -1 2 1a2b3c4d z\nGame.gb\nA", "Log 1/1 #5 s\ng 99999999999 2 1a2b3c4d z\nGame.gb\nA",
        "Log 1/1 #5 s\ng 1 2 1a2b3c z\nGame.gb\nA", "Log 1/1 #5 s\ng 1 2 1a2b3c4d n\nGame.gb\nA", "Log 1/1 #5 s\ng 1 2 1a2b3c4d z\n",
        "Log 1/1 #5 s\ng 1 2 1a2b3c4d z\nGame.gb\n", "Log 1/1 #5 s\ng 1 2 1a2b3c4d z\n../Game.gb\nA", "Log 1/1 #5 s\ng 1 2 1a2b3c4d z\nE:\\Game.gb\nA",
        "Log 1/1 #5 s\ng 1 2 1a2b3c4d z\n.gb\nA", "Log 1/1 #5 s\ng 1 2 1a2b3c4d z\nGame.exe\nA", "Log 1/1 #5 s\nj 1 2 1a2b3c4d z\nGame.gb\nA",
        "Log 1/1 #5 s\na 1 2 1a2b3c4d z\n..\nA", "Log 1/1 #5 s\na 1 2 1a2b3c4d z\napp.nga.\nA", "Log 1/1 #5 s\na 1 2 1a2b3c4d z\n.nga\nA",
        "Log 1/1 #5 s\na 1 2 1a2b3c4d z\nGame.SIS\nA", "Log 1/1 #5 s\na 1 2 1a2b3c4d z\nGame.app\nA",
        "Log 1/1 #5 s\na 1 2 1a2b3c4d z\na name that is too long for a file on the card.nga\nA",
        "Log 1/1 #5 s\na 1 2 1a2b3c4d z\nclock\nA"
    };
    static const unsigned char sis[20] = { 1, 2, 3, 4, 5, 6, 7, 8, 0x19, 0x04, 0, 0x10 }, app[21] = "0123456789abcdefEPOC", elf[20] = "\177ELF";
    Offer o;
    unsigned int i;

    CHECK_EQ("offer symbian", offer_symbian(sis, 20), 1);
    CHECK_EQ("offer symbian", offer_symbian(app, 20), 1);
    CHECK_EQ("offer symbian", offer_symbian(app, 19), 0);
    CHECK_EQ("offer symbian", offer_symbian(elf, 20), 0);

    CHECK_EQ("offer", offer_read(&o, good), 1);
    CHECK_EQ("offer kind", o.kind, 'g');
    CHECK_EQ("offer id", o.id, 123456);
    CHECK_EQ("offer packed", o.packed, 181204);
    CHECK_EQ("offer whole", o.whole, 524288);
    CHECK_EQ("offer crc", o.crc, 0x1a2b3c4du);
    CHECK_EQ("offer flat", o.flat, 0);
    CHECK_EQ("offer name", strcmp(o.file, "Game.gb"), 0);
    CHECK_EQ("offer name", strcmp(o.title, "A game"), 0);
    CHECK_EQ("offer", offer_read(&o, "Log 1/1 #5 s\na 7 7 1a2b3c4d n\nclock.nga\nClock\n"), 1);
    CHECK_EQ("offer", offer_read(&o, "Log 1/1 #5 s\nj 7 9 1a2b3c4d z\nGame.JAR\nJ"), 1);
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK_EQ("offer", offer_read(&o, bad[i]), 0);
    }
}
