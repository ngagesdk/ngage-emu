/* Which files PhantomOS' updater takes (device/phantomos/ui/upnames.h). */
#include "../device/phantomos/ui/upnames.h"
#include "test.h"

void test_upnames(void)
{
    /* As in nglinux.zip: one that is refused stops every update */
    static const char *const ours[] = {
        "System/Programs/SharedDataServer.exe", "ngboot/ngboot.exe", "ngboot/repair.exe", "ngboot/image.bin", "ngboot/qd.bin",
        "nglinux/START-HERE.md", "nglinux/update.py", "nglinux/update.bat", "nglinux/drive.py", "nglinux/drive.bat",
        "nglinux/README.md", "nglinux/LICENSE.md",
        "nglinux/THIRD-PARTY-NOTICES.md", "nglinux/BUILD-INFO.txt", "nglinux/licenses/GPL-2.0.txt", "nglinux/words/en.ngw",
        "nglinux/link/gamecomms_v10.dll", "nglinux/bin/busybox", "nglinux/bin/gnuboy", "nglinux/bin/profile"
    };
    static const char *const theirs[] = {
        "nglinux/settings.txt", "nglinux/contacts.txt", "nglinux/Messages.TXT", "nglinux/calls.txt", "nglinux/bt.txt",
        "nglinux/link/account.txt", "nglinux/LINK/bridge.txt", "nglinux/notes/1.txt", "nglinux/Saves/a/b.dat", "nglinux/games/a",
        "nglinux/arena/online"
    };
    static const char *const never[] = {
        "autoexec.bat", "GB/a.gb", "ngboot/../System/a", "ngboot/", "ngboot\\a", "nglinux/a:b", "nglinux/a\nb", ""
    };
    unsigned int i;

    for (i = 0; i < sizeof ours / sizeof ours[0]; i++) {
        CHECK_EQ(ours[i], update_allowed(ours[i]) && !update_owned(ours[i]), 1);
    }
    for (i = 0; i < sizeof theirs / sizeof theirs[0]; i++) {
        CHECK_EQ(theirs[i], update_owned(theirs[i]), 1);
    }
    for (i = 0; i < sizeof never / sizeof never[0]; i++) {
        CHECK_EQ(never[i], update_allowed(never[i]), 0);
    }
}
