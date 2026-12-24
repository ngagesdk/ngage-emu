// ngreset: wipes the phone's internal memory (C:) from the memory card at
// start-up, without a key press, for a phone that stops at a white screen.
//
// The N-Gage QD's firmware has such a reset built in (green, * and 3 held at
// power-on): its EStart erases all 64 blocks of C: and then formats it. The
// first N-Gage's firmware has no such key check, so this does the same from
// the card.
//
// How it gets to run: early in the start-up, Starter starts
// "SharedDataServer.exe" without a path, and the loader looks in
// \System\Programs\ on C: and E: before Z:. So the file of that name on the
// card, this program, runs in place of the one in the ROM, and the start-up
// waits for it. That happens before any recognizer is loaded, and also when
// C: cannot be opened and EStart has put a RAM drive in its place, where the
// phone restarts long before it would load a recognizer.
//
// What it does: with E:\ngreset\armed.txt on the card it asks for a format
// of C:, erases C: when it is the flash drive, removes that file, so that
// the card wipes only once, and restarts the phone. EStart then finds no
// file system on C:, reads the request and formats C: itself. Without the
// file it starts the ROM's SharedDataServer.exe and the phone starts as
// usual.
//
// The request is the "AUX start-up reason" 105. EStart formats a C: that it
// cannot open for that value only. The modem side keeps it in its permanent
// memory, which HelperDrv reaches, and the start-up sets it back to 100 once
// it has a working C:.
#include <e32base.h>
#include <e32hal.h>
#include <e32std.h>
#include <e32svr.h>
#include <f32file.h>

/* The SDK's _LIT says "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }

_LIT(KArmed, "E:\\ngreset\\armed.txt");
_LIT(KBegun, "E:\\ngreset\\begun.txt"); // armed.txt while the wipe runs
_LIT(KLogFile, "E:\\ngreset\\log.txt");
_LIT(KRomServer, "Z:\\System\\Programs\\SharedDataServer.exe");

_LIT(KWiping, "WIPING C:");
_LIT(KFormatting, "FORMAT C:");

const TInt KShowTime = 1000000;       // the last screen, us
const TInt KFormatC = 105;            // AUX start-up reason: format C:
const TInt KBlocks = 64;              // C: is 64 blocks
const TInt KBlockSize = 0x10000;      // of 64 KB
const TInt KAnswerTime = 5 * 1000000; // for the modem side's answer, us
const TInt KStoreTime = 2 * 1000000;  // for it to store the request, us
const TInt KStoreTries = 3;
const TInt KInternalDrive = 0; // C: as a local drive

// The screen as the QD shows it: black grows from the left edge over the
// whole screen, and the text in the middle is inverted where it is covered.
// Drawn straight into the frame buffer (12-bit colour, 16 bits a pixel), as
// the window server's own drawing needs more of the phone than runs here.
const TInt KFrameOffset = 0x20; // the pixels start after the palette
const TInt KGlyphWidth = 5;
const TInt KGlyphHeight = 7;
const TInt KGlyphScale = 2;

struct TGlyph
{
    TText iChar;
    TUint8 iRows[KGlyphHeight]; // bit 4 is the left pixel
};

static const TGlyph KGlyphs[] = {
    { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
    { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
    { 'I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
    { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
    { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A } },
    { ':', { 0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00 } },
};

// Whether the text has ink at aX, aY of its own box, unscaled.
static TBool Ink(const TDesC &aText, TInt aX, TInt aY)
{
    TInt cell = aX / (KGlyphWidth + 1);
    TInt column = aX % (KGlyphWidth + 1);
    if (column == KGlyphWidth) {
        return EFalse;
    }
    for (TUint i = 0; i < sizeof(KGlyphs) / sizeof(KGlyphs[0]); i++) {
        if (KGlyphs[i].iChar == aText[cell]) {
            return (KGlyphs[i].iRows[aY] >> (KGlyphWidth - 1 - column)) & 1;
        }
    }
    return EFalse; // a space
}

static void ShowProgress(const TDesC &aText, TInt aPercent)
{
    TPckgBuf<TScreenInfoV01> info;
    UserSvr::ScreenInfo(info);
    if (!info().iScreenAddressValid) {
        return;
    }
    TUint16 *pixel = (TUint16 *)((TUint8 *)info().iScreenAddress + KFrameOffset);
    TInt width = info().iScreenSize.iWidth;
    TInt height = info().iScreenSize.iHeight;
    TInt covered = width * aPercent / 100;
    TInt textWidth = aText.Length() * (KGlyphWidth + 1) * KGlyphScale;
    TInt textHeight = KGlyphHeight * KGlyphScale;
    TInt left = (width - textWidth) / 2;
    TInt top = (height - textHeight) / 2;
    for (TInt y = 0; y < height; y++) {
        for (TInt x = 0; x < width; x++) {
            TInt tx = x - left;
            TInt ty = y - top;
            TBool dark = x < covered;
            if (tx >= 0 && tx < textWidth && ty >= 0 && ty < textHeight &&
                Ink(aText, tx / KGlyphScale, ty / KGlyphScale)) {
                dark = !dark;
            }
            *pixel++ = (TUint16)(dark ? 0x000 : 0xFFF);
        }
    }
    TRawEvent redraw;
    redraw.Set(TRawEvent::ERedraw);
    UserSvr::AddEvent(redraw);
}

class RHelper : public RBusLogicalChannel
{
  public:
    TInt Open()
    {
        TInt r = User::LoadLogicalDevice(_L("HELPER"));
        if (r != KErrNone && r != KErrAlreadyExists) {
            return r;
        }
        return DoCreate(_L("HelperDrv"), TVersion(1, 0, 1), NULL, KNullUnit, NULL, NULL);
    }
    TInt SetReason(TInt aReason) { return DoControl(6, &aReason); }
    TInt Reason();
};

// The stored reason, or an error.
TInt RHelper::Reason()
{
    RTimer timer;
    TInt r = timer.CreateLocal();
    if (r != KErrNone) {
        return r;
    }
    TRequestStatus answer, late;
    timer.After(late, KAnswerTime);
    DoRequest(1, answer);
    User::WaitForRequest(answer, late);
    if (answer == KRequestPending) {
        // The driver has no cancel. The program ends or restarts the phone
        // next, so the request is left behind.
        r = KErrTimedOut;
    } else {
        timer.Cancel();
        User::WaitForRequest(late);
        r = answer.Int();
    }
    timer.Close();
    return r;
}

class TReset
{
  public:
    TReset() : iLogOpen(EFalse) {}
    void Run();

  private:
    void Log(TRefByValue<const TDesC> aFmt, ...);
    TBool Exists(const TDesC &aName);
    TBool Begin();
    TBool RequestFormat();
    TInt Erase();

    RFs iFs;
    RFile iLog;
    TBool iLogOpen;
};

TBool TReset::Exists(const TDesC &aName)
{
    TEntry entry;
    return iFs.Entry(aName, entry) == KErrNone;
}

void TReset::Log(TRefByValue<const TDesC> aFmt, ...)
{
    VA_LIST list;
    VA_START(list, aFmt);
    TBuf<160> line;
    line.FormatList(aFmt, list);
    VA_END(list);
    RDebug::Print(_L("ngreset: %S"), &line);
    if (!iLogOpen) {
        if (iLog.Open(iFs, KLogFile, EFileWrite | EFileShareAny) != KErrNone &&
            iLog.Create(iFs, KLogFile, EFileWrite | EFileShareAny) != KErrNone) {
            return;
        }
        TInt end = 0;
        iLog.Seek(ESeekEnd, end);
        iLogOpen = ETrue;
    }
    TBuf8<162> l8;
    l8.Copy(line);
    l8.Append(_L8("\r\n"));
    iLog.Write(l8);
    iLog.Flush();
}

// Renames the file that arms the card. That proves that the card can be
// written: one that cannot be disarmed must not wipe, as it would do so at
// every start. A wipe that was cut short left the file renamed already.
TBool TReset::Begin()
{
    TInt r = iFs.Replace(KArmed, KBegun);
    if (r == KErrNone || (r == KErrNotFound && Exists(KBegun))) {
        return ETrue;
    }
    Log(_L("cannot rename armed.txt (%d), C: left alone. Is the card locked?"), r);
    return EFalse;
}

// Stores the request for a format of C: and reads it back. C: must not be
// erased without it: EStart would leave it unformatted.
TBool TReset::RequestFormat()
{
    RHelper helper;
    TInt r = helper.Open();
    if (r != KErrNone) {
        Log(_L("cannot open HelperDrv (%d), C: left alone"), r);
        return EFalse;
    }
    TInt reason = 0;
    for (TInt i = 0; i < KStoreTries && reason != KFormatC && reason != KErrTimedOut; i++) {
        r = helper.SetReason(KFormatC);
        User::After(KStoreTime);
        reason = helper.Reason();
    }
    helper.Close();
    if (reason != KFormatC) {
        Log(_L("the request to format C: was not stored (%d, reads %d), C: left alone"), r, reason);
        return EFalse;
    }
    return ETrue;
}

// Erases C: below its file system, as the QD's EStart does.
TInt TReset::Erase()
{
    TBusLocalDrive drive;
    TBool changed = EFalse;
    TInt r = drive.Connect(KInternalDrive, changed);
    if (r != KErrNone) {
        return r;
    }
    ShowProgress(KWiping, 0);
    for (TInt i = 0; i < KBlocks; i++) {
        TInt e = drive.Format(TInt64(i * KBlockSize), KBlockSize);
        if (e != KErrNone) {
            r = e; // the other blocks still go
        }
        ShowProgress(KWiping, (i + 1) * 100 / KBlocks);
    }
    drive.Disconnect();
    return r;
}

void TReset::Run()
{
    if (iFs.Connect() != KErrNone) {
        return;
    }
    if (!Exists(KArmed) && !Exists(KBegun)) {
        iFs.Close();
        return;
    }
    TDriveInfo info;
    TInt r = iFs.Drive(info, EDriveC);
    TBool flash = r == KErrNone && info.iType == EMediaFlash;
    if (flash) {
        Log(_L("started, C: opens, wiping it"));
    } else {
        Log(_L("started, C: does not open, asking for a format"));
    }
    // Power may fail at any point. Until C: is erased the card stays armed
    // and wipes again at the next start; from then on the stored request
    // makes the phone format C: without the card.
    if (Begin() && RequestFormat()) {
        r = flash ? Erase() : KErrNone;
        TInt disarmed = iFs.Delete(KBegun);
        Log(_L("erased %d (%d), disarmed (%d), restarting"), flash, r, disarmed);
        // The format itself runs in EStart after the restart, before it
        // mounts the card, so it cannot show its progress.
        ShowProgress(KFormatting, 100);
        User::After(KShowTime);
        iLog.Close();
        iFs.Close();
        UserSvr::ResetMachine(EStartupWarmReset);
        User::After(KAnswerTime);
        return;
    }
    iLog.Close();
    iFs.Close();
}

// Starts the program this one stands in for. The command line tells it whom
// to signal when it is ready.
static void StartRomServer()
{
    TBuf<256> command;
    RProcess process;
    process.CommandLine(command);
    if (process.Create(KRomServer, command) == KErrNone) {
        process.SetProtected(ETrue);
        process.Resume();
        process.Close();
    }
}

GLDEF_C TInt E32Main()
{
    TReset reset;
    reset.Run();
    StartRomServer();
    return KErrNone;
}
