// ngbench.exe: measures instruction timings and checks instruction results
// on a real N-Gage, in supervisor mode with interrupts off, for ngage-emu.
//
//   ngage-link put bench.txt E:\ngbench\bench.txt
//   ngage-link run out/build/ngage-release/ngbench.exe
//   ngage-link get E:\ngbench\results.txt
//
// Each line of E:\ngbench\bench.txt is one test:
//
//   name copies iters [rN=value ...] [setup=word,word,...] body=word,word,...
//
// (hex numbers; a value B+offset is an address in a 128 KB scratch buffer,
// L+offset one in the loop below; iters 0 runs the test once, with one
// iteration, for code that changes itself).
// The program builds this code in a global chunk:
//
//   stmfd sp!, {r0, r4-r11, lr}
//   ldr   lr, [r0, #52]          ; iterations
//   ldmia r0, {r0-r12}           ; the rN values (0 if not given)
//   setup words, then nops up to a 32-byte boundary
// loop:
//   body words, `copies` times
//   subs  lr, lr, #1
//   bne   loop
//   ldr   lr, [sp]
//   add   lr, lr, #64
//   stmia lr, {r0-r12}           ; registers after the last iteration
//   mrs   r0, cpsr
//   str   r0, [lr, #52]
//   ldmfd sp!, {r0, r4-r11, pc}
//
// so the body may use r0-r12 but not sp or lr. The driver (ngbench_k.c)
// runs each test with `iters` and with 2 x `iters` iterations, three times
// each, interleaved, timing every run with timer 0 (26 MHz), and finally once
// with 1 iteration for the registers. One iteration of the loop takes
//   (min ticks(2 iters) - min ticks(iters)) / iters
// timer ticks; a tick is as many cycles as bits 15-19 of the clock control
// register plus 1 say, which the log shows: 4 on a NEM-4, 3 on a QD. results.txt has,
// for each test, the six tick counts and the registers and CPSR after the
// single iteration.
//
// "speed LABEL DPLL BITS" lines before the tests give the clocks to run each
// of them at, one after the other: the MCU DPLL's value and bits 15-19 of the
// clock control register. The driver sets a clock for each run and puts the
// old one back after it. The test's name in results.txt then ends in @LABEL.
//
// The files are on E:, or, if there is no memory card, on D:, the RAM drive.
//
// A test whose name begins with "hold" is another kind: its setup is run once,
// as a job of its own, then the program keeps the phone at whatever that set
// up for `copies` milliseconds in user mode, with interrupts on, and then
// its body is run. `iters` 1 keeps the CPU busy meanwhile, checking RAM and
// flash; 0 leaves it idle. The program writes no file in between. The H line
// has the rounds of checks, the errors in RAM and in flash and the kernel's
// ticks.
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <f32file.h>

extern "C" {
#include "ngbench_shared.h"
}
#include "ngbench_dll_image.h"
#include "ngbench_ldd_image.h"

/* The SDK's _LIT says "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }

_LIT(KDir, "E:\\ngbench\\");
_LIT(KLogFile, "E:\\ngbench\\results.txt");
_LIT(KBenchFile, "E:\\ngbench\\bench.txt");
_LIT(KRamDir, "D:\\ngbench\\");
_LIT(KRamLogFile, "D:\\ngbench\\results.txt");
_LIT(KRamBenchFile, "D:\\ngbench\\bench.txt");
// The driver goes to the memory card too, so that nothing is written to the
// phone's flash (C:); without a card to C:.
_LIT(KLddDir, "E:\\System\\Libs\\");
_LIT(KLddFile, "E:\\System\\Libs\\NGBENCH.LDD");
_LIT(KDllFile, "E:\\System\\Libs\\NGBENCHK.DLL");
_LIT(KFlashLddDir, "C:\\System\\Libs\\");
_LIT(KFlashLddFile, "C:\\System\\Libs\\NGBENCH.LDD");
_LIT(KFlashDllFile, "C:\\System\\Libs\\NGBENCHK.DLL");
_LIT(KLddName, "NGBENCH");
_LIT(KChunkName, "NGBENCHCHUNK");

static const TInt KMaxWords = 768; // setup or body words per test
static const TInt KJobsPerTest = 7;

static RFs gFs;
static RFile gLog;
static TBool gOnRam; // no memory card

static void Log(TRefByValue<const TDesC8> aFmt, ...)
{
    VA_LIST list;
    VA_START(list, aFmt);
    TBuf8<512> b;
    b.FormatList(aFmt, list);
    // Also to the debug port, where an emulator shows it (ngage-emu
    // runs the tool with --app, whose card the host cannot read back).
    TBuf<512> d;
    d.Copy(b);
    RDebug::Print(_L("ngbench: %S"), &d);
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

struct TTest
{
    TBuf8<32> iName;
    TUint32 iCopies;
    TUint32 iIters;
    TUint32 iReg[13];
    TBool iRegLoop[13]; // the value is an offset from the loop's first word
    TUint32 iSetup[KMaxWords];
    TInt iNSetup;
    TUint32 iBody[KMaxWords];
    TInt iNBody;
};

struct TSpeed
{
    TBuf8<16> iLabel; // "@" and the line's label; empty for the clock as found
    TUint32 iDpll;
    TUint32 iDiv;
};

// "speed LABEL DPLL BITS"
static TBool ParseSpeed(const TDesC8 &aLine, TSpeed &aS)
{
    TLex8 lex(aLine);
    if (lex.NextToken() != _L8("speed")) {
        return EFalse;
    }
    lex.SkipSpace();
    aS.iLabel = _L8("@");
    aS.iLabel.Append(lex.NextToken().Left(15));
    lex.SkipSpace();
    if (lex.Val(aS.iDpll, EHex) != KErrNone) {
        return EFalse;
    }
    lex.SkipSpace();
    return lex.Val(aS.iDiv, EHex) == KErrNone;
}

// Reads hex words separated by commas.
static TInt ParseWords(TLex8 &aLex, TUint32 *aOut)
{
    TInt n = 0;
    for (;;) {
        TUint32 v;
        if (n >= KMaxWords || aLex.Val(v, EHex) != KErrNone) {
            break;
        }
        aOut[n++] = v;
        if (aLex.Peek() != ',') {
            break;
        }
        aLex.Inc();
    }
    return n;
}

// Parses one line; returns ETrue for a test.
static TBool ParseLine(const TDesC8 &aLine, TTest &aT, TUint32 aBuf)
{
    TLex8 lex(aLine);
    lex.SkipSpace();
    if (lex.Eos() || lex.Peek() == '#') {
        return EFalse;
    }
    aT.iName = lex.NextToken().Left(32);
    lex.SkipSpace();
    if (lex.Val(aT.iCopies, EHex) != KErrNone) {
        return EFalse;
    }
    lex.SkipSpace();
    if (lex.Val(aT.iIters, EHex) != KErrNone) {
        return EFalse;
    }
    Mem::FillZ(aT.iReg, sizeof aT.iReg);
    Mem::FillZ(aT.iRegLoop, sizeof aT.iRegLoop);
    aT.iNSetup = 0;
    aT.iNBody = 0;
    for (;;) {
        lex.SkipSpace();
        if (lex.Eos() || lex.Peek() == '#') {
            break;
        }
        if (lex.Peek() == 'r') {
            lex.Inc();
            TUint r;
            if (lex.Val(r, EDecimal) != KErrNone || r > 12 || lex.Peek() != '=') {
                return EFalse;
            }
            lex.Inc();
            TUint32 base = 0;
            if (lex.Peek() == 'L') {
                lex.Inc();
                if (lex.Peek() == '+') {
                    lex.Inc();
                }
                aT.iRegLoop[r] = ETrue;
            } else if (lex.Peek() == 'B') {
                lex.Inc();
                if (lex.Peek() == '+') {
                    lex.Inc();
                }
                base = aBuf;
            }
            TUint32 v = 0;
            if (lex.Val(v, EHex) != KErrNone) {
                return EFalse;
            }
            aT.iReg[r] = base + v;
        } else if (lex.Peek() == 's') {
            while (!lex.Eos() && lex.Peek() != '=') {
                lex.Inc();
            }
            lex.Inc();
            aT.iNSetup = ParseWords(lex, aT.iSetup);
        } else if (lex.Peek() == 'b') {
            while (!lex.Eos() && lex.Peek() != '=') {
                lex.Inc();
            }
            lex.Inc();
            aT.iNBody = ParseWords(lex, aT.iBody);
        } else {
            return EFalse;
        }
    }
    return aT.iNBody > 0 && aT.iCopies > 0;
}

// Writes the test's code at aCode; returns the words written, or 0 when it
// does not fit before aEnd.
static TInt Generate(const TTest &aT, TUint32 *aCode, TUint32 *aEnd, TUint32 *&aLoop)
{
    TUint32 *p = aCode;
    TUint32 need = 3 + aT.iNSetup + 8 + aT.iCopies * aT.iNBody + 9;
    if (aCode + need > aEnd) {
        return 0;
    }
    *p++ = 0xE92D4FF1; // stmfd sp!, {r0, r4-r11, lr}
    *p++ = 0xE590E034; // ldr lr, [r0, #52]
    *p++ = 0xE8901FFF; // ldmia r0, {r0-r12}
    for (TInt i = 0; i < aT.iNSetup; i++) {
        *p++ = aT.iSetup[i];
    }
    while (((TUint32)p & 31) != 0) {
        *p++ = 0xE1A00000; // nop
    }
    TUint32 *loop = p;
    aLoop = loop;
    for (TUint32 c = 0; c < aT.iCopies; c++) {
        for (TInt i = 0; i < aT.iNBody; i++) {
            *p++ = aT.iBody[i];
        }
    }
    *p++ = 0xE25EE001; // subs lr, lr, #1
    TInt off = (TInt)(loop - (p + 2));
    *p++ = 0x1A000000 | ((TUint32)off & 0xFFFFFF); // bne loop
    *p++ = 0xE59DE000;                             // ldr lr, [sp]
    *p++ = 0xE28EE040;                             // add lr, lr, #64
    *p++ = 0xE88E1FFF;                             // stmia lr, {r0-r12}
    *p++ = 0xE10F0000;                             // mrs r0, cpsr
    *p++ = 0xE58E0034;                             // str r0, [lr, #52]
    *p++ = 0xE8BD8FF1;                             // ldmfd sp!, {r0, r4-r11, pc}
    return p - aCode;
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
    gFs.MkDirAll(gOnRam ? KFlashLddDir() : KLddDir());
    TInt r = f.Replace(gFs, aPath, EFileWrite);
    if (r == KErrNone) {
        r = f.Write(aImage);
        f.Close();
    }
    return r;
}

// Loads the driver once with the request; KErrNone when it declined as it should.
static TInt RunJobs(TUint32 aHeader, TUint32 aFirst, TUint32 aCount)
{
    HBufC8 *ldd = HBufC8::New(sizeof ngbench_ldd);
    if (!ldd) {
        return KErrNoMemory;
    }
    TPtr8 p = ldd->Des();
    p.Copy(ngbench_ldd, sizeof ngbench_ldd);
    TUint8 *d = (TUint8 *)p.Ptr();
    TUint32 codeSize = Rd32(d + 0x30), codeOff = Rd32(d + 0x64), slot = 0;
    for (TUint32 o = codeOff; o + sizeof(NgBenchRequest) <= codeOff + codeSize; o += 4) {
        if (Rd32(d + o) == NGBENCH_SLOT_MAGIC) {
            slot = o;
            break;
        }
    }
    if (!slot) {
        delete ldd;
        return KErrCorrupt;
    }
    Wr32(d + slot + 4, aHeader);
    Wr32(d + slot + 8, aFirst);
    Wr32(d + slot + 12, aCount);
    TUint32 sum = 0; // iCheckSumCode: sum of code words
    for (TUint32 o = codeOff; o + 4 <= codeOff + codeSize; o += 4) {
        sum += Rd32(d + o);
    }
    Wr32(d + 0x18, sum);
    TInt r = WriteImage(gOnRam ? KFlashLddFile() : KLddFile(), p);
    delete ldd;
    if (r != KErrNone) {
        return r;
    }
    r = User::LoadLogicalDevice(gOnRam ? KFlashLddFile() : KLddFile());
    if (r == KErrNone) {
        User::FreeLogicalDevice(KLddName);
        return KErrGeneral;
    }
    return r == KErrNoMemory ? KErrNone : r;
}

static TUint32 Ticks(TUint32 aT0, TUint32 aT1, TUint32 aPeriod)
{
    return aT0 >= aT1 ? aT0 - aT1 : aT0 + aPeriod - aT1;
}

struct THold
{
    TUint32 iRounds, iRamErrors, iRomErrors, iTicks;
};

static TUint32 RomSum()
{
    const TUint32 *p = (const TUint32 *)0x50100000;
    TUint32 s = 0;
    for (TInt i = 0; i < 0x8000; i++) {
        s = ((s << 5) | (s >> 27)) + p[i];
    }
    return s;
}

static TUint32 Next(TUint32 aV)
{
    aV ^= aV << 13;
    aV ^= aV >> 17;
    return aV ^ (aV << 5);
}

// What the CPU does while a test holds.
static void Hold(TUint32 aMs, TBool aBusy, TUint32 *aRam, TUint32 aSum, THold &aH)
{
    TUint32 start = User::TickCount(), ticks = aMs * 64 / 1000, seed = 0x5A91;
    Mem::FillZ(&aH, sizeof aH);
    while (User::TickCount() - start < ticks) {
        if (!aBusy) {
            User::After(100000);
            continue;
        }
        const TInt words = 0x4000;
        TUint32 v = seed;
        TInt i;
        for (i = 0; i < words; i++) {
            aRam[i] = v = Next(v);
        }
        v = seed;
        for (i = 0; i < words; i++) {
            v = Next(v);
            if (aRam[i] != v) {
                aH.iRamErrors++;
            }
        }
        seed = v;
        if (RomSum() != aSum) {
            aH.iRomErrors++;
        }
        aH.iRounds++;
    }
    aH.iTicks = User::TickCount() - start;
}

// Runs a "hold" test.
static TInt RunHold(TTest &aT, TUint8 *aBase, TUint32 *aCode, TUint32 *aEnd, TInt &aWords)
{
    NgBenchHeader *h = (NgBenchHeader *)aBase;
    NgBenchJob *jb = (NgBenchJob *)(aBase + NGBENCH_JOBS);
    NgBenchCtx *ctx = (NgBenchCtx *)(aBase + NGBENCH_CTX);
    TUint32 ms = aT.iCopies, *loop, sum = RomSum();
    TTest *on = new TTest;
    THold held;
    if (!on) {
        return KErrNoMemory;
    }
    *on = aT;
    Mem::Copy(on->iBody, aT.iSetup, aT.iNSetup * 4);
    on->iNBody = aT.iNSetup;
    on->iNSetup = 0;
    on->iCopies = 1;
    aT.iNSetup = 0;
    aT.iCopies = 1;
    TInt n = Generate(*on, aCode, aEnd, loop);
    delete on;
    aWords = (n + 7) & ~7;
    TInt m = n ? Generate(aT, aCode + aWords, aEnd, loop) : 0;
    if (!m) {
        return KErrOverflow;
    }
    User::IMB_Range(aCode, aCode + aWords + m);
    Mem::FillZ(ctx, sizeof *ctx);
    Mem::Copy(ctx->in, aT.iReg, sizeof ctx->in);
    Mem::FillZ(jb, sizeof *jb);
    jb->code = (TUint32)aCode;
    jb->ctx = (TUint32)ctx;
    jb->iters = 1;
    h->count = 1;
    TInt r = RunJobs((TUint32)aBase, 0, 1);
    if (r != KErrNone) {
        return r;
    }
    Hold(ms, aT.iIters != 0, (TUint32 *)(aBase + NGBENCH_BUF + 0x8000), sum, held);
    jb->code = (TUint32)(aCode + aWords);
    r = RunJobs((TUint32)aBase, 0, 1);
    aWords += m;
    Log(_L8("H %S rounds %d ram %d rom %d ticks %d"), &aT.iName, held.iRounds, held.iRamErrors, held.iRomErrors,
        held.iTicks);
    return r;
}

static TInt Run()
{
    RFile f;
    TInt r = f.Open(gFs, gOnRam ? KRamBenchFile() : KBenchFile(), EFileRead | EFileShareAny);
    if (r != KErrNone) {
        Log(_L8("no bench.txt: %d"), r);
        return r;
    }
    TInt size = 0;
    f.Size(size);
    HBufC8 *text = HBufC8::New(size);
    if (!text) {
        f.Close();
        return KErrNoMemory;
    }
    TPtr8 tp = text->Des();
    f.Read(tp);
    f.Close();

    r = WriteImage(gOnRam ? KFlashDllFile() : KDllFile(), TPtrC8(ngbench_dll, sizeof ngbench_dll));
    if (r != KErrNone) {
        Log(_L8("writing the driver DLL: %d"), r);
        delete text;
        return r;
    }

    RChunk c;
    r = c.CreateGlobal(KChunkName, NGBENCH_CHUNK_SIZE, NGBENCH_CHUNK_SIZE);
    if (r != KErrNone) {
        Log(_L8("chunk: %d"), r);
        delete text;
        return r;
    }
    TUint8 *base = c.Base();
    Mem::FillZ(base, NGBENCH_CODE);
    NgBenchHeader *h = (NgBenchHeader *)base;
    NgBenchJob *jobs = (NgBenchJob *)(base + NGBENCH_JOBS);
    NgBenchCtx *ctxs = (NgBenchCtx *)(base + NGBENCH_CTX);
    TUint32 *code = (TUint32 *)(base + NGBENCH_CODE);
    TUint32 *codeEnd = (TUint32 *)(base + NGBENCH_CODE_END);
    h->magic = NGBENCH_MAGIC;
    Log(_L8("ngbench 1, chunk at %08x"), (TUint32)base);

    TTest *t = new TTest;
    if (!t) {
        c.Close();
        delete text;
        return KErrNoMemory;
    }
    TLex8 all(tp);
    TInt tests = 0, speeds = 0;
    TSpeed speed[NGBENCH_MAX_SPEEDS];
    speed[0].iDpll = speed[0].iDiv = 0;
    while (!all.Eos() && tests < (TInt)NGBENCH_MAX_TESTS) {
        all.Mark();
        while (!all.Eos() && all.Peek() != '\n') {
            all.Inc();
        }
        TPtrC8 line = all.MarkedToken();
        if (!all.Eos()) {
            all.Inc();
        }
        if (speeds < (TInt)NGBENCH_MAX_SPEEDS && ParseSpeed(line, speed[speeds])) {
            speeds++;
            continue;
        }
        if (!ParseLine(line, *t, (TUint32)(base + NGBENCH_BUF))) {
            continue;
        }
        if (t->iName.Left(4) == _L8("hold")) {
            TInt used = 0;
            Log(_L8("running %S (%d ms; if the phone restarts now, this is the culprit)"), &t->iName, t->iCopies);
            r = RunHold(*t, base, code, codeEnd, used);
            if (r != KErrNone) {
                Log(_L8("%S: %d"), &t->iName, r);
                break;
            }
            code += (used + 7) & ~7;
            tests++;
            continue;
        }
        TUint32 *loop = 0;
        TInt words = Generate(*t, code, codeEnd, loop);
        if (!words) {
            Log(_L8("%S: no room for the code"), &t->iName);
            break;
        }
        User::IMB_Range(code, code + words);
        // Every test uses the table from its start and the driver is always
        // asked for as many jobs, so its file is written only once. iters 0:
        // a single run of one iteration (for code that changes itself).
        TInt runs = speeds ? speeds : 1, slots = runs * KJobsPerTest, last = 0;
        TInt njobs = t->iIters ? KJobsPerTest : 1;
        Mem::FillZ(jobs, slots * sizeof *jobs);
        for (TInt s = 0; s < runs; s++) {
            NgBenchCtx *ctx = &ctxs[s];
            Mem::FillZ(ctx, sizeof *ctx);
            Mem::Copy(ctx->in, t->iReg, sizeof ctx->in);
            for (TInt i = 0; i < 13; i++) {
                if (t->iRegLoop[i]) {
                    ctx->in[i] += (TUint32)loop;
                }
            }
            for (TInt j = 0; j < njobs; j++) {
                last = s * KJobsPerTest + j;
                NgBenchJob *jb = &jobs[last];
                jb->code = (TUint32)code;
                jb->ctx = (TUint32)ctx;
                jb->iters = j == njobs - 1 ? 1 : (j & 1) ? 2 * t->iIters
                                                         : t->iIters;
                jb->dpll = speed[s].iDpll;
                jb->div = speed[s].iDiv;
            }
        }
        h->count = slots;
        h->done = 0;
        Log(_L8("running %S (%d copies, %d iterations; if the phone restarts now, this is the culprit)"),
            &t->iName, t->iCopies, t->iIters);
        r = RunJobs((TUint32)base, 0, slots);
        if (r != KErrNone) {
            Log(_L8("%S: driver load %d"), &t->iName, r);
            break;
        }
        if (h->done != (TUint32)last + 1) {
            Log(_L8("%S: the driver ran %d jobs"), &t->iName, h->done);
            r = KErrGeneral;
            break;
        }
        if (tests == 0) {
            Log(_L8("timer0 reload %08x, MCU DPLL %04x, CP15 control %08x, cpsr %08x, clock %08x"), h->reload, h->dpll,
                h->control, h->cpsr, h->clock);
        }
        TUint32 period = h->reload ? h->reload : 1;
        for (TInt s = 0; s < runs; s++) {
            const NgBenchJob *jb = &jobs[s * KJobsPerTest];
            const NgBenchCtx *ctx = &ctxs[s];
            TUint32 tk[KJobsPerTest];
            for (TInt j = 0; j < KJobsPerTest; j++) {
                tk[j] = j < njobs ? Ticks(jb[j].t0, jb[j].t1, period) : 0;
            }
            if (njobs == 1) {
                tk[KJobsPerTest - 1] = tk[0];
                tk[0] = 0;
            }
            if (speeds && tests == 0) {
                Log(_L8("speed %S: MCU DPLL %04x"), &speed[s].iLabel, jb->locked);
            }
            Log(_L8("T %S%S %d %d ticks %d %d %d %d %d %d one %d"), &t->iName, &speed[s].iLabel, t->iCopies,
                t->iIters, tk[0], tk[2], tk[4], tk[1], tk[3], tk[5], tk[6]);
            Log(_L8("R %S%S %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x cpsr %08x"), &t->iName,
                &speed[s].iLabel, ctx->out[0], ctx->out[1], ctx->out[2], ctx->out[3], ctx->out[4], ctx->out[5],
                ctx->out[6], ctx->out[7], ctx->out[8], ctx->out[9], ctx->out[10], ctx->out[11], ctx->out[12],
                ctx->out_cpsr);
        }
        code += (words + 7) & ~7;
        tests++;
    }
    delete t;
    c.Close();
    delete text;
    Log(_L8("tests: %d"), tests);
    return r;
}

GLDEF_C TInt E32Main()
{
    if (gFs.Connect() != KErrNone) {
        return 1;
    }
    // a list on the RAM drive goes first: tests of the memory card must not
    // have their results written to it
    TEntry entry;
    TInt opened = gFs.Entry(KRamBenchFile, entry) == KErrNone ? KErrInUse : KErrNone;
    if (opened == KErrNone) {
        gFs.MkDirAll(KDir);
        opened = gLog.Replace(gFs, KLogFile, EFileWrite | EFileShareAny);
    }
    if (opened != KErrNone) {
        gOnRam = ETrue;
        gFs.MkDirAll(KRamDir);
        opened = gLog.Replace(gFs, KRamLogFile, EFileWrite | EFileShareAny);
    }
    if (opened != KErrNone) {
        gFs.Close();
        return 1;
    }
    TInt r = Run();
    Log(_L8("result %d"), r);
    gLog.Close();
    gFs.Close();
    return r == KErrNone ? 0 : 2;
}
