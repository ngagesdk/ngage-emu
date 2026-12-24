// ngromdump.exe: copies the firmware the phone maps for reading to files on
// the memory card. It runs in user mode and writes nothing but files on E:,
// so it cannot change the phone's flash.
//
// For each window (below, or the lines "start size" in hex of
// E:\ngromdump\ranges.txt) it copies 64 KB at a time into
// E:\ngromdump\<start>.bin. A page that user mode may not read would fault,
// so a helper thread does the copying, page by page, and says how far it
// got: when it is killed by a fault (KERN-EXEC 3, only that thread dies),
// that 4 KB page is filled with FF and listed in the log, and a new helper
// goes on with the next page. E:\ngromdump\log.txt lists every window, the
// pages that could not be read and a CRC-32 of every 64 KB written, so the
// files can be checked on the PC; it is appended to, and each run starts
// with a line "ngromdump: N windows". It also copies Z:\System\Versions\ to
// the card (the firmware's own version files). At the end it writes
// E:\ngromdump\done.txt. ngromdump.mdl starts it only while neither
// done.txt nor started.txt (written first) exists, so a dump that a restart
// cut short is not started again by itself: delete started.txt to retry.
//
// ENOS's window at 0x51400000 is supervisor only on a phone. When
// E:\ngpeek\ngpeek.exe (device/ngpeek) is on the card, ngromdump leaves
// that window out and, after its own windows, runs ngpeek and waits for
// it: ngpeek loads its driver from the card (a line "card" in
// E:\ngpeek\ranges.txt, which ngromdump writes when there is none, and
// without which it does not start ngpeek) and copies the window in
// supervisor mode to E:\ngpeek\dumpNN.bin. Without ngpeek.exe the window
// is tried from user mode, as before.
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <f32file.h>

/* The SDK's _LIT and _LIT8 say "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }
#undef _LIT8
#define _LIT8(name, s) static const TLitC8<sizeof(s)> name = { sizeof(s) - 1, s }

_LIT(KDir, "E:\\ngromdump\\");
_LIT(KLog, "E:\\ngromdump\\log.txt");
_LIT(KRanges, "E:\\ngromdump\\ranges.txt");
_LIT(KDone, "E:\\ngromdump\\done.txt");
_LIT(KStarted, "E:\\ngromdump\\started.txt");
_LIT(KVersions, "Z:\\System\\Versions\\");
_LIT(KPeekDir, "E:\\ngpeek\\");
_LIT(KPeekExe, "E:\\ngpeek\\ngpeek.exe");
_LIT(KPeekRanges, "E:\\ngpeek\\ranges.txt");
_LIT(KPeekStarted, "E:\\ngpeek\\started.txt");
_LIT(KPeekLog, "E:\\ngpeek\\ngpeek.txt");
// flash 0-5 MB through ENOS's window, in supervisor mode, nothing on C:
_LIT8(KPeekDefault, "card\r\ndump 51400000 500000\r\n");
const TUint32 KPeekBytes = 0x500000;

const TInt KPage = 0x1000;
const TInt KChunk = 0x10000;
const TInt KMaxWindows = 16;
// Each unreadable page costs a helper thread that dies with a panic. In the
// emulator, about 770 of them in a row ended in a restart of the phone
// (reason 26, the kernel's), so a window stops after this many.
const TInt KMaxBadPages = 64;

// [ROM] The main ROM (0x50000000, 0x011C0000 bytes, flash 0-7 MB, then
// 0x02000000-0x023FFFFF, then 0x04000000 on), the language pack's
// extension ROM (0x51230000, 0x00140000 bytes as its header says) and
// ENOS's window on flash 0 from 0x51400000 (docs/HARDWARE.md, "Bootstrap
// sequence"; only flash 0-5 MB is mapped there). Pages user mode may not
// read come out as FF.
static const TUint32 KDefault[][2] = {
    { 0x50000000u, 0x011C0000u },
    { 0x51230000u, 0x00140000u },
    { 0x51400000u, 0x00500000u },
};

struct TJob
{
    const TUint8 *iSrc;
    TUint8 *iDst;
    TInt iPages;
    volatile TInt iDone;
};

static TInt CopyThread(TAny *aPtr)
{
    TJob *job = (TJob *)aPtr;
    while (job->iDone < job->iPages) {
        TInt i = job->iDone;
        Mem::Copy(job->iDst + i * KPage, job->iSrc + i * KPage, KPage);
        job->iDone = i + 1;
    }
    return KErrNone;
}

static TUint32 gCrcTable[256];

static void CrcInit()
{
    for (TUint32 n = 0; n < 256; n++) {
        TUint32 c = n;
        for (TInt k = 0; k < 8; k++) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        gCrcTable[n] = c;
    }
}

static TUint32 Crc32(const TUint8 *aData, TInt aLen)
{
    TUint32 c = 0xFFFFFFFFu;
    for (TInt i = 0; i < aLen; i++) {
        c = gCrcTable[(c ^ aData[i]) & 0xFF] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

class TDump
{
  public:
    TDump() : iThreads(0), iLogOpen(EFalse) {}
    void Run();

  private:
    void Log(TRefByValue<const TDesC> aFmt, ...);
    TInt ReadRanges(TUint32 aWin[][2]);
    void DumpWindow(TUint32 aStart, TUint32 aSize, TUint8 *aBuf);
    TInt CopyChunk(const TUint8 *aSrc, TUint8 *aDst, TInt aPages, TUint32 aBad[], TInt &aBadCount);
    void CopyVersions();
    TBool PeekReady();
    void RunPeek();

    RFs iFs;
    RFile iLog;
    TInt iThreads;
    TBool iLogOpen;
};

void TDump::Log(TRefByValue<const TDesC> aFmt, ...)
{
    VA_LIST list;
    VA_START(list, aFmt);
    TBuf<256> line;
    line.FormatList(aFmt, list);
    RDebug::Print(_L("ngromdump: %S"), &line);
    if (!iLogOpen) {
        // appended to, so a run after a restart keeps the earlier log
        if (iLog.Open(iFs, KLog, EFileWrite | EFileShareAny) != KErrNone &&
            iLog.Create(iFs, KLog, EFileWrite | EFileShareAny) != KErrNone) {
            return;
        }
        TInt end = 0;
        iLog.Seek(ESeekEnd, end);
        iLogOpen = ETrue;
    }
    TBuf8<258> l8;
    l8.Copy(line);
    l8.Append(_L8("\r\n"));
    iLog.Write(l8);
    iLog.Flush();
}

// Lines "start size" in hex; returns the number of windows, 0 if the file
// is missing or holds none.
TInt TDump::ReadRanges(TUint32 aWin[][2])
{
    RFile f;
    if (f.Open(iFs, KRanges, EFileRead | EFileShareReadersOnly) != KErrNone) {
        return 0;
    }
    TBuf8<1024> text;
    f.Read(text);
    f.Close();
    TLex8 lex(text);
    TInt n = 0;
    while (n < KMaxWindows) {
        lex.SkipSpace();
        if (lex.Eos()) {
            break;
        }
        TUint32 start, size;
        if (lex.Val(start, EHex) != KErrNone) {
            break;
        }
        lex.SkipSpace();
        if (lex.Val(size, EHex) != KErrNone) {
            break;
        }
        aWin[n][0] = start & ~(TUint32)(KPage - 1);
        aWin[n][1] = (size + KPage - 1) & ~(TUint32)(KPage - 1);
        n++;
    }
    return n;
}

// Copies aPages pages (at most 64 KB); the pages that fault are filled with FF and
// their addresses added to aBad. Returns the number of such pages.
TInt TDump::CopyChunk(const TUint8 *aSrc, TUint8 *aDst, TInt aPages, TUint32 aBad[], TInt &aBadCount)
{
    TJob job;
    job.iSrc = aSrc;
    job.iDst = aDst;
    job.iPages = aPages;
    job.iDone = 0;
    TInt bad = 0;
    while (job.iDone < job.iPages) {
        RThread t;
        TBuf<16> name;
        name.Format(_L("ngrd%d"), iThreads++);
        if (t.Create(name, CopyThread, 0x2000, 0x1000, 0x1000, &job) != KErrNone) {
            // no helper: give up on the rest of the chunk
            for (TInt i = job.iDone; i < job.iPages; i++) {
                Mem::Fill(aDst + i * KPage, KPage, 0xFF);
                aBad[aBadCount++] = (TUint32)(aSrc + i * KPage);
                bad++;
            }
            break;
        }
        TRequestStatus st;
        t.Logon(st);
        t.Resume();
        User::WaitForRequest(st);
        TExitType type = t.ExitType();
        t.Close();
        if (type == EExitKill && st.Int() == KErrNone) {
            break;
        }
        // the page at iDone faulted
        TInt i = job.iDone;
        Mem::Fill(aDst + i * KPage, KPage, 0xFF);
        aBad[aBadCount++] = (TUint32)(aSrc + i * KPage);
        bad++;
        job.iDone = i + 1;
    }
    return bad;
}

void TDump::DumpWindow(TUint32 aStart, TUint32 aSize, TUint8 *aBuf)
{
    TBuf<40> name;
    name.Format(_L("E:\\ngromdump\\%08x.bin"), aStart);
    RFile out;
    TInt r = out.Replace(iFs, name, EFileWrite);
    if (r != KErrNone) {
        Log(_L("window %08x: cannot create %S (%d)"), aStart, &name, r);
        return;
    }
    Log(_L("window %08x-%08x -> %S"), aStart, aStart + aSize - 1, &name);
    TInt badTotal = 0;
    TBool gaveUp = EFalse;
    TUint32 runStart = 0, runEnd = 0;
    for (TUint32 off = 0; off < aSize && !gaveUp; off += KChunk) {
        TInt len = (aSize - off < (TUint32)KChunk) ? (TInt)(aSize - off) : KChunk;
        TUint32 bad[KChunk / KPage];
        TInt nbad = 0;
        badTotal += CopyChunk((const TUint8 *)(aStart + off), aBuf, len / KPage, bad, nbad);
        // log the unreadable pages as runs
        for (TInt i = 0; i < nbad; i++) {
            if (runEnd != 0 && bad[i] == runEnd) {
                runEnd += KPage;
                continue;
            }
            if (runEnd != 0) {
                Log(_L("  not readable: %08x-%08x"), runStart, runEnd - 1);
            }
            runStart = bad[i];
            runEnd = bad[i] + KPage;
        }
        TPtrC8 data(aBuf, len);
        r = out.Write(data);
        if (r != KErrNone) {
            Log(_L("  write error %d at %08x"), r, aStart + off);
            break;
        }
        Log(_L("  %08x crc %08x"), aStart + off, Crc32(aBuf, len));
        if (badTotal >= KMaxBadPages) {
            gaveUp = ETrue;
            Log(_L("  %d pages not readable: window stopped at %08x"), badTotal, aStart + off + len);
        }
    }
    if (runEnd != 0) {
        Log(_L("  not readable: %08x-%08x"), runStart, runEnd - 1);
    }
    out.Close();
    Log(_L("window %08x done: %d of %d pages not readable"), aStart, badTotal, (TInt)(aSize / KPage));
}

void TDump::CopyVersions()
{
    CDir *list = NULL;
    TFileName wild(KVersions);
    wild.Append(_L("*"));
    if (iFs.GetDir(wild, KEntryAttNormal, ESortByName, list) != KErrNone) {
        Log(_L("no %S"), &KVersions);
        return;
    }
    TFileName dir(KDir);
    dir.Append(_L("versions\\"));
    iFs.MkDirAll(dir);
    for (TInt i = 0; i < list->Count(); i++) {
        TFileName src(KVersions), dst(dir);
        src.Append((*list)[i].iName);
        dst.Append((*list)[i].iName);
        RFile in, out;
        if (in.Open(iFs, src, EFileRead | EFileShareReadersOnly) != KErrNone) {
            continue;
        }
        if (out.Replace(iFs, dst, EFileWrite) == KErrNone) {
            TBuf8<512> buf;
            while (in.Read(buf) == KErrNone && buf.Length() > 0) {
                out.Write(buf);
            }
            out.Close();
            Log(_L("copied %S"), &src);
        }
        in.Close();
    }
    delete list;
}

// ngpeek.exe on the card, with a ranges.txt that keeps its driver on the
// card: written here when there is none.
TBool TDump::PeekReady()
{
    TEntry e;
    if (iFs.Entry(KPeekExe, e) != KErrNone) {
        return EFalse;
    }
    RFile f;
    if (f.Open(iFs, KPeekRanges, EFileRead | EFileShareAny) != KErrNone) {
        if (f.Replace(iFs, KPeekRanges, EFileWrite) != KErrNone) {
            return EFalse;
        }
        f.Write(KPeekDefault);
        f.Close();
        return ETrue;
    }
    TBuf8<512> text;
    f.Read(text);
    f.Close();
    if (text.Find(_L8("card")) < 0) {
        Log(_L("E:\\ngpeek\\ranges.txt has no line \"card\": ngpeek not started (it would write its driver to C:)"));
        return EFalse;
    }
    return ETrue;
}

void TDump::RunPeek()
{
    RFile f;
    if (f.Replace(iFs, KPeekStarted, EFileWrite) == KErrNone) {
        f.Write(_L8("started by ngromdump\r\n"));
        f.Close();
    }
    Log(_L("starting %S for ENOS's window in supervisor mode"), &KPeekExe);
    if (iLogOpen) {
        iLog.Flush();
    }
    RProcess p;
    TInt r = p.Create(KPeekExe, KNullDesC);
    if (r != KErrNone) {
        Log(_L("ngpeek: start failed %d"), r);
        return;
    }
    TRequestStatus st;
    p.Logon(st);
    p.Resume();
    User::WaitForRequest(st);
    TExitCategoryName cat = p.ExitCategory();
    Log(_L("ngpeek ended: %d, %S %d"), st.Int(), &cat, p.ExitReason());
    p.Close();
    TBuf8<256> tail;
    if (f.Open(iFs, KPeekLog, EFileRead | EFileShareAny) == KErrNone) {
        TInt size = 0;
        f.Size(size);
        TInt pos = size > tail.MaxLength() ? size - tail.MaxLength() : 0;
        f.Read(pos, tail);
        f.Close();
    }
    Log(tail.Find(_L8("result 0")) >= 0 ? _L("ngpeek: result 0, see E:\\ngpeek\\ngpeek.txt")
                                        : _L("ngpeek: no \"result 0\" in E:\\ngpeek\\ngpeek.txt"));
}

void TDump::Run()
{
    if (iFs.Connect() != KErrNone) {
        return;
    }
    iFs.MkDirAll(KDir);
    RFile started;
    if (started.Replace(iFs, KStarted, EFileWrite) == KErrNone) {
        started.Write(_L8("started\r\n"));
        started.Close();
    }
    CrcInit();
    User::SetJustInTime(EFalse); // a helper that faults just ends
    TUint32 win[KMaxWindows][2];
    TInt n = ReadRanges(win);
    TBool peek = PeekReady();
    if (n == 0) {
        n = sizeof KDefault / sizeof KDefault[0];
        if (peek) {
            n--; // ENOS's window: ngpeek reads it
        }
        for (TInt i = 0; i < n; i++) {
            win[i][0] = KDefault[i][0];
            win[i][1] = KDefault[i][1];
        }
    }
    TUint32 total = peek ? KPeekBytes : 0;
    for (TInt i = 0; i < n; i++) {
        total += win[i][1];
    }
    TVolumeInfo vi;
    TInt64 freeE = iFs.Volume(vi, EDriveE) == KErrNone ? vi.iFree : TInt64(0);
    Log(_L("ngromdump: %d windows, %d bytes; E: has %d bytes free"), n, (TInt)total, (TInt)freeE.Low());
    if (freeE < TInt64((TInt)total + 0x100000)) {
        Log(_L("not enough room on E:, nothing dumped"));
    } else {
        CopyVersions();
        TUint8 *buf = (TUint8 *)User::Alloc(KChunk);
        if (!buf) {
            Log(_L("out of memory"));
        } else {
            for (TInt i = 0; i < n; i++) {
                DumpWindow(win[i][0], win[i][1], buf);
            }
            User::Free(buf);
            if (peek) {
                RunPeek();
            }
            RFile done;
            if (done.Replace(iFs, KDone, EFileWrite) == KErrNone) {
                done.Write(_L8("done\r\n"));
                done.Close();
            }
            Log(_L("all done, %d helper threads"), iThreads);
        }
    }
    if (iLogOpen) {
        iLog.Close();
    }
    iFs.Close();
}

GLDEF_C TInt E32Main()
{
    CTrapCleanup *cleanup = CTrapCleanup::New();
    TDump *dump = new TDump;
    if (dump) {
        dump->Run();
        delete dump;
    }
    delete cleanup;
    return KErrNone;
}
