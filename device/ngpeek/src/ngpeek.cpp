// ngpeek.exe: reads processor state and memory in supervisor mode on a real
// N-Gage, for ngage-emu. Read-only: it never writes to hardware.
//
//   ngage-link run out/build/ngage-release/ngpeek.exe
//   ngage-link get E:\ngpeek\ngpeek.txt
//
// The ranges to read come from E:\ngpeek\ranges.txt when it exists (one
// range per line: "address length [width]", hex, width 1, 2 or 4, or a
// chunk size from 10 on for sums of 32-bit words per chunk), and
// otherwise from the safe defaults below. A line "dump address length"
// copies memory to E:\ngpeek\dumpNN.bin instead, fast (see Dump), one file
// per 256 KB piece (small files survive the Bluetooth link); a file with
// only dump lines reads no words. The log is flushed before the
// driver runs, so if a range brings the phone down, ngpeek.txt shows which.
//
// How it gets into supervisor mode: it writes the embedded kernel-side DLL
// ngpeekk.dll and a stub driver ngpeek.ldd that imports it, with the request
// patched into the stub, and loads the driver. The kernel calls the stub's
// factory function in supervisor mode, which hands the request to ngpeekk.dll.
// That code runs in the file server's context, where nothing it could write
// is visible here, so it answers with time: each load reads one word and
// spins for a time that encodes 4 of its bits (see ngpeek_k.c). A word takes
// 8 loads, about 3 seconds.
#include <e32base.h>
#include <e32hal.h>
#include <e32std.h>
#include <f32file.h>

extern "C" {
#include "ngpeek_shared.h"
}
#include "ngpeek_dll_image.h"
#include "ngpeek_ldd_image.h"

/* The SDK's _LIT says "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }

_LIT(KDir, "E:\\ngpeek\\");
_LIT(KLogFile, "E:\\ngpeek\\ngpeek.txt");
_LIT(KRangesFile, "E:\\ngpeek\\ranges.txt");
_LIT(KLddName, "NGPEEK");
// The driver and its DLL go to C:\System\Libs\ unless ranges.txt has a
// line "card": then to the memory card's E:\System\Libs\, so that
// nothing is written to drive C:, which is in the phone's flash.
_LIT(KLddDirC, "C:\\System\\Libs\\");
_LIT(KLddFileC, "C:\\System\\Libs\\NGPEEK.LDD");
_LIT(KDllFileC, "C:\\System\\Libs\\NGPEEKK.DLL");
_LIT(KLddDirE, "E:\\System\\Libs\\");
_LIT(KLddFileE, "E:\\System\\Libs\\NGPEEK.LDD");
_LIT(KDllFileE, "E:\\System\\Libs\\NGPEEKK.DLL");
static TBool gCard;
static const TDesC &LddDir() { return gCard ? (const TDesC &)KLddDirE : (const TDesC &)KLddDirC; }
static const TDesC &LddFile() { return gCard ? (const TDesC &)KLddFileE : (const TDesC &)KLddFileC; }
static const TDesC &DllFile() { return gCard ? (const TDesC &)KDllFileE : (const TDesC &)KDllFileC; }

struct TDefaultRange
{
    TUint32 iAddr;
    TUint32 iLength;
    TUint32 iWidth;
};

// Safe first pass: memory the kernel itself relies on being mapped, kept
// short because every word takes about 3 seconds.
static const TDefaultRange KDefaults[] = {
    { 0x00000000u, 0x20, 4 }, // exception vectors (low: CP15 control V is clear)
    { 0x80000000u, 0x10, 4 }, // start of kernel data
    { 0x58004740u, 0xC0, 4 }, // on-chip RAM where the bootstrap identified the flash chips
    { 0x58120014u, 0x08, 4 }, // the clock pair the kernel (and Pulse) write together
};

_LIT(KDumpFile, "E:\\ngpeek\\dump%02d.bin");
_LIT(KDumpChunk, "NGPEEKDUMP");

static RFs gFs;
static RFile gLog;

// Settings parsed from ranges.txt.
static const TUint32 KDumpPiece = 0x40000; // bytes per copy
static TUint32 gDumpAddr[NGPEEK_MAX_RANGES], gDumpLen[NGPEEK_MAX_RANGES], gDumpWidth[NGPEEK_MAX_RANGES];
static TUint32 gDumpWaitMs[NGPEEK_MAX_RANGES];
static TUint32 gTimerHoldValue;
static TUint32 gUserAfterMs;
static TUint32 gWalkHead;
static TUint32 gWalkMaxNodes;
static TBool gTimerHoldAt;
static TBool gTimerHoldInactivity;
static TBool gTimerHoldLock;
static TBool gWalkError;
static TBool gUserAfterError;
static TBool gRomInfo;
static TBool gRomInfoError;
static TInt gDumps;
static TTime gStart; // for the dump log's times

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

// Reads E:\ngpeek\ranges.txt into the block. Returns the number of ranges.
static TInt ReadRanges(NgPeekBlock *aB)
{
    RFile f;
    TInt n = 0;
    TUint32 off = 0;
    if (f.Open(gFs, KRangesFile, EFileRead | EFileShareAny) == KErrNone) {
        TBuf8<2048> text;
        f.Read(text);
        f.Close();
        TLex8 lex(text);
        while (!lex.Eos() && n < NGPEEK_MAX_RANGES) {
            TUint32 v[3] = { 0, 0, 4 };
            TInt k = 0;
            TBool dump = EFalse;
            TBool wait = EFalse;
            TBool hold = EFalse;
            TBool holdAt = EFalse;
            TBool holdInactivity = EFalse;
            TBool holdLock = EFalse;
            TBool walk = EFalse;
            TBool userAfter = EFalse;
            TBool romInfo = EFalse;
            while (!lex.Eos() && (lex.Peek() == ' ' || lex.Peek() == '\t')) {
                lex.Inc();
            }
            if (lex.Peek() == 'd' || lex.Peek() == 'w' || lex.Peek() == 'h' || lex.Peek() == 'u' ||
                lex.Peek() == 'r' || lex.Peek() == 'c') {
                TBuf8<16> directive;
                while (!lex.Eos() && lex.Peek() != ' ' && lex.Peek() != '\t' &&
                       lex.Peek() != '\r' && lex.Peek() != '\n') {
                    if (directive.Length() < directive.MaxLength()) {
                        directive.Append((TUint8)lex.Peek());
                    }
                    lex.Inc();
                }
                dump = directive.Compare(_L8("dump")) == 0;
                wait = directive.Compare(_L8("wait")) == 0;
                hold = directive.Compare(_L8("hold")) == 0 || directive.Compare(_L8("holdat")) == 0 ||
                       directive.Compare(_L8("holdinactivity")) == 0 || directive.Compare(_L8("holdlock")) == 0;
                holdAt = directive.Compare(_L8("holdat")) == 0;
                holdInactivity = directive.Compare(_L8("holdinactivity")) == 0;
                holdLock = directive.Compare(_L8("holdlock")) == 0;
                walk = directive.Compare(_L8("walk")) == 0;
                userAfter = directive.Compare(_L8("userafter")) == 0;
                romInfo = directive.Compare(_L8("rominfo")) == 0;
                if (directive.Compare(_L8("card")) == 0) {
                    gCard = ETrue;
                }
            }
            // one line: up to three hex numbers
            while (k < 3) {
                while (!lex.Eos() && (lex.Peek() == ' ' || lex.Peek() == '\t')) {
                    lex.Inc();
                }
                if (lex.Eos() || lex.Peek() == '\r' || lex.Peek() == '\n' || lex.Peek() == '#') {
                    break;
                }
                if (lex.Peek() == '0') {
                    lex.Inc();
                    if (lex.Peek() == 'x' || lex.Peek() == 'X') {
                        lex.Inc();
                    } else {
                        lex.UnGet();
                    }
                }
                if (lex.Val(v[k], EHex) != KErrNone) {
                    break;
                }
                k++;
            }
            while (!lex.Eos() && lex.Peek() != '\n') {
                lex.Inc();
            }
            if (!lex.Eos()) {
                lex.Inc();
            }
            if (romInfo) {
                if (k == 0 && !gRomInfo) {
                    gRomInfo = ETrue;
                } else {
                    gRomInfoError = ETrue;
                    Log(_L8("rominfo takes no arguments and may appear once"));
                }
                continue;
            }
            if (walk) {
                if (k == 2 && !(v[0] & 3u) && v[0] >= NGPEEK_WALK_RAM_START &&
                    v[0] <= NGPEEK_WALK_RAM_END - 16u && v[1] > 0 && v[1] <= NGPEEK_WALK_MAX_NODES) {
                    gWalkHead = v[0];
                    gWalkMaxNodes = v[1];
                } else {
                    gWalkError = ETrue;
                    Log(_L8("walk needs aligned kernel-RAM head and node limit 1..20"));
                }
                continue;
            }
            if (userAfter) {
                if (k == 1 && (gDumps > 0 || gWalkMaxNodes > 0) && v[0] > 0 &&
                    v[0] <= 0x7FFFFFFFu / 1000u && !gUserAfterMs) {
                    gUserAfterMs = v[0];
                } else {
                    gUserAfterError = ETrue;
                    Log(_L8("userafter needs a preceding dump or walk and duration 1..0x20C49B ms"));
                }
                continue;
            }
            if (hold) {
                TBool validValue = holdLock ? (v[0] >= 1 && v[0] <= 12) : (v[0] > 0 && v[0] <= 0x7FFFFFFFu / 1000u);
                if (k == 1 && (gDumps > 0 || gWalkMaxNodes > 0) && validValue) {
                    gTimerHoldValue = v[0];
                    gTimerHoldAt = holdAt;
                    gTimerHoldInactivity = holdInactivity;
                    gTimerHoldLock = holdLock;
                } else if (holdInactivity) {
                    Log(_L8("holdinactivity needs a preceding dump or walk and seconds 1..0x20C49B"));
                } else if (holdLock) {
                    Log(_L8("holdlock needs a preceding dump or walk and spec 1..C (hex)"));
                } else {
                    Log(_L8("hold/holdat need a preceding dump or walk and milliseconds 1..0x20C49B"));
                }
                continue;
            }
            if (wait) {
                if (k == 1 && gDumps > 0 && v[0] <= 0x7FFFFFFFu / 1000u) {
                    gDumpWaitMs[gDumps - 1] = v[0];
                } else {
                    Log(_L8("wait needs a preceding dump and duration <= 0x20C49B ms"));
                }
                continue;
            }
            if (k < 2 || v[1] == 0) {
                continue;
            }
            if (dump) {
                if (gDumps < NGPEEK_MAX_RANGES) {
                    gDumpAddr[gDumps] = v[0] & ~3u;
                    gDumpLen[gDumps] = (v[1] + 3) & ~3u;
                    gDumpWidth[gDumps] = (k >= 3 && (v[2] == 1 || v[2] == 2)) ? v[2] : 4;
                    gDumps++;
                }
                continue;
            }
            if (v[2] >= NGPEEK_SUM_MIN) {
                v[2] &= ~3u;
                v[1] -= v[1] % v[2];
                if (!v[1]) {
                    continue;
                }
            } else {
                if (v[2] != 1 && v[2] != 2) {
                    v[2] = 4;
                }
                v[1] = (v[1] + v[2] - 1) & ~(v[2] - 1);
            }
            TUint32 bytes = v[2] >= NGPEEK_SUM_MIN ? v[1] / v[2] * 4 : v[1];
            if (off + bytes > NGPEEK_DATA_SIZE) {
                break;
            }
            aB->range[n].addr = v[0];
            aB->range[n].length = v[1];
            aB->range[n].width = v[2];
            aB->range[n].offset = off;
            off += (bytes + 3) & ~3u;
            n++;
        }
        Log(_L8("ranges from E:\\ngpeek\\ranges.txt: %d, dumps: %d, walk: %d"), n, gDumps, gWalkMaxNodes);
        if (n || gDumps || gWalkMaxNodes || gWalkError || gRomInfo) {
            return n;
        }
    }
    for (TUint i = 0; i < sizeof KDefaults / sizeof KDefaults[0]; i++) {
        aB->range[n].addr = KDefaults[i].iAddr;
        aB->range[n].length = KDefaults[i].iLength;
        aB->range[n].width = KDefaults[i].iWidth;
        aB->range[n].offset = off;
        off += KDefaults[i].iLength;
        n++;
    }
    Log(_L8("default ranges: %d"), n);
    return n;
}

// Writes an image unless an identical copy is there already (a loaded DLL
// cannot be replaced, and an unchanged one need not be).
static TInt WriteImage(const TDesC &aPath, const TDesC8 &aImage)
{
    RFile f;
    if (f.Open(gFs, aPath, EFileRead | EFileShareReadersOnly) == KErrNone) {
        TInt size = 0;
        f.Size(size);
        TBool same = EFalse;
        if (size == aImage.Length()) {
            HBufC8 *old = HBufC8::New(size);
            if (old) {
                TPtr8 op = old->Des();
                same = f.Read(op) == KErrNone && op == aImage;
                delete old;
            }
        }
        f.Close();
        if (same) {
            return KErrNone;
        }
    }
    gFs.MkDirAll(LddDir());
    TInt r = f.Replace(gFs, aPath, EFileWrite);
    if (r == KErrNone) {
        r = f.Write(aImage);
        f.Close();
    }
    return r;
}

// The stub driver with the ranges patched in; word and shift change per load.
static HBufC8 *gLdd;
static TUint32 gSlot; // offset of the request in gLdd

static TInt PrepareDriver(const NgPeekBlock *aPlan)
{
    delete gLdd;
    gLdd = HBufC8::New(sizeof ngpeek_ldd);
    if (!gLdd) {
        return KErrNoMemory;
    }
    TPtr8 p = gLdd->Des();
    p.Copy(ngpeek_ldd, sizeof ngpeek_ldd);
    TUint8 *d = (TUint8 *)p.Ptr();
    TUint32 codeSize = Rd32(d + 0x30), codeOff = Rd32(d + 0x64);
    gSlot = 0;
    for (TUint32 o = codeOff; o + sizeof(NgPeekRequest) <= codeOff + codeSize; o += 4) {
        if (Rd32(d + o) == NGPEEK_SLOT_MAGIC) {
            gSlot = o;
            break;
        }
    }
    if (!gSlot) {
        Log(_L8("driver image: no request slot found"));
        return KErrCorrupt;
    }
    Wr32(d + gSlot + 12, aPlan->nranges);
    for (TUint i = 0; i < aPlan->nranges; i++) {
        TUint8 *r = d + gSlot + 16 + i * sizeof(NgPeekRange);
        Wr32(r, aPlan->range[i].addr);
        Wr32(r + 4, aPlan->range[i].length);
        Wr32(r + 8, aPlan->range[i].width);
        Wr32(r + 12, aPlan->range[i].offset);
    }
    return KErrNone;
}

// One load: returns how long it took in microseconds, or a negative error.
static TInt LoadOnce(TUint32 aWord, TUint32 aShift)
{
    TPtr8 p = gLdd->Des();
    TUint8 *d = (TUint8 *)p.Ptr();
    TUint32 codeSize = Rd32(d + 0x30), codeOff = Rd32(d + 0x64);
    Wr32(d + gSlot + 4, aWord);
    Wr32(d + gSlot + 8, aShift);
    TUint32 sum = 0; // iCheckSumCode: sum of code words
    for (TUint32 o = codeOff; o + 4 <= codeOff + codeSize; o += 4) {
        sum += Rd32(d + o);
    }
    Wr32(d + 0x18, sum);
    TInt r = WriteImage(LddFile(), p);
    if (r != KErrNone) {
        return r;
    }
    TTime t0, t1;
    t0.UniversalTime();
    r = User::LoadLogicalDevice(LddFile());
    t1.UniversalTime();
    if (r == KErrNone) {
        User::FreeLogicalDevice(KLddName);
        return KErrGeneral;
    }
    if (r != KErrNoMemory) {
        return r;
    }
    return t1.MicroSecondsFrom(t0).Int64().GetTInt();
}

static TInt WalkQueue(TUint8 *aBase)
{
    NgPeekBlock *one;
    TUint32 count, status;
    TInt r, elapsed;

    if (!gWalkMaxNodes || gWalkMaxNodes > NGPEEK_WALK_MAX_NODES ||
        (gWalkHead & 3u) || gWalkHead < NGPEEK_WALK_RAM_START || gWalkHead > NGPEEK_WALK_RAM_END - 16u) {
        return KErrArgument;
    }
    Mem::Fill(aBase, (6 + 4 * gWalkMaxNodes) * 4, 0xA5);
    one = (NgPeekBlock *)User::Alloc(sizeof(NgPeekBlock));
    if (!one) {
        return KErrNoMemory;
    }
    Mem::FillZ(one, sizeof(NgPeekBlock));
    one->nranges = 1;
    one->range[0].addr = gWalkHead;
    one->range[0].length = gWalkMaxNodes;
    one->range[0].width = NGPEEK_WALK;
    one->range[0].offset = (TUint32)aBase;
    r = PrepareDriver(one);
    User::Free(one);
    if (r != KErrNone) {
        Log(_L8("queue walk driver: %d"), r);
        return r;
    }
    elapsed = LoadOnce(NGPEEK_WORD_COPY, 0);
    if (elapsed < 0) {
        Log(_L8("queue walk load: %d"), elapsed);
        return elapsed;
    }

    count = Rd32(aBase);
    status = Rd32(aBase + 4);
    if (count > gWalkMaxNodes) {
        Log(_L8("queue walk returned invalid count %d"), count);
        return KErrCorrupt;
    }
    Log(_L8("queue head %08x: next %08x prev %08x offset %08x delta %08x"), gWalkHead,
        Rd32(aBase + 8), Rd32(aBase + 12), Rd32(aBase + 16), Rd32(aBase + 20));
    for (TUint32 i = 0; i < count; i++) {
        TUint32 off = (6 + 4 * i) * 4;
        Log(_L8("queue node %d %08x: next %08x prev %08x delta %08x"), (TInt)i,
            Rd32(aBase + off), Rd32(aBase + off + 4), Rd32(aBase + off + 8), Rd32(aBase + off + 12));
    }
    Log(_L8("queue walk captured %d/%d nodes, status %d, copy took %d us"),
        count, gWalkMaxNodes, status, elapsed);
    if (status == NGPEEK_WALK_OK) {
        return KErrNone;
    }
    if (status == NGPEEK_WALK_TRUNCATED) {
        Log(_L8("queue walk truncated at the node limit"));
        return KErrOverflow;
    }
    if (status == NGPEEK_WALK_BAD_ADDRESS) {
        Log(_L8("queue walk stopped at an invalid link address"));
    } else if (status == NGPEEK_WALK_CYCLE) {
        Log(_L8("queue walk found a cycle not returning to its head"));
    } else {
        Log(_L8("queue walk returned unknown status %d"), status);
    }
    return KErrCorrupt;
}

static TInt UserAfterWorker(TAny *aReady)
{
    ((RSemaphore *)aReady)->Signal();
    User::After(TTimeIntervalMicroSeconds32((TInt32)(gUserAfterMs * 1000u)));
    return KErrNone;
}

// Dumps: the kernel side copies each piece into a global chunk, which the
// file server's context can reach with its domains opened (ngpeek_k.c), and
// this side writes it to E:\ngpeek\dumpNN.bin, NN counting the pieces. The chunk is filled with a
// pattern first, so a copy that did not happen shows.
static TInt Dump()
{
    RChunk c;
    TInt r = c.CreateGlobal(KDumpChunk, KDumpPiece, KDumpPiece);
    if (r != KErrNone) {
        Log(_L8("dump chunk: %d"), r);
        return r;
    }
    TUint8 *base = c.Base();
    Log(_L8("dump chunk at %08x"), (TUint32)base);
    TUint32 total = 0;
    TInt piece = 0;
    gStart.UniversalTime();
    RTimer holdTimer;
    TRequestStatus holdStatus;
    TBool holdTimerOpen = EFalse;
    RThread userAfterThread;
    RSemaphore userAfterReady;
    TRequestStatus userAfterStatus;
    TBool userAfterStarted = EFalse;
    if (gTimerHoldValue) {
        r = holdTimer.CreateLocal();
        if (r != KErrNone) {
            Log(_L8("timer hold open: %d"), r);
            c.Close();
            return r;
        }
        if (gTimerHoldInactivity) {
            holdTimer.Inactivity(holdStatus, TTimeIntervalSeconds((TInt)gTimerHoldValue));
            Log(_L8("scheduled kernel inactivity request for %d s"), (TInt)gTimerHoldValue);
        } else if (gTimerHoldLock) {
            holdTimer.Lock(holdStatus, (TTimerLockSpec)(gTimerHoldValue - 1));
            Log(_L8("scheduled kernel timer lock spec %d"), (TInt)gTimerHoldValue);
        } else {
            TInt32 interval = (TInt32)(gTimerHoldValue * 1000u);
            if (gTimerHoldAt) {
                TTime deadline;
                deadline.UniversalTime();
                deadline += TTimeIntervalMicroSeconds32(interval);
                holdTimer.At(holdStatus, deadline);
                Log(_L8("scheduled absolute kernel timer for %d ms"), (TInt)gTimerHoldValue);
            } else {
                holdTimer.After(holdStatus, TTimeIntervalMicroSeconds32(interval));
                Log(_L8("scheduled kernel timer for %d ms"), (TInt)gTimerHoldValue);
            }
        }
        holdTimerOpen = ETrue;
        Log(_L8("timer request status after scheduling: %d"), holdStatus.Int());
    }
    if (gUserAfterMs) {
        r = userAfterReady.CreateLocal(0);
        if (r != KErrNone) {
            Log(_L8("User::After worker semaphore: %d"), r);
            if (holdTimerOpen) {
                holdTimer.Cancel();
                holdTimer.Close();
            }
            c.Close();
            return r;
        }
        r = userAfterThread.Create(_L("NGPEEKUserAfter"), UserAfterWorker, 0x1000, 0x1000, 0x10000, &userAfterReady);
        if (r != KErrNone) {
            Log(_L8("User::After worker create: %d"), r);
            userAfterReady.Close();
            if (holdTimerOpen) {
                holdTimer.Cancel();
                holdTimer.Close();
            }
            c.Close();
            return r;
        }
        userAfterThread.SetPriority(EPriorityMore);
        userAfterThread.Logon(userAfterStatus);
        userAfterThread.Resume();
        userAfterReady.Wait();
        userAfterReady.Close();
        userAfterStarted = ETrue;
        Log(_L8("User::After worker entered for %d ms"), (TInt)gUserAfterMs);
    }
    for (TInt i = 0; i < gDumps && r == KErrNone; i++) {
        Log(_L8("dump %08x +%x (%d-byte reads) from dump%02d.bin on (if the phone restarts now, this is the culprit)"),
            gDumpAddr[i], gDumpLen[i], gDumpWidth[i], piece);
        for (TUint32 done = 0; done < gDumpLen[i] && r == KErrNone; done += KDumpPiece) {
            TUint32 n = gDumpLen[i] - done;
            if (n > KDumpPiece) {
                n = KDumpPiece;
            }
            Mem::Fill(base, n, 0xA5);
            NgPeekBlock *one = (NgPeekBlock *)User::Alloc(sizeof(NgPeekBlock));
            if (!one) {
                r = KErrNoMemory;
                break;
            }
            Mem::FillZ(one, sizeof(NgPeekBlock));
            one->nranges = 1;
            one->range[0].addr = gDumpAddr[i] + done;
            one->range[0].length = n;
            one->range[0].width = gDumpWidth[i];
            one->range[0].offset = (TUint32)base;
            r = PrepareDriver(one);
            User::Free(one);
            TTime now;
            if (r == KErrNone) {
                r = LoadOnce(NGPEEK_WORD_COPY, 0);
            }
            now.UniversalTime();
            if (r < 0) {
                Log(_L8("dump load: %d"), r);
                break;
            }
            Log(_L8("dump%02d.bin: load took %d us, finished at %d us"), piece, r,
                (TInt)(now.Int64() - gStart.Int64()).GetTInt());
            TBuf<32> name;
            name.Format(KDumpFile, piece++);
            RFile f;
            r = f.Replace(gFs, name, EFileWrite);
            if (r == KErrNone) {
                r = f.Write(TPtrC8(base, n));
                f.Close();
            }
            if (r != KErrNone) {
                Log(_L8("dump file: %d"), r);
                break;
            }
            total += n;
        }
        if (r == KErrNone && gDumpWaitMs[i]) {
            Log(_L8("waiting %d ms after dump %d"), (TInt)gDumpWaitMs[i], i);
            User::After(TTimeIntervalMicroSeconds32((TInt32)(gDumpWaitMs[i] * 1000u)));
        }
    }
    if (r == KErrNone && gWalkMaxNodes) {
        r = WalkQueue(base);
    }
    TUint32 k;
    for (k = 0; k < 64 && k < total && base[k] == 0xA5; k++) {
    }
    if (k == 64) {
        Log(_L8("dump: the last piece still holds the fill pattern, so the copy did not happen"));
    }
    Log(_L8("dump: %x bytes in %d files"), total, piece);
    if (holdTimerOpen) {
        Log(_L8("timer request status after dumps: %d"), holdStatus.Int());
        holdTimer.Cancel();
        holdTimer.Close();
    }
    if (userAfterStarted) {
        User::WaitForRequest(userAfterStatus);
        TInt exitType = (TInt)userAfterThread.ExitType();
        TInt exitReason = userAfterThread.ExitReason();
        Log(_L8("User::After worker complete: logon %d, exit type %d, reason %d"),
            userAfterStatus.Int(), exitType, exitReason);
        if (r == KErrNone && (exitType != EExitKill || exitReason != KErrNone)) {
            r = KErrGeneral;
        }
        userAfterThread.Close();
    }
    c.Close();
    delete gLdd;
    gLdd = 0;
    return r;
}

static TInt Median3(TInt a, TInt b, TInt c)
{
    if (a > b) {
        TInt t = a;
        a = b;
        b = t;
    }
    if (b > c) {
        b = c;
    }
    return a > b ? a : b;
}

static TInt ReadRomInfo()
{
    TRomInfoV1Buf info;
    TInt r = UserHal::RomInfo(info);
    if (r != KErrNone) {
        Log(_L8("UserHal::RomInfo failed: %d"), r);
        return r;
    }
    for (TInt i = 0; i < KMaxRomDevices; i++) {
        const TRomInfoEntryV1 &entry = info().iEntry[i];
        Log(_L8("ROM device %d: size %d width %d iSpeed %d (0x%08x) iType %d"), i,
            entry.iSize, entry.iWidth, entry.iSpeed, (TUint32)entry.iSpeed, (TInt)entry.iType);
    }
    return KErrNone;
}

static TInt Run()
{
    NgPeekBlock *plan = (NgPeekBlock *)User::Alloc(sizeof(NgPeekBlock));
    if (!plan) {
        Log(_L8("out of memory"));
        return KErrNoMemory;
    }
    Mem::FillZ(plan, sizeof(NgPeekBlock));
    plan->nranges = ReadRanges(plan);
    if (gRomInfoError) {
        Log(_L8("invalid rominfo directive"));
        User::Free(plan);
        return KErrArgument;
    }
    if (gRomInfo) {
        TInt romInfoStatus = ReadRomInfo();
        if (romInfoStatus != KErrNone) {
            User::Free(plan);
            return romInfoStatus;
        }
        if (!plan->nranges && !gDumps && !gWalkMaxNodes) {
            User::Free(plan);
            return KErrNone;
        }
    }
    if (gWalkError) {
        Log(_L8("invalid queue walk directive"));
        User::Free(plan);
        return KErrArgument;
    }
    if (gUserAfterError) {
        Log(_L8("invalid userafter directive"));
        User::Free(plan);
        return KErrArgument;
    }
    TUint32 words = NGPEEK_CPU_WORDS;
    for (TUint i = 0; i < plan->nranges; i++) {
        Log(_L8("plan %d: %08x +%x width %d"), i, plan->range[i].addr, plan->range[i].length, plan->range[i].width);
        words += NGPEEK_RANGE_WORDS(&plan->range[i]);
    }
    Log(gCard ? _L8("driver files on the memory card (E:\\System\\Libs)") : _L8("driver files on C:\\System\\Libs"));
    TInt r = WriteImage(DllFile(), TPtrC8(ngpeek_dll, sizeof ngpeek_dll));
    if (r == KErrNone && (gDumps || gWalkMaxNodes)) {
        r = Dump();
        if (r != KErrNone || !plan->nranges) {
            User::Free(plan);
            return r;
        }
    }
    if (r == KErrNone) {
        r = PrepareDriver(plan);
    }
    if (r != KErrNone) {
        Log(_L8("writing the driver: %d"), r);
        User::Free(plan);
        return r;
    }

    // calibration: level 0 and level 15, three of each
    Log(_L8("loading the driver (if the phone restarts now, the last plan line is the culprit)"));
    TInt lo[3], hi[3];
    for (TInt k = 0; k < 3; k++) {
        lo[k] = LoadOnce(NGPEEK_WORD_LOW, 0);
        hi[k] = LoadOnce(NGPEEK_WORD_HIGH, 0);
        if (lo[k] < 0 || hi[k] < 0) {
            Log(_L8("LoadLogicalDevice: %d (expected -4: the driver declines)"), lo[k] < 0 ? lo[k] : hi[k]);
            User::Free(plan);
            return KErrGeneral;
        }
    }
    TInt t0 = Median3(lo[0], lo[1], lo[2]), t15 = Median3(hi[0], hi[1], hi[2]);
    TInt step = (t15 - t0) / 15;
    Log(_L8("calibration: level 0 %d us, level 15 %d us, step %d us"), t0, t15, step);
    if (step < 20000) {
        Log(_L8("steps too small to tell apart"));
        User::Free(plan);
        return KErrGeneral;
    }

    TUint32 worst = 0; // largest distance from a level, in percent of a step
    for (TUint32 w = 0; w < words; w++) {
        TUint32 v = 0;
        for (TUint32 sh = 0; sh < 32; sh += 4) {
            TInt t = LoadOnce(w, sh);
            if (t < 0) {
                Log(_L8("word %d: load failed %d"), w, t);
                User::Free(plan);
                return t;
            }
            TInt x = t - t0;
            TInt level = (x + step / 2) / step;
            if (level < 0) {
                level = 0;
            }
            if (level > 15) {
                level = 15;
            }
            TInt off = x - level * step;
            TUint32 pct = (TUint32)((off < 0 ? -off : off) * 100 / step);
            if (pct > worst) {
                worst = pct;
            }
            v |= (TUint32)level << sh;
        }
        if (w < NGPEEK_CPU_WORDS) {
            static const char *const KNames[NGPEEK_CPU_WORDS] = {
                "cpsr", "cp15 id", "cp15 cache type", "cp15 control", "cp15 ttb", "cp15 dacr", "cp15 dfsr",
                "cp15 ifsr", "cp15 far", "cp15 dlock", "cp15 ilock", "cp15 dtlb lock", "cp15 itlb lock", "cp15 pid"
            };
            TPtrC8 name((const TUint8 *)KNames[w]);
            Log(_L8("%S %08x"), &name, v);
        } else {
            TUint32 k = w - NGPEEK_CPU_WORDS;
            for (TUint i = 0; i < plan->nranges; i++) {
                TUint32 n = NGPEEK_RANGE_WORDS(&plan->range[i]);
                if (k < n && plan->range[i].width >= NGPEEK_SUM_MIN) {
                    Log(_L8("sum %08x +%x: %08x"), plan->range[i].addr + plan->range[i].width * k,
                        plan->range[i].width, v);
                    break;
                }
                if (k < n) {
                    Log(_L8("%08x: %08x"), plan->range[i].addr + 4 * k, v);
                    break;
                }
                k -= n;
            }
        }
    }
    Log(_L8("largest timing error: %d%% of a step (above 30%% the values are doubtful)"), worst);
    User::Free(plan);
    return KErrNone;
}

GLDEF_C TInt E32Main()
{
    if (gFs.Connect() != KErrNone) {
        return 1;
    }
    gFs.MkDirAll(KDir);
    if (gLog.Replace(gFs, KLogFile, EFileWrite | EFileShareAny) != KErrNone) {
        gFs.Close();
        return 1;
    }
    Log(_L8("ngpeek 1"));
    TInt r = Run();
    Log(_L8("result %d"), r);
    gLog.Close();
    gFs.Close();
    return r == KErrNone ? 0 : 2;
}
