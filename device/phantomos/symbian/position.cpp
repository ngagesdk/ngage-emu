/* What CMdaAudioOutputStream says of how much has been played: five buffers of
 * 250 ms, until they have run dry, the same again, after a stop, and with a stop
 * in between. Prints about the same on Symbian and on Linux with epoc.c. */
#include <e32base.h>
#include <e32svr.h>
#include <mda/common/audio.h>
#include <mdaaudiooutputstream.h>

const TInt KSize = 4000;

class CPosition : public CTimer, public MMdaAudioOutputStreamCallback
{
  public:
    CPosition() : CTimer(EPriorityStandard) {}
    ~CPosition() { delete iStream; }
    CMdaAudioOutputStream *iStream;
    TInt iPhase, iLeft, iTicks;
    TUint iStart;
    TUint8 iData[KSize];
    TPtrC8 iText;
    TMdaAudioDataSettings iSettings;

    void MakeL()
    {
        ConstructL();
        CActiveScheduler::Add(this);
        iStream = CMdaAudioOutputStream::NewL(*this);
        iStart = User::TickCount();
        iStream->Open(&iSettings);
    }
    void Say(const char *aWhat, TInt aError)
    {
        TPtrC8 p((const TUint8 *)aWhat);
        TBuf<20> t;
        t.Copy(p);
        TInt64 at = iStream->Position().Int64();
        RDebug::Print(_L("%d ms, %S %d: %d"), (User::TickCount() - iStart) * 1000 / 64, &t, aError, at.Low());
    }
    void Write()
    {
        iText.Set(iData, KSize);
        TRAPD(error, iStream->WriteL(iText));
        Say("write", error);
        iLeft--;
    }
    void Go()
    {
        iLeft = 5;
        Write();
        Write();
    }
    virtual void MaoscOpenComplete(TInt aError)
    {
        Say("open", aError);
        TRAPD(error, iStream->SetAudioPropertiesL(TMdaAudioDataSettings::ESampleRate8000Hz, TMdaAudioDataSettings::EChannelsMono));
        Say("properties", error);
        Go();
        After(100000);
    }
    virtual void MaoscBufferCopied(TInt aError, const TDesC8 &)
    {
        Say("copied", aError);
        if (iLeft > 0 && !aError) {
            Write();
        }
    }
    virtual void MaoscPlayComplete(TInt aError)
    {
        Say("complete", aError);
        if (iPhase == 1) {
            iStream->Stop();
            Say("stopped", 0);
            iTicks = 0;
        }
        if (iPhase == 4) {
            CActiveScheduler::Stop();
        } else if (iPhase != 2) { /* there RunL stops it */
            iPhase++;
            Go();
        }
    }
    void RunL()
    {
        Say("time", 0);
        if (iPhase == 2 && ++iTicks == 4) {
            iPhase = 3;
            iStream->Stop();
            Say("stop", 0);
        }
        After(100000);
    }
};

GLDEF_C TInt E32Main()
{
    CTrapCleanup *cleanup = CTrapCleanup::New();
    CActiveScheduler *scheduler = new CActiveScheduler;
    CActiveScheduler::Install(scheduler);
    CPosition *position = new CPosition;
    TRAPD(error, position->MakeL());
    if (!error) {
        CActiveScheduler::Start();
    }
    RDebug::Print(_L("end: %d"), error);
    delete position;
    delete scheduler;
    delete cleanup;
    return 0;
}
