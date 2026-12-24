// ngnet.exe: tries the phone's Internet connection.
//
// Makes sure there is a GPRS access point named "Emulator" (APN "internet",
// IP address and name servers from the network), connects with it without
// asking, and then does what E:\ngnet.txt says, one command a line:
//
//   dns HOST            look a name up
//   tcp HOST PORT TEXT  connect, send TEXT (\r and \n as such) and log
//                       what comes back until the other side closes
//   udp HOST PORT TEXT  send a datagram and log the answer
//   keep SECONDS        keep the connection open that long
//   setup               (alone) only make the access point
//
// Everything is logged to the debug port, which ngage-emu shows as
// "[guest] ngnet: ...".
#include <cdbcols.h>
#include <cdbpreftable.h>
#include <commdb.h>
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <es_sock.h>
#include <f32file.h>
#include <in_sock.h>

/* The SDK's _LIT says "const static"; static belongs first. */
#undef _LIT
#define _LIT(name, s) static const TLitC<sizeof(L##s) / 2> name = { sizeof(L##s) / 2 - 1, L##s }

_LIT(KScript, "E:\\ngnet.txt");
_LIT(KApName, "Emulator");
_LIT(KApn, "internet");

static const TInt KWait = 60000000;   // microseconds for one step
static const TInt KSettle = 20000000; // before the first connection

static void Log8(const char *aWhat, const TDesC8 &aText)
{
    // The debug port takes short lines.
    TInt at = 0;
    TBuf<128> d;
    TBuf<32> w;
    w.Copy(TPtrC8((const TUint8 *)aWhat));
    do {
        TInt n = aText.Length() - at;
        if (n > 100) {
            n = 100;
        }
        d.Zero();
        for (TInt i = 0; i < n; i++) {
            TUint8 c = aText[at + i];
            d.Append(c >= 32 && c < 127 ? c : '.');
        }
        RDebug::Print(_L("ngnet: %S %S"), &w, &d);
        at += n;
    } while (at < aText.Length());
}

static void LogN(const char *aWhat, TInt aValue)
{
    TBuf<64> w;
    w.Copy(TPtrC8((const TUint8 *)aWhat));
    RDebug::Print(_L("ngnet: %S %d"), &w, aValue);
}

// The first record's ID in a table whose column has a value, 0 if none.
static TUint32 FindL(CCommsDatabase &aDb, const TDesC &aTable, const TDesC &aName)
{
    TUint32 id = 0;
    CCommsDbTableView *v = aDb.OpenTableLC(aTable);
    TInt r = v->GotoFirstRecord();
    while (r == KErrNone) {
        TBuf<64> name;
        TUint32 this_id = 0;
        v->ReadTextL(TPtrC(COMMDB_NAME), name);
        v->ReadUintL(TPtrC(COMMDB_ID), this_id);
        RDebug::Print(_L("ngnet: %S %d %S"), &aTable, this_id, &name);
        if (!id && (aName.Length() == 0 || name == aName)) {
            id = this_id;
        }
        r = v->GotoNextRecord();
    }
    CleanupStack::PopAndDestroy();
    return id;
}

// Makes the access point the first choice for outgoing connections, used
// without asking.
static void PreferenceL(CCommsDatabase &aDb, TUint32 aIap)
{
    typedef CCommsDbConnectionPrefTableView::TCommDbIapConnectionPref TPref;
    CCommsDbConnectionPrefTableView *v = aDb.OpenConnectionPrefTableLC();
    TBool have = EFalse;
    TInt r = v->GotoFirstRecord();
    while (r == KErrNone) {
        TPref p;
        v->ReadConnectionPreferenceL(p);
        RDebug::Print(_L("ngnet: preference rank %d direction %d prompt %d bearer %d iap %d"),
                      p.iRanking, p.iDirection, p.iDialogPref, p.iBearer.iBearerSet, p.iBearer.iIapId);
        if (p.iRanking == 1 && p.iDirection == ECommDbConnectionDirectionOutgoing) {
            have = ETrue;
            if (p.iBearer.iIapId != aIap || p.iDialogPref != ECommDbDialogPrefDoNotPrompt) {
                p.iBearer.iBearerSet = ECommDbBearerGPRS;
                p.iBearer.iIapId = aIap;
                v->UpdateBearerL(p.iBearer);
                v->UpdateDialogPrefL(ECommDbDialogPrefDoNotPrompt);
                LogN("preference changed to access point", aIap);
            }
        }
        r = v->GotoNextRecord();
    }
    if (!have) {
        TPref p;
        p.iRanking = 1;
        p.iDirection = ECommDbConnectionDirectionOutgoing;
        p.iDialogPref = ECommDbDialogPrefDoNotPrompt;
        p.iBearer.iBearerSet = ECommDbBearerGPRS;
        p.iBearer.iIapId = aIap;
        v->InsertConnectionPreferenceL(p);
        LogN("preference made", 1);
    }
    CleanupStack::PopAndDestroy();
    const TText *names[] = { GPRS_ATTACH_MODE, CONNECTION_ATTEMPTS, REDIAL_ATTEMPTS };
    for (TUint i = 0; i < sizeof names / sizeof names[0]; i++) {
        TUint32 value = 0;
        TPtrC name(names[i]);
        TRAPD(err, aDb.GetGlobalSettingL(name, value));
        RDebug::Print(_L("ngnet: setting %S = %d (%d)"), &name, value, err);
    }
}

// The IAP's ID, made if it is not there yet.
static TUint32 AccessPointL()
{
    CCommsDatabase *db = CCommsDatabase::NewL(EDatabaseTypeIAP);
    CleanupStack::PushL(db);
    TUint32 iap = FindL(*db, TPtrC(IAP), KApName);
    if (!iap) {
        TUint32 service = 0;
        TUint32 modem = FindL(*db, TPtrC(MODEM), _L("Symbian Phonet GPRS"));
        TUint32 location = FindL(*db, TPtrC(LOCATION), _L("Mobile"));
        if (!modem) {
            modem = FindL(*db, TPtrC(MODEM), KNullDesC);
        }
        if (!location) {
            location = FindL(*db, TPtrC(LOCATION), KNullDesC);
        }
        User::LeaveIfError(db->BeginTransaction());
        CCommsDbTableView *v = db->OpenTableLC(TPtrC(OUTGOING_GPRS));
        User::LeaveIfError(v->InsertRecord(service));
        v->WriteTextL(TPtrC(COMMDB_NAME), KApName);
        v->WriteTextL(TPtrC(GPRS_APN), KApn);
        v->WriteUintL(TPtrC(GPRS_PDP_TYPE), 0); // IPv4
        v->WriteUintL(TPtrC(GPRS_REQ_PRECEDENCE), 0);
        v->WriteUintL(TPtrC(GPRS_REQ_DELAY), 0);
        v->WriteUintL(TPtrC(GPRS_REQ_RELIABILITY), 0);
        v->WriteUintL(TPtrC(GPRS_REQ_PEAK_THROUGHPUT), 0);
        v->WriteUintL(TPtrC(GPRS_REQ_MEAN_THROUGHPUT), 0);
        v->WriteUintL(TPtrC(GPRS_MIN_PRECEDENCE), 0);
        v->WriteUintL(TPtrC(GPRS_MIN_DELAY), 0);
        v->WriteUintL(TPtrC(GPRS_MIN_RELIABILITY), 0);
        v->WriteUintL(TPtrC(GPRS_MIN_PEAK_THROUGHPUT), 0);
        v->WriteUintL(TPtrC(GPRS_MIN_MEAN_THROUGHPUT), 0);
        v->WriteBoolL(TPtrC(GPRS_DATA_COMPRESSION), EFalse);
        v->WriteBoolL(TPtrC(GPRS_HEADER_COMPRESSION), EFalse);
        v->WriteBoolL(TPtrC(GPRS_ANONYMOUS_ACCESS), EFalse);
        v->WriteTextL(TPtrC(GPRS_IF_NAME), _L("PPPGPRS"));
        v->WriteTextL(TPtrC(GPRS_IF_NETWORKS), _L("ip"));
        v->WriteBoolL(TPtrC(GPRS_IF_PROMPT_FOR_AUTH), EFalse);
        v->WriteBoolL(TPtrC(GPRS_IP_ADDR_FROM_SERVER), ETrue);
        v->WriteBoolL(TPtrC(GPRS_IP_DNS_ADDR_FROM_SERVER), ETrue);
        v->WriteBoolL(TPtrC(GPRS_ENABLE_LCP_EXTENSIONS), EFalse);
        v->WriteBoolL(TPtrC(GPRS_DISABLE_PLAIN_TEXT_AUTH), EFalse);
        v->WriteUintL(TPtrC(GPRS_AP_TYPE), 0);
        v->WriteUintL(TPtrC(GPRS_IF_AUTH_RETRIES), 0);
        User::LeaveIfError(v->PutRecordChanges());
        CleanupStack::PopAndDestroy();
        v = db->OpenTableLC(TPtrC(IAP));
        User::LeaveIfError(v->InsertRecord(iap));
        v->WriteTextL(TPtrC(COMMDB_NAME), KApName);
        v->WriteUintL(TPtrC(IAP_SERVICE), service);
        v->WriteTextL(TPtrC(IAP_SERVICE_TYPE), TPtrC(OUTGOING_GPRS));
        v->WriteUintL(TPtrC(IAP_MODEM), modem);
        v->WriteUintL(TPtrC(IAP_LOCATION), location);
        User::LeaveIfError(v->PutRecordChanges());
        CleanupStack::PopAndDestroy();
        User::LeaveIfError(db->CommitTransaction());
        LogN("access point made, modem", modem);
    }
    PreferenceL(*db, iap);
    CleanupStack::PopAndDestroy();
    return iap;
}

// Waits for a request, cancelling it after KWait.
static TInt Wait(TRequestStatus &aStatus, void (*aCancel)(TAny *), TAny *aArg)
{
    RTimer timer;
    TRequestStatus late;
    if (timer.CreateLocal() != KErrNone) {
        User::WaitForRequest(aStatus);
        return aStatus.Int();
    }
    timer.After(late, KWait);
    User::WaitForRequest(aStatus, late);
    if (aStatus == KRequestPending) {
        aCancel(aArg);
        User::WaitForRequest(aStatus);
        timer.Close();
        return KErrTimedOut;
    }
    timer.Cancel();
    User::WaitForRequest(late);
    timer.Close();
    return aStatus.Int();
}

static void CancelSocket(TAny *aArg) { ((RSocket *)aArg)->CancelAll(); }
static void CancelResolver(TAny *aArg) { ((RHostResolver *)aArg)->Cancel(); }

static TInt Lookup(RSocketServ &aSs, const TDesC &aHost, TInetAddr &aAddr)
{
    if (aAddr.Input(aHost) == KErrNone) {
        return KErrNone;
    }
    RHostResolver r;
    TInt err = r.Open(aSs, KAfInet, KProtocolInetUdp);
    if (err == KErrNone) {
        TNameEntry entry;
        TRequestStatus st;
        r.GetByName(aHost, entry, st);
        err = Wait(st, CancelResolver, &r);
        r.Close();
        if (err == KErrNone) {
            aAddr = TInetAddr::Cast(entry().iAddr);
        }
    }
    TBuf<40> a;
    aAddr.Output(a);
    RDebug::Print(_L("ngnet: dns %S -> %S (%d)"), &aHost, &a, err);
    return err;
}

static void Talk(RSocketServ &aSs, TBool aTcp, const TDesC &aHost, TInt aPort, const TDesC8 &aText)
{
    TInetAddr addr;
    RSocket s;
    TRequestStatus st;
    TInt err = Lookup(aSs, aHost, addr);
    if (err != KErrNone) {
        return;
    }
    addr.SetPort(aPort);
    err = s.Open(aSs, KAfInet, aTcp ? KSockStream : KSockDatagram,
                 aTcp ? KProtocolInetTcp : KProtocolInetUdp);
    if (err != KErrNone) {
        LogN("socket", err);
        return;
    }
    TInt total = 0;
    TBuf8<512> in;
    if (aTcp) {
        s.Connect(addr, st);
        err = Wait(st, CancelSocket, &s);
        LogN("tcp connect", err);
        if (err == KErrNone && aText.Length()) {
            s.Write(aText, st);
            err = Wait(st, CancelSocket, &s);
            LogN("tcp write", err);
        }
        while (err == KErrNone) {
            TSockXfrLength got;
            s.RecvOneOrMore(in, 0, st, got);
            err = Wait(st, CancelSocket, &s);
            if (err == KErrNone) {
                if (total < 600) {
                    Log8("tcp got", in);
                }
                total += in.Length();
            }
        }
        LogN("tcp ended", err);
        LogN("tcp bytes", total);
    } else {
        TInetAddr from;
        s.SendTo(aText, addr, 0, st);
        err = Wait(st, CancelSocket, &s);
        LogN("udp send", err);
        if (err == KErrNone) {
            s.RecvFrom(in, from, 0, st);
            err = Wait(st, CancelSocket, &s);
            LogN("udp receive", err);
            if (err == KErrNone) {
                Log8("udp got", in);
            }
        }
    }
    s.Close();
}

static void ScriptL(RSocketServ &aSs, const TDesC8 &aAll)
{
    TLex8 all(aAll);
    while (!all.Eos()) {
        TPtrC8 word;
        TBuf<128> host;
        TBuf8<256> text;
        TInt port = 0;
        TLex8 line;
        all.SkipSpace();
        all.Mark();
        while (!all.Eos() && all.Peek() != '\n' && all.Peek() != '\r') {
            all.Inc();
        }
        line.Assign(all.MarkedToken());
        word.Set(line.NextToken());
        if (word == _L8("keep")) {
            line.SkipSpace();
            line.Val(port);
            User::After(port * 1000000);
            continue;
        }
        if (word.Length() == 0) {
            continue;
        }
        host.Copy(line.NextToken().Left(host.MaxLength()));
        if (word == _L8("dns")) {
            TInetAddr a;
            Lookup(aSs, host, a);
            continue;
        }
        line.SkipSpace();
        line.Val(port);
        line.SkipSpace();
        while (!line.Eos() && text.Length() < text.MaxLength()) {
            TChar c = line.Get();
            if (c == '\\' && !line.Eos()) {
                TChar e = line.Get();
                c = e == 'n' ? TChar('\n') : e == 'r' ? TChar('\r')
                                                      : e;
            }
            text.Append(c);
        }
        Talk(aSs, word == _L8("tcp"), host, port, text);
    }
}

static void MainL()
{
    RFs fs;
    RFile f;
    TBuf8<1024> script;
    User::LeaveIfError(fs.Connect());
    if (f.Open(fs, KScript, EFileRead | EFileShareAny) == KErrNone) {
        f.Read(script);
        f.Close();
    }
    fs.Close();
    TUint32 iap = AccessPointL();
    LogN("access point", iap);
    if (script.Left(5) != _L8("setup")) {
        RSocketServ ss;
        // Right after start-up the phone is not registered yet.
        User::After(KSettle);
        User::LeaveIfError(ss.Connect());
        ScriptL(ss, script);
        ss.Close();
    }
}

GLDEF_C TInt E32Main()
{
    CTrapCleanup *cleanup = CTrapCleanup::New();
    TRAPD(err, MainL());
    LogN("done", err);
    delete cleanup;
    return 0;
}
