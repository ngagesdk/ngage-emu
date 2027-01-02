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
// With NGRESET_REPAIR it is repair.exe of PhantomOS's ngboot, which PhantomOS's Repair
// starts through the card. If armed.txt begins with "save" or "only", it first
// copies C: to E:\\ngreset\\C, file by file. If a C: that opens cannot be copied,
// nothing is wiped. "only" ends there. PhantomOS has put the flash of C: into
// C.bin by then, for a C: that does not open (medint.pdd lets nobody read it).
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

#ifdef NGRESET_REPAIR
_LIT(KSaved, "E:\\ngreset\\C\\");
_LIT(KSaving, "SAVING C:");
const TInt KRoom = 0x100000; // that must stay free on the card
#endif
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
    { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
    { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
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
#ifdef NGRESET_REPAIR
    TReset() : iFiles(0), iFailed(0), iError(KErrNone), iLogOpen(EFalse) {}
#else
    TReset() : iLogOpen(EFalse) {}
#endif
    void Run();

  private:
    void Log(TRefByValue<const TDesC> aFmt, ...);
    TBool Exists(const TDesC &aName);
    TBool Begin();
    TBool RequestFormat();
    TInt Erase();
#ifdef NGRESET_REPAIR
    TInt SaveFile(const TDesC &aFrom, const TDesC &aTo);
    void SaveFolder(TInt aDepth);
    TBool Save(TBool aOpens);
    TBool Asked(const TDesC8 &aWord);
    TBool SavedIfAsked(TBool aOpens);

    TFileName iFrom, iTo; // the folders that SaveFolder is in, with a slash at the end
    TBuf8<0x4000> iData;
    TInt iFiles, iFailed, iError;
#endif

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

#ifdef NGRESET_REPAIR
// Whether the file that arms the card begins with that.
TBool TReset::Asked(const TDesC8 &aWord)
{
    RFile f;
    TBuf8<8> b;
    if (f.Open(iFs, KBegun, EFileRead | EFileShareAny) != KErrNone) {
        return EFalse;
    }
    f.Read(b, aWord.Length());
    f.Close();
    return b == aWord;
}

TInt TReset::SaveFile(const TDesC &aFrom, const TDesC &aTo)
{
    RFile from, to;
    TInt r = from.Open(iFs, aFrom, EFileRead | EFileShareReadersOnly);
    if (r != KErrNone) { // somebody writes it
        r = from.Open(iFs, aFrom, EFileRead | EFileShareAny);
    }
    if (r != KErrNone) {
        return r;
    }
    r = to.Replace(iFs, aTo, EFileWrite);
    if (r == KErrNone) {
        do {
            r = from.Read(iData);
            if (r == KErrNone && iData.Length()) {
                r = to.Write(iData);
            }
        } while (r == KErrNone && iData.Length());
        to.Close();
    }
    from.Close();
    return r;
}

// Everything in iFrom, to iTo. A file that cannot be read does not stop it; a
// card that is full does.
void TReset::SaveFolder(TInt aDepth)
{
    RDir dir;
    TEntry *entry = new TEntry; // too big for the stack at each level
    if (!entry) {
        iError = KErrNoMemory;
        return;
    }
    TInt r = iFs.MkDirAll(iTo);
    if (r == KErrAlreadyExists) {
        r = KErrNone;
    }
    if (r != KErrNone) {
        iError = r;
    } else if (dir.Open(iFs, iFrom, KEntryAttMatchMask) == KErrNone) {
        TInt from = iFrom.Length(), to = iTo.Length();
        while (iError == KErrNone && dir.Read(*entry) == KErrNone) {
            if (to + entry->iName.Length() + 1 > KMaxFileName) {
                iFailed++;
                continue;
            }
            iFrom.Append(entry->iName);
            iTo.Append(entry->iName);
            if (entry->IsDir() && aDepth) {
                iFrom.Append('\\');
                iTo.Append('\\');
                SaveFolder(aDepth - 1);
            } else {
                r = entry->IsDir() ? KErrTooBig : SaveFile(iFrom, iTo);
                if (r == KErrDiskFull) {
                    iError = r;
                } else if (r != KErrNone) {
                    iFailed++;
                    TPtrC name = iFrom.Right(100);
                    Log(_L("not saved (%d): %S"), r, &name);
                } else {
                    iFiles++;
                }
            }
            iFrom.SetLength(from);
            iTo.SetLength(to);
        }
        dir.Close();
    }
    delete entry;
}

// Copies the files of C: to the card. False if C: must not be wiped now.
TBool TReset::Save(TBool aOpens)
{
    TVolumeInfo card;
    if (!aOpens) {
        Log(_L("no files to save"));
        return ETrue;
    }
    TInt r = iFs.Volume(card, EDriveE);
    if (r != KErrNone || card.iFree < TInt64(KBlocks * KBlockSize + KRoom)) {
        Log(_L("the card has no room for a copy of C: (%d), C: left alone"), r);
        return EFalse;
    }
    ShowProgress(KSaving, 0);
    iFrom = _L("C:\\");
    iTo = KSaved;
    SaveFolder(16);
    ShowProgress(KSaving, 100);
    Log(_L("saved %d files, %d not (%d)"), iFiles, iFailed, iError);
    return iError == KErrNone;
}

// True if C: may be wiped now.
TBool TReset::SavedIfAsked(TBool aOpens)
{
    TBool only = Asked(_L8("only"));
    if (!only && !Asked(_L8("save"))) {
        return ETrue;
    }
    if (Save(aOpens) && !only) {
        // If the power fails from here on, the next start must not put a copy
        // of an erased C: in place of this one
        RFile f;
        TInt r = f.Replace(iFs, KBegun, EFileWrite);
        if (r == KErrNone) {
            r = f.Write(_L8("wipe"));
            f.Close();
        }
        if (r == KErrNone) {
            return ETrue;
        }
        Log(_L("cannot write to the card (%d), C: left alone"), r);
    }
    iFs.Delete(KBegun);
    return EFalse;
}
#endif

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
        Log(_L("started, C: opens"));
    } else {
        Log(_L("started, C: does not open"));
    }
    // Power may fail at any point. Until C: is erased the card stays armed
    // and wipes again at the next start; from then on the stored request
    // makes the phone format C: without the card.
    TBool go = Begin();
#ifdef NGRESET_REPAIR
    go = go && SavedIfAsked(flash);
#endif
    if (go && RequestFormat()) {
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

#ifndef NGRESET_REPAIR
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
#endif

GLDEF_C TInt E32Main()
{
    TReset *reset = new TReset; // too big for the stack
    if (reset) {
        reset->Run();
        delete reset;
    }
#ifndef NGRESET_REPAIR
    StartRomServer();
#endif
    return KErrNone;
}
