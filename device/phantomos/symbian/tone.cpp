/* Plays tones by CMdaAudioOutputStream: a second each of 200 Hz and 1 kHz at
 * 8000 samples a second and full volume, then 200 Hz at lower volumes. The same
 * is to be heard on Symbian and on Linux with epoc.c. */
#include <e32base.h>
#include <e32svr.h>
#include <mda/common/audio.h>
#include <mdaaudiooutputstream.h>

const TInt KSamples = 512;
const TInt KTones = 7;

class CTone : public CBase, public MMdaAudioOutputStreamCallback
{
  public:
    CMdaAudioOutputStream *iStream;
    TInt iTone, iBlock, iPhase, iNext;
    TInt16 iData[2][KSamples];
    TPtrC8 iText[2];
    TMdaAudioDataSettings iSettings;

    void Fill()
    {
        /* a quarter of a sine, by thirds of a degree would be too much: 32 steps */
        static const TInt KSine[] = { 0, 804, 1606, 2404, 3196, 3981, 4756, 5520, 6270, 7005, 7723, 8423, 9102, 9760, 10394, 11003, 11585, 12140, 12665, 13160, 13623, 14053, 14449, 14811, 15137, 15426, 15679, 15893, 16069, 16207, 16305, 16364, 16384 };
        TInt step = (iTone == 1 ? 1000 : 200) * 65536 / 8000;
        for (TInt i = 0; i < KSamples; i++) {
            TInt at = (iPhase >> 9) & 127, part = at & 31, v = KSine[at & 32 ? 32 - part : part];
            iData[iNext][i] = (TInt16)((at & 64 ? -v : v) >> 1);
            iPhase += step;
        }
        iText[iNext].Set((const TUint8 *)iData[iNext], KSamples * 2);
        TRAPD(error, iStream->WriteL(iText[iNext]));
        if (error) {
            RDebug::Print(_L("write: %d"), error);
        }
        iNext ^= 1;
        if (++iBlock == 16) {
            iBlock = 0;
            iTone++;
            if (iTone >= 2 && iTone < KTones) {
                static const TInt KParts[] = { 8, 6, 4, 2, 1 };
                iStream->SetVolume(iStream->MaxVolume() * KParts[iTone - 2] / 9);
                RDebug::Print(_L("volume %d"), iStream->Volume());
            }
        }
    }
    virtual void MaoscOpenComplete(TInt aError)
    {
        RDebug::Print(_L("open: %d, volume %d of %d"), aError, iStream->Volume(), iStream->MaxVolume());
        TRAPD(error, iStream->SetAudioPropertiesL(TMdaAudioDataSettings::ESampleRate8000Hz, TMdaAudioDataSettings::EChannelsMono));
        iStream->SetVolume(iStream->MaxVolume());
        RDebug::Print(_L("properties: %d, volume %d"), error, iStream->Volume());
        Fill();
        Fill();
    }
    virtual void MaoscBufferCopied(TInt, const TDesC8 &)
    {
        if (iTone < KTones) {
            Fill();
        }
    }
    virtual void MaoscPlayComplete(TInt aError)
    {
        RDebug::Print(_L("complete: %d"), aError);
        CActiveScheduler::Stop();
    }
};

GLDEF_C TInt E32Main()
{
    CTrapCleanup *cleanup = CTrapCleanup::New();
    CActiveScheduler *scheduler = new CActiveScheduler;
    CActiveScheduler::Install(scheduler);
    CTone *tone = new CTone;
    TRAPD(error, tone->iStream = CMdaAudioOutputStream::NewL(*tone));
    RDebug::Print(_L("new: %d"), error);
    if (!error) {
        tone->iStream->Open(&tone->iSettings);
        CActiveScheduler::Start();
        delete tone->iStream;
    }
    RDebug::Print(_L("end"));
    delete tone;
    delete scheduler;
    delete cleanup;
    return 0;
}
