// ngboot.exe: starts another system from the memory card, with Symbian as the
// boot loader. It loads E:\ngboot\image.bin, or qd.bin on an N-Gage QD, into
// memory and a driver from the card that hands the processor to it (ngboot_k.c).
// Nothing is written to the phone's flash; switching the phone off and on brings
// Symbian back.
//
// Built with NGBOOT_AUTOSTART it is SharedDataServer.exe, which Starter runs
// early in the phone's start-up, from the card if it is there (see
// device/ngreset). The phone then starts the image by itself. With a key held,
// or with E:\ngboot\symbian.txt on the card, which it deletes, or if anything
// is wrong it starts the ROM's program of that name, and Symbian goes on.
//
// The log, E:\ngboot\log.txt, ends with "starting" if the image was started.
#include <e32base.h>
#include <e32std.h>
#include <f32file.h>
#include <hal.h>

extern "C" {
#include "ngboot_shared.h"
}
#include "ngboot_dll_image.h"
#include "ngboot_ldd_image.h"

/* The SDK's _LIT says "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }

_LIT(KLogFile, "E:\\ngboot\\log.txt");
_LIT(KNem4Image, "E:\\ngboot\\image.bin");
_LIT(KQdImage, "E:\\ngboot\\qd.bin");
_LIT(KLibs, "E:\\System\\Libs\\");
_LIT(KLddFile, "E:\\System\\Libs\\NGBOOT.LDD");
_LIT(KDllFile, "E:\\System\\Libs\\NGBOOTK.DLL");
_LIT(KChunk, "NGBOOTIMAGE");

#ifdef NGBOOT_AUTOSTART
_LIT(KSymbianOnce, "E:\\ngboot\\symbian.txt");
_LIT(KRepair, "E:\\ngboot\\repair.exe");
_LIT(KRepairAsked, "E:\\ngreset\\armed.txt");
_LIT(KRepairBegun, "E:\\ngreset\\begun.txt");
_LIT(KRomServer, "Z:\\System\\Programs\\SharedDataServer.exe");
static const TUint32 KFlags = NGBOOT_NOT_IF_KEY;
#else
static const TUint32 KFlags = 0;
#endif

// NEM-4. Any other phone gets the image for the QD, if the card has one: the
// driver looks at the chip before it does anything, and starts nothing else.
static const TInt KFirstNGage = 0x101F8C19;

static RFs gFs;
static RFile gLog;
static TInt gMachine;

static TBool IsNem4()
{
    return gMachine == KFirstNGage;
}

static TPtrC ImageFile()
{
    return IsNem4() ? TPtrC(KNem4Image) : TPtrC(KQdImage);
}

static void Log(TRefByValue<const TDesC8> aFmt, ...)
{
    VA_LIST list;
    VA_START(list, aFmt);
    TBuf8<256> b;
    b.FormatList(aFmt, list);
    b.Append(_L8("\r\n"));
    gLog.Write(b);
    gLog.Flush();
}

static TUint32 Rd32(const TUint8 *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((TUint32)p[3] << 24);
}

static void Wr32(TUint8 *p, TUint32 v)
{
    p[0] = (TUint8)v;
    p[1] = (TUint8)(v >> 8);
    p[2] = (TUint8)(v >> 16);
    p[3] = (TUint8)(v >> 24);
}

static TInt WriteFile(const TDesC &aPath, const TDesC8 &aData)
{
    RFile f;
    gFs.MkDirAll(KLibs);
    TInt r = f.Replace(gFs, aPath, EFileWrite);
    if (r == KErrNone) {
        r = f.Write(aData);
        f.Close();
    }
    return r;
}

// Writes the driver to the card with the request patched in.
static TInt WriteDriver(TUint32 aChunk, TUint32 aPages, TUint32 aFlags)
{
    HBufC8 *ldd = HBufC8::New(sizeof ngboot_ldd);
    if (!ldd) {
        return KErrNoMemory;
    }
    TPtr8 p = ldd->Des();
    p.Copy(ngboot_ldd, sizeof ngboot_ldd);
    TUint8 *d = (TUint8 *)p.Ptr();
    TUint32 codeSize = Rd32(d + 0x30), codeOff = Rd32(d + 0x64), slot = 0, sum = 0, o;
    for (o = codeOff; o + sizeof(NgBootRequest) <= codeOff + codeSize && !slot; o += 4) {
        if (Rd32(d + o) == NGBOOT_SLOT_MAGIC) {
            slot = o;
        }
    }
    if (!slot) {
        delete ldd;
        return KErrCorrupt;
    }
    Wr32(d + slot + 4, aChunk);
    Wr32(d + slot + 8, aPages);
    Wr32(d + slot + 12, aFlags);
    for (o = codeOff; o + 4 <= codeOff + codeSize; o += 4) { // iCheckSumCode: sum of the code's words
        sum += Rd32(d + o);
    }
    Wr32(d + 0x18, sum);
    TInt r = WriteFile(KLddFile, p);
    delete ldd;
    return r;
}

// Tells the image the date and time, if it has a place for them.
static void PutTime(TUint8 *aImage, TInt aSize)
{
    TTime now;
    TTimeIntervalSeconds since;
    now.HomeTime();
    if (now.SecondsFrom(TTime(TDateTime(1970, EJanuary, 0, 0, 0, 0, 0)), since) != KErrNone || since.Int() <= 0) {
        return;
    }
    TUint32 s = (TUint32)since.Int();
    for (TInt o = Max(0, aSize - (TInt)NGBOOT_TIME_IN) & ~3; o + 8 <= aSize; o += 4) {
        if (Rd32(aImage + o) == NGBOOT_TIME_MARK && !Rd32(aImage + o + 4)) {
            Wr32(aImage + o + 4, (s >> 24) | ((s >> 8) & 0xFF00u) | ((s << 8) & 0xFF0000u) | (s << 24));
            return;
        }
    }
}

// Where the image has a place for the note of the system before, for ngboot_k.c.
static TUint32 FindNote(const TUint8 *aImage, TInt aSize)
{
    const TInt need = 4 + 4 * NGBOOT_NOTE_WORDS;
    for (TInt o = Max(0, aSize - (TInt)NGBOOT_TIME_IN) & ~3; o + need <= aSize; o += 4) {
        if (Rd32(aImage + o) == NGBOOT_NOTE_MARK && !Rd32(aImage + o + 4)) {
            return (TUint32)(o + 4) << 2;
        }
    }
    return 0;
}

static TInt Run()
{
    RFile f;
    RChunk c;
    TInt size = 0;
    TInt r = f.Open(gFs, ImageFile(), EFileRead | EFileShareAny);
    Log(_L8("machine %08x"), gMachine);
    if (r != KErrNone) {
        Log(IsNem4() ? _L8("E:\\ngboot\\image.bin: %d") : _L8("E:\\ngboot\\qd.bin: %d"), r);
        return r;
    }
    f.Size(size);
    TUint32 pages = ((TUint32)size + NGBOOT_PAGE - 1) / NGBOOT_PAGE;
    Log(_L8("image: %d bytes, %d pages"), size, pages);
    if (!pages || pages > NGBOOT_MAX_PAGES) {
        Log(_L8("at most %d pages"), NGBOOT_MAX_PAGES);
        f.Close();
        return KErrTooBig;
    }
    r = c.CreateGlobal(KChunk, (TInt)(pages * NGBOOT_PAGE), (TInt)(pages * NGBOOT_PAGE));
    if (r != KErrNone) {
        Log(_L8("chunk: %d"), r);
        f.Close();
        return r;
    }
    Mem::FillZ(c.Base(), (TInt)(pages * NGBOOT_PAGE));
    TPtr8 to(c.Base(), size);
    r = f.Read(to, size);
    f.Close();
    if (r == KErrNone && to.Length() != size) {
        r = KErrEof;
    }
    if (r == KErrNone) {
        r = WriteFile(KDllFile, TPtrC8(ngboot_dll, sizeof ngboot_dll));
    }
    if (r == KErrNone) {
        r = WriteDriver((TUint32)c.Base(), pages, KFlags | (IsNem4() ? 0 : NGBOOT_QD) | FindNote(c.Base(), size));
    }
    if (r != KErrNone) {
        Log(_L8("preparing: %d"), r);
        c.Close();
        return r;
    }
    Log(_L8("starting, image at %08x"), (TUint32)c.Base());
    gLog.Close(); // the card must be at rest when Symbian stops
    User::After(2000000);
    PutTime(c.Base(), size);
    r = User::LoadLogicalDevice(KLddFile);
    gLog.Open(gFs, KLogFile, EFileWrite | EFileShareAny);
    TInt end = 0;
    gLog.Seek(ESeekEnd, end);
    Log(_L8("still here, LoadLogicalDevice: %d"), r);
    c.Close();
    return r;
}

// 0 if the log can be written and the image may start.
static TInt Wanted()
{
    TEntry entry;
    if (!IsNem4() && gFs.Entry(KQdImage, entry) != KErrNone) {
        return KErrNotSupported;
    }
#ifdef NGBOOT_AUTOSTART
    if (gFs.Entry(KSymbianOnce, entry) == KErrNone) {
        gFs.Delete(KSymbianOnce);
        return KErrCancel;
    }
    TInt r = gFs.Entry(ImageFile(), entry);
    if (r != KErrNone) {
        return r;
    }
#endif
    return gLog.Replace(gFs, KLogFile, EFileWrite | EFileShareAny);
}

#ifdef NGBOOT_AUTOSTART
// Saves and wipes C: if the card asks for it; the phone restarts then.
static void Repair()
{
    TEntry entry;
    RProcess process;
    TRequestStatus ended;
    if ((gFs.Entry(KRepairAsked, entry) != KErrNone && gFs.Entry(KRepairBegun, entry) != KErrNone) ||
        process.Create(KRepair, KNullDesC) != KErrNone) {
        return;
    }
    process.Logon(ended);
    process.Resume();
    User::WaitForRequest(ended);
    process.Close();
}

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
    TInt r = gFs.Connect();
    if (r == KErrNone) {
        HAL::Get(HALData::EMachineUid, gMachine);
#ifdef NGBOOT_AUTOSTART
        if (IsNem4()) { // not tried on a QD, which has a reset of its own
            Repair();
        }
#endif
        r = Wanted();
        if (r == KErrNone) {
            r = Run();
            gLog.Close();
        }
        gFs.Close();
    }
#ifdef NGBOOT_AUTOSTART
    StartRomServer();
#endif
    return r;
}
