// ngfill.exe: fills the phone's internal memory (C:) with files, to model
// the white screen a real N-Gage shows when C: is full.
//
// With no settings it fills C: completely on its own: first with files of
// 2048 bytes, 64 to a folder (C:\ngfill\dNNN\), as a phone's own messages
// and settings fill it, then C:\ngfill\fillNNNN.bin in 64 KB steps and
// smaller ones until the file server answers KErrDiskFull. It reports C:'s
// free space before and after with RDebug::Print ("ngfill: ...") and in
// E:\ngfill\log.txt. A decimal number in E:\ngfill\leave.txt makes it stop
// that many bytes short of full; one in E:\ngfill\small.txt sets the small
// files' size (0: large files only). Deleting C:\ngfill frees the space.
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <f32file.h>

/* The SDK's _LIT says "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }

_LIT(KLogDir, "E:\\ngfill\\");
_LIT(KLogFile, "E:\\ngfill\\log.txt");
_LIT(KLeaveFile, "E:\\ngfill\\leave.txt");
_LIT(KSmallFile, "E:\\ngfill\\small.txt");
static const TInt KSmallDefault = 2048; // many small files restart the phone
_LIT(KFillDir, "C:\\ngfill\\");

static RFs gFs;
static RFile gLog;
static TBool gHaveLog;

static void Log(TRefByValue<const TDesC> aFmt, ...)
{
    VA_LIST list;
    VA_START(list, aFmt);
    TBuf<160> line;
    line.FormatList(aFmt, list);
    RDebug::Print(_L("ngfill: %S"), &line);
    if (gHaveLog) {
        TBuf8<162> l8;
        l8.Copy(line);
        l8.Append(_L8("\r\n"));
        gLog.Write(l8);
        gLog.Flush();
    }
}

static TInt FreeC()
{
    TVolumeInfo vi;
    TInt r = gFs.Volume(vi, EDriveC);
    if (r != KErrNone) {
        Log(_L("Volume(C:) failed %d"), r);
        return -1;
    }
    // C: is a few MB, so the low word is the whole value.
    return (TInt)vi.iFree.Low();
}

// The number in aFile, or aDefault when there is no such file.
static TInt ReadNumber(const TDesC &aFile, TInt aDefault)
{
    RFile f;
    if (f.Open(gFs, aFile, EFileRead | EFileShareAny) != KErrNone) {
        return aDefault;
    }
    TBuf8<16> b;
    f.Read(b);
    f.Close();
    TLex8 lex(b);
    TInt v = 0;
    lex.Val(v);
    return v < 0 ? 0 : v;
}

// Files of aSize bytes until C: is full or only aLeave bytes are left.
static void FillSmall(TInt aSize, TInt aLeave)
{
    HBufC8 *buf = HBufC8::New(aSize);
    if (!buf) {
        return;
    }
    TPtr8 p = buf->Des();
    p.Fill(0x5A, aSize);
    TInt files = 0, r = KErrNone;
    for (;;) {
        if (aLeave > 0 && FreeC() - aSize < aLeave) {
            break;
        }
        TBuf<40> name;
        name.Format(_L("C:\\ngfill\\d%03d\\"), files / 64);
        if (files % 64 == 0) {
            gFs.MkDirAll(name);
        }
        name.AppendFormat(_L("f%02d.bin"), files % 64);
        RFile f;
        r = f.Replace(gFs, name, EFileWrite);
        if (r != KErrNone) {
            break;
        }
        r = f.Write(p);
        if (r == KErrNone) {
            r = f.Flush();
        }
        f.Close();
        if (r != KErrNone) {
            gFs.Delete(name);
            break;
        }
        files++;
    }
    delete buf;
    Log(_L("%d small files of %d bytes, last result %d, C: free %d"), files, aSize, r, FreeC());
}

static TInt Fill(TInt aLeave)
{
    HBufC8 *buf = HBufC8::New(65536);
    if (!buf) {
        return KErrNoMemory;
    }
    TPtr8 p = buf->Des();
    p.Fill(0x5A, 65536);
    gFs.MkDirAll(KFillDir);
    TInt files = 0;
    TInt step = 65536;
    TInt r = KErrNone;
    // One file per 256 KB, so the directory stays small.
    while (step >= 16) {
        TBuf<40> name;
        name.Format(_L("C:\\ngfill\\fill%04d.bin"), files);
        RFile f;
        r = f.Replace(gFs, name, EFileWrite);
        if (r != KErrNone) {
            Log(_L("create %S: %d"), &name, r);
            break;
        }
        files++;
        TInt written = 0;
        while (written < 262144) {
            TInt freeNow = FreeC();
            TInt want = step;
            if (aLeave > 0 && freeNow >= 0 && freeNow - want < aLeave) {
                want = freeNow - aLeave;
                if (want <= 0) {
                    break;
                }
            }
            r = f.Write(p.Left(want));
            if (r == KErrNone) {
                r = f.Flush();
            }
            if (r != KErrNone) {
                break;
            }
            written += want;
        }
        f.Close();
        if (r == KErrDiskFull) {
            step /= 4;
            continue;
        }
        if (r != KErrNone) {
            Log(_L("write: %d"), r);
            break;
        }
        if (aLeave > 0 && FreeC() <= aLeave) {
            break;
        }
    }
    delete buf;
    Log(_L("files %d, last result %d"), files, r);
    return KErrNone;
}

GLDEF_C TInt E32Main()
{
    if (gFs.Connect() != KErrNone) {
        return 1;
    }
    gFs.MkDirAll(KLogDir);
    gHaveLog = gLog.Replace(gFs, KLogFile, EFileWrite | EFileShareAny) == KErrNone;
    TInt leave = ReadNumber(KLeaveFile, 0);
    TInt small = ReadNumber(KSmallFile, KSmallDefault);
    TInt before = FreeC();
    Log(_L("C: free before %d bytes, leaving %d"), before, leave);
    gFs.MkDirAll(KFillDir);
    if (small > 0) {
        FillSmall(small, leave);
    }
    Fill(leave);
    TInt after = FreeC();
    Log(_L("C: free after %d bytes"), after);
    if (gHaveLog) {
        gLog.Close();
    }
    gFs.Close();
    return 0;
}
