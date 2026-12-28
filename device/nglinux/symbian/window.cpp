/* A window, its events and the screen. Prints the same lines on Symbian and on
 * Linux with epoc.c, if the same keys are pressed. Ends with the 8 key. */
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <w32std.h>

static void Say(const char *aWhat, TInt a, TInt b = 0, TInt c = 0, TInt d = 0)
{
    TPtrC8 p((const TUint8 *)aWhat);
    TBuf<60> t;
    t.Copy(p);
    RDebug::Print(_L("%S: %d %d %d %d"), &t, a, b, c, d);
}

static void RunL()
{
    RWsSession ws;
    User::LeaveIfError(ws.Connect());
    CWsScreenDevice *screen = new (ELeave) CWsScreenDevice(ws);
    CleanupStack::PushL(screen);
    User::LeaveIfError(screen->Construct());

    RWindowGroup group(ws);
    Say("group", group.Construct(0x1234, ETrue));
    Say("group's number", group.Identifier() > 0);
    TBuf<20> name(_L("window test"));
    Say("name", group.SetName(name));
    group.SetOrdinalPosition(0);
    Say("position", group.OrdinalPosition());

    RWindow window(ws);
    Say("window", window.Construct(group, 0x5678));
    TPoint at = window.Position();
    TSize size = window.Size();
    Say("place", at.iX, at.iY, size.iWidth, size.iHeight);
    Say("size", window.SetSizeErr(TSize(100, 50)));
    window.SetPosition(TPoint(10, 20));
    at = window.Position();
    size = window.Size();
    Say("new place", at.iX, at.iY, size.iWidth, size.iHeight);
    Say("in the group", window.OrdinalPosition());
    Say("colours", window.SetRequiredDisplayMode(EColor4K), window.DisplayMode());
    window.SetExtent(TPoint(0, 0), screen->SizeInPixels());
    size = window.Size();
    Say("extent", size.iWidth, size.iHeight);
    window.Activate();

    size = screen->SizeInPixels();
    Say("screen", size.iWidth, size.iHeight, screen->DisplayMode(), screen->NumScreenModes());
    size = screen->SizeInTwips();
    Say("twips", size.iWidth, size.iHeight);
    TPixelsAndRotation p;
    screen->GetDefaultScreenSizeAndRotation(p);
    Say("rotation", p.iPixelSize.iWidth, p.iPixelSize.iHeight, p.iRotation);
    TInt colours, greys;
    Say("mode", ws.GetDefModeMaxNumColors(colours, greys));
    Say("of so many colours", colours, greys);
    Say("kinds", ws.GetColorModeList(0));
    TTimeIntervalMicroSeconds32 first, next;
    ws.GetKeyboardRepeatRate(first, next);
    Say("repeat", first.Int(), next.Int());
    Say("modifiers", ws.GetModifierState());
    Say("focus", ws.GetFocusWindowGroup() == group.Identifier());

    ws.Flush();
    for (TInt n = 0; n < 60; n++) {
        TRequestStatus status;
        TWsEvent e;
        ws.EventReady(&status);
        User::WaitForRequest(status);
        ws.GetEvent(e);
        TKeyEvent &k = *e.Key();
        if (e.Type() == EEventKey || e.Type() == EEventKeyDown || e.Type() == EEventKeyUp) {
            Say(e.Type() == EEventKey ? "key" : e.Type() == EEventKeyDown ? "down"
                                                                          : "up",
                k.iCode, k.iScanCode, k.iModifiers, k.iRepeats);
            if (e.Type() == EEventKeyUp && k.iScanCode == '8') {
                break;
            }
        } else {
            Say("event", e.Type(), e.Handle(), status.Int());
        }
    }
    window.Close();
    group.Close();
    CleanupStack::PopAndDestroy();
    ws.Close();
}

GLDEF_C TInt E32Main()
{
    CTrapCleanup *cleanup = CTrapCleanup::New();
    TRAPD(r, RunL());
    Say("result", r);
    delete cleanup;
    RDebug::Print(_L("end"));
    return 0;
}
