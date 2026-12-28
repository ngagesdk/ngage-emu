/* How long waits really are, in ticks of 1/64 s for 64 waits. Prints about the
 * same on Symbian and on Linux with epoc.c. */
#include <e32std.h>
#include <e32svr.h>

static volatile TInt gStop;

/* Never waits. */
static TInt Busy(TAny *)
{
    while (!gStop) {
    }
    return 0;
}

static volatile TInt gLast, gTurns;

static TInt Taker(TAny *aPtr)
{
    while (!gStop) {
        if (gLast != (TInt)aPtr) {
            gLast = (TInt)aPtr;
            gTurns++;
        }
    }
    return 0;
}

/* As a game: computes for so many ticks, then waits a moment */
static volatile TInt gWaits, gRounds;
static TInt Game(TAny *aTicks)
{
    while (!gStop) {
        TUint start = User::TickCount();
        while (User::TickCount() - start < (TUint)aTicks) {
        }
        User::After(1000);
        gRounds++;
    }
    return 0;
}
static TInt Sound(TAny *)
{
    while (!gStop) {
        User::After(5000);
        gWaits++;
    }
    return 0;
}

GLDEF_C TInt E32Main()
{
    static const TInt KTimes[] = { 0, 1, 1000, 5000, 10000, 15000, 15625, 16000, 20000, 31000, 32000, 40000, 47000 };
    RTimer timer;
    timer.CreateLocal();
    for (TUint i = 0; i < sizeof(KTimes) / sizeof(KTimes[0]); i++) {
        TInt k;
        User::After(100000);
        TUint start = User::TickCount();
        for (k = 0; k < 64; k++) {
            User::After(KTimes[i]);
        }
        TUint middle = User::TickCount();
        for (k = 0; k < 64; k++) {
            TRequestStatus status;
            timer.After(status, KTimes[i]);
            User::WaitForRequest(status);
        }
        RDebug::Print(_L("%d us: User::After %d, RTimer %d ticks"), KTimes[i], middle - start, User::TickCount() - middle);
    }
    /* The same beside a thread that never waits, with a priority relative to this one's */
    static const TThreadPriority KPriorities[] = { EPriorityLess, EPriorityNormal };
    for (TInt j = 0; j < 2; j++) {
        RThread busy;
        TRequestStatus status;
        gStop = 0;
        busy.Create(_L("Busy"), Busy, 0x2000, NULL, NULL);
        busy.SetPriority(KPriorities[j]);
        busy.Logon(status);
        busy.Resume();
        for (TInt i = 2; i < 12; i += 3) {
            TUint start = User::TickCount();
            for (TInt k = 0; k < 64; k++) {
                User::After(KTimes[i]);
            }
            RDebug::Print(_L("beside priority %d, %d us: %d ticks"), KPriorities[j], KTimes[i], User::TickCount() - start);
        }
        gStop = 1;
        User::WaitForRequest(status);
        busy.Close();
    }
    /* How often two threads that never wait take turns in two seconds */
    RThread takers[2];
    TRequestStatus ended[2];
    gStop = 0;
    for (TInt t = 0; t < 2; t++) {
        takers[t].Create(t ? _L("Two") : _L("One"), Taker, 0x2000, NULL, (TAny *)(t + 1));
        takers[t].SetPriority(EPriorityLess);
        takers[t].Logon(ended[t]);
        takers[t].Resume();
    }
    User::After(2000000);
    gStop = 1;
    User::WaitForRequest(ended[0]);
    User::WaitForRequest(ended[1]);
    RDebug::Print(_L("%d turns in 128 ticks"), gTurns);
    /* A thread that computes and waits, one that waits only, in either order */
    for (TInt g = 1; g < 7; g++) {
        gStop = gWaits = gRounds = 0;
        for (TInt u = 0; u < 2; u++) {
            TBool game = u == (g & 1);
            takers[u].Close();
            TBuf<8> name; /* a new one, the last one's may still be there */
            name.Format(_L("Try%d%d"), g, u);
            takers[u].Create(name, game ? Game : Sound, 0x2000, NULL, (TAny *)((g + 1) / 2));
            takers[u].SetPriority(EPriorityLess);
            takers[u].Logon(ended[u]);
            takers[u].Resume();
        }
        User::After(2000000);
        gStop = 1;
        User::WaitForRequest(ended[0]);
        User::WaitForRequest(ended[1]);
        RDebug::Print(_L("computes %d ticks: %d rounds, the other one %d waits"), (g + 1) / 2, gRounds, gWaits);
    }
    RDebug::Print(_L("end"));
    return 0;
}
