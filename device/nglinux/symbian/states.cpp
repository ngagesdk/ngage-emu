/* What Symbian's SystemAgent says about the phone's state. For phone_state() in
 * servers.h, run on Symbian; "unknown" (-19) is left out. */
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <saclient.h>

int main(int, char **)
{
    User::After(3000000);
    RSystemAgent a;
    RDebug::Print(_L("connect %d"), a.Connect());
    for (TInt i = 0; i < 48; i++) {
        TUid u = { 0x100052c5 + i };
        TInt s = a.GetState(u);
        if (s != -19) {
            RDebug::Print(_L("state %x %d"), u.iUid, s);
        }
    }
    for (TInt k = 0; k < 7; k++) {
        TUid u = { 0x101f5ce1 + k };
        TInt s = a.GetState(u);
        if (s != -19) {
            RDebug::Print(_L("state %x %d"), u.iUid, s);
        }
    }
    a.Close();
    RDebug::Print(_L("end"));
    return 0;
}
