/* Threads, semaphores, mutexes, chunks, timers and active objects. Prints the
 * same lines on Symbian and on Linux with epoc.c. */
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>

const TInt KStack = 0x2000;

struct TShared
{
    RSemaphore iGo, iDone;
    RMutex iMutex;
    RCriticalSection iSection;
    TThreadId iMain;
    TRequestStatus *iStatus;
    volatile TInt iCount;
    TBuf<40> iOrder;
};

static void Say(const char *aWhat, TInt a, TInt b = 0, TInt c = 0)
{
    TPtrC8 p((const TUint8 *)aWhat);
    TBuf<60> t;
    t.Copy(p);
    RDebug::Print(_L("%S: %d %d %d"), &t, a, b, c);
}

static TInt Waiter(TAny *aPtr)
{
    TShared &s = *(TShared *)aPtr;
    s.iOrder.Append('w');
    s.iGo.Wait();
    s.iOrder.Append('g');
    s.iDone.Signal();
    return 7;
}

static TInt Letter(TAny *aPtr)
{
    TShared &s = *(TShared *)aPtr;
    TName n = RThread().Name();
    s.iOrder.Append(n[0]);
    return 0;
}

static TInt Adder(TAny *aPtr)
{
    TShared &s = *(TShared *)aPtr;
    for (TInt i = 0; i < 400; i++) {
        s.iMutex.Wait();
        TInt was = s.iCount;
        TAny *p = User::Alloc(16 + i % 50); /* the heap is shared, too */
        if (i % 100 == 0) {
            User::After(1000);
        }
        s.iCount = was + 1;
        s.iMutex.Signal();
        User::Free(p);
        s.iSection.Wait();
        s.iSection.Signal();
    }
    return s.iCount > 0 ? 0 : -1;
}

static TInt Spinner(TAny *aPtr)
{
    TShared &s = *(TShared *)aPtr;
    for (;;) {
        s.iCount++;
    }
}

static TInt Crashes(TAny *aPtr)
{
    *(TInt *)aPtr = 1;
    return 0;
}

static TInt BadHandle(TAny *)
{
    RSemaphore s;
    s.SetHandle(0x1234);
    s.Signal();
    return 0;
}

static TInt Leaves(TAny *)
{
    User::Leave(-9); /* without a TRAP */
    return 0;
}

static TInt WaitsForGo(TAny *aPtr)
{
    ((TShared *)aPtr)->iGo.Wait();
    return 0;
}

static TInt Panics(TAny *)
{
    User::Panic(_L("TESTCAT"), 33);
    return 0;
}

static TInt Late(TAny *)
{
    User::After(500000);
    RDebug::Print(_L("the thread goes on without main"));
    return 0;
}

static TInt Sleeper(TAny *)
{
    User::After(30000000);
    return 0;
}

static TInt Completer(TAny *aPtr)
{
    TShared &s = *(TShared *)aPtr;
    RThread main;
    TInt r = main.Open(s.iMain);
    if (r) {
        return r;
    }
    main.RequestComplete(s.iStatus, 55);
    r = s.iStatus == 0;
    main.Close();
    return r;
}

class CCounter : public CActive
{
  public:
    CCounter(TInt aPriority, TInt aTime, TShared &aShared, TInt aLetter)
        : CActive(aPriority), iTime(aTime), iShared(aShared), iLetter(aLetter) {}
    ~CCounter()
    {
        Cancel();
        iTimer.Close();
    }
    void StartL()
    {
        User::LeaveIfError(iTimer.CreateLocal());
        CActiveScheduler::Add(this);
        Next();
    }
    void Next()
    {
        iTimer.After(iStatus, iTime);
        SetActive();
    }
    void RunL()
    {
        iShared.iOrder.Append(iLetter);
        if (iShared.iOrder.Length() < 7) {
            Next();
        } else {
            CActiveScheduler::Stop();
        }
    }
    void DoCancel() { iTimer.Cancel(); }

  private:
    RTimer iTimer;
    TInt iTime;
    TShared &iShared;
    TInt iLetter;
};

static void ActiveL(TShared &s)
{
    CActiveScheduler *scheduler = new (ELeave) CActiveScheduler;
    CleanupStack::PushL(scheduler);
    CActiveScheduler::Install(scheduler);
    CCounter *a = new (ELeave) CCounter(0, 200000, s, 'a');
    CleanupStack::PushL(a);
    CCounter *b = new (ELeave) CCounter(0, 450000, s, 'b');
    CleanupStack::PushL(b);
    a->StartL();
    b->StartL();
    CActiveScheduler::Start();
    CleanupStack::PopAndDestroy(3);
    CActiveScheduler::Install(0);
}

static TInt ActiveThread(TAny *aPtr)
{
    CTrapCleanup *cleanup = CTrapCleanup::New();
    TRAPD(r, ActiveL(*(TShared *)aPtr));
    delete cleanup;
    return r;
}

static void Ended(const char *aWhat, RThread &t, TRequestStatus &aStatus)
{
    User::WaitForRequest(aStatus);
    TExitCategoryName c = t.ExitCategory();
    Say(aWhat, t.ExitType(), t.ExitReason(), aStatus.Int());
    RDebug::Print(_L("  category '%S'"), &c);
    t.Close();
}

static TInt Tenths(const TTime &aFrom)
{
    TTime now;
    now.HomeTime();
    return (now.MicroSecondsFrom(aFrom).Int64() / 100000).Low();
}

static void Chunks()
{
    RChunk c;
    Say("chunk made", c.CreateLocal(0x1000, 0x40000), c.Size(), c.MaxSize());
    TUint8 *p = c.Base();
    p[5] = 9;
    Say("chunk grown", c.Adjust(0x3000), c.Size(), c.Base() == p);
    Say("chunk keeps", p[5]);
    Say("chunk too large", c.Adjust(0x80000), c.Size());
    Say("over its maximum", c.Adjust(0x101000), c.Size());
    Say("chunk made smaller", c.Adjust(0x1800), c.Size(), p[5]);
    c.Close();
    RChunk g, h;
    Say("no such chunk", h.OpenGlobal(_L("NgEpocTest"), EFalse));
    Say("global chunk", g.CreateGlobal(_L("NgEpocTest"), 0x1000, 0x1000), h.OpenGlobal(_L("NgEpocTest"), EFalse));
    g.Base()[1] = 77;
    Say("same memory", h.Base()[1]);
    Say("name taken", c.CreateGlobal(_L("NgEpocTest"), 0x1000, 0x1000));
    h.Close();
    g.Close();
}

static void Semaphores(TShared &s)
{
    RThread t;
    TRequestStatus done;
    Say("thread made", t.Create(_L("waiter"), Waiter, KStack, NULL, &s), t.ExitType());
    t.Logon(done);
    t.SetPriority(EPriorityMore);
    t.Resume(); /* runs at once, up to its Wait */
    Say("waits", s.iOrder.Length(), s.iGo.Count(), t.ExitType());
    s.iOrder.Append('m');
    s.iGo.Signal();
    s.iOrder.Append('n');
    RDebug::Print(_L("order %S"), &s.iOrder);
    s.iDone.Wait();
    Ended("waiter ended", t, done);
    s.iGo.Signal(3);
    Say("signalled", s.iGo.Count());
    s.iGo.Wait();
    s.iGo.Wait();
    s.iGo.Wait();
    Say("used up", s.iGo.Count());
    RSemaphore g, h;
    Say("global semaphore", g.CreateGlobal(_L("NgEpocSem"), 2), h.OpenGlobal(_L("NgEpocSem")), h.Count());
    g.Close();
    h.Close();
}

static void Priorities(TShared &s)
{
    RThread t[4];
    TInt i;
    TBuf<2> n;
    s.iOrder.Zero();
    for (i = 0; i < 4; i++) {
        n.Zero();
        n.Append('A' + i);
        t[i].Create(n, Letter, KStack, NULL, &s);
    }
    t[0].SetPriority(EPriorityLess);
    t[1].SetPriority(EPriorityMuchMore);
    t[2].SetPriority(EPriorityMuchLess);
    t[3].SetPriority(EPriorityMore);
    Say("priorities", t[0].Priority(), t[1].Priority(), t[2].Priority());
    TRequestStatus done[4];
    for (i = 0; i < 4; i++) {
        t[i].Logon(done[i]);
    }
    for (i = 0; i < 4; i++) {
        t[i].Resume();
    }
    s.iOrder.Append('-');
    for (i = 0; i < 4; i++) {
        User::WaitForRequest(done[i]);
        t[i].Close();
    }
    RDebug::Print(_L("order %S"), &s.iOrder);
}

static void Mutexes(TShared &s)
{
    Say("mutex free", s.iMutex.Count());
    s.iMutex.Wait(); /* only once: a second Wait would wait for ever */
    Say("mutex held", s.iMutex.Count());
    s.iMutex.Signal();
    RThread a, b;
    TRequestStatus da, db;
    s.iCount = 0;
    a.Create(_L("adder1"), Adder, KStack, NULL, &s);
    b.Create(_L("adder2"), Adder, KStack, NULL, &s);
    a.Logon(da);
    b.Logon(db);
    a.Resume();
    b.Resume();
    Ended("adder ended", a, da);
    Ended("adder ended", b, db);
    Say("added", s.iCount);
}

static void Ends(TShared &s)
{
    RThread t;
    TRequestStatus done;
    t.Create(_L("panics"), Panics, KStack, NULL, NULL);
    t.Logon(done);
    t.Resume();
    Ended("panicked", t, done);
    t.Create(_L("killed"), Sleeper, KStack, NULL, NULL);
    t.Logon(done);
    t.Resume();
    User::After(100000);
    t.Kill(12);
    Ended("killed", t, done);
    t.Create(_L("ended"), Sleeper, KStack, 0x1000, 0x10000, NULL);
    t.Logon(done);
    t.Resume();
    User::After(100000);
    t.Terminate(13);
    Ended("terminated", t, done);
    t.Create(_L("sleeps"), Sleeper, KStack, 0x1000, 0x10000, NULL);
    t.Logon(done);
    Say("logon cancelled", t.LogonCancel(done), done.Int());
    User::WaitForRequest(done);
    t.Kill(0);
    t.Close();

    t.Create(_L("crashes"), Crashes, KStack, NULL, NULL);
    t.Logon(done);
    t.Resume();
    Ended("crashed", t, done);
    t.Create(_L("handle"), BadHandle, KStack, NULL, NULL);
    t.Logon(done);
    t.Resume();
    Ended("bad handle", t, done);
    t.Create(_L("leaves"), Leaves, KStack, NULL, NULL);
    t.Logon(done);
    t.Resume();
    Ended("left", t, done);

    RThread u;
    Say("name", t.Create(_L("twice"), WaitsForGo, KStack, NULL, &s), u.Create(_L("twice"), WaitsForGo, KStack, NULL, &s));
    t.Logon(done);
    t.Resume();
    User::After(50000);
    Say("one waits", s.iGo.Count());
    t.Kill(0);
    Say("none waits", s.iGo.Count());
    Ended("ended waiting", t, done);
    Say("name again", t.Create(_L("twice"), WaitsForGo, KStack, NULL, &s), u.Open(_L("twice")), u.Open(_L("nobody")));
    TFullName full = t.FullName();
    RDebug::Print(_L("full name '%S'"), &full);
    full = RProcess().FullName();
    RDebug::Print(_L("process '%S'"), &full);
    full = s.iGo.FullName(); /* and then its address */
    Say("semaphore", full.Find(_L("::Local-")), full.Length());
    Say("by full name", u.Open(t.FullName()), u.Id() == t.Id());
    u.Close();
    t.Resume();
    s.iGo.Signal();
    User::After(50000);
    Say("exit without logon", t.ExitType(), t.ExitReason(), s.iGo.Count());
    t.Close();
    t.SetHandle(0);

    TShared *two = new TShared;
    two->iCount = s.iCount = 0;
    t.Create(_L("spin1"), Spinner, KStack, NULL, &s);
    u.Create(_L("spin2"), Spinner, KStack, NULL, two);
    t.SetPriority(EPriorityLess);
    u.SetPriority(EPriorityLess);
    t.Resume();
    u.Resume();
    User::After(1000000);
    t.Kill(0);
    u.Kill(0);
    Say("both ran", s.iCount > two->iCount / 2, two->iCount > s.iCount / 2);
    t.Close();
    u.Close();
    delete two;

    s.iCount = 0;
    t.Create(_L("spins"), Spinner, KStack, NULL, &s);
    t.SetPriority(EPriorityLess);
    t.Resume();
    User::After(200000);
    t.Suspend();
    t.Suspend();
    TInt was = s.iCount;
    User::After(200000);
    Say("suspended", was > 0, s.iCount == was);
    t.Resume();
    User::After(200000);
    Say("runs again", s.iCount != was);
    t.Kill(0);
    was = s.iCount;
    User::After(200000);
    Say("is gone", s.iCount == was);
    t.Close();
}

static void Timers(TShared &s)
{
    RTimer a, b;
    TRequestStatus da, db;
    TTime from;
    from.HomeTime();
    Say("timers", a.CreateLocal(), b.CreateLocal());
    a.After(da, 500000);
    b.After(db, 200000);
    User::WaitForRequest(da, db);
    Say("the short one", da.Int() == KRequestPending, db.Int(), Tenths(from) / 2);
    User::WaitForRequest(da);
    Say("the long one", da.Int(), Tenths(from) / 5);
    a.After(da, 5000000);
    a.Cancel();
    User::WaitForRequest(da);
    Say("cancelled", da.Int());
    TTime at;
    at.HomeTime();
    at += TTimeIntervalSeconds(1);
    a.At(da, at);
    User::WaitForRequest(da);
    Say("at a time", da.Int());
    a.At(da, from);
    User::WaitForRequest(da);
    Say("in the past", da.Int());
    a.Close();
    b.Close();

    TRequestStatus status = KRequestPending;
    RThread t;
    TRequestStatus done;
    s.iStatus = &status;
    s.iMain = RThread().Id();
    t.Create(_L("completer"), Completer, KStack, 0x1000, 0x10000, &s);
    t.Logon(done);
    t.Resume();
    User::WaitForRequest(status);
    Say("completed", status.Int());
    Ended("completer ended", t, done);

    s.iOrder.Zero();
    t.Create(_L("active"), ActiveThread, KStack, 0x1000, 0x10000, &s);
    t.Logon(done);
    t.Resume();
    Ended("active ended", t, done);
    RDebug::Print(_L("order %S"), &s.iOrder);
}

int main(int, char **)
{
    TShared *s = new TShared;
    Say("made", s->iGo.CreateLocal(0), s->iDone.CreateLocal(0), s->iMutex.CreateLocal());
    s->iSection.CreateLocal();
    Chunks();
    Semaphores(*s);
    Priorities(*s);
    Mutexes(*s);
    Ends(*s);
    Timers(*s);
    s->iGo.Close();
    s->iDone.Close();
    s->iMutex.Close();
    s->iSection.Close();
    delete s;
    RThread late;
    late.Create(_L("late"), Late, KStack, NULL, NULL);
    late.Resume();
    RDebug::Print(_L("end"));
    return 0;
}
