/* A Symbian program for epoc.c: text, the heap, a leave, sorting, waiting. It ends
 * with 42. */
#include <e32base.h>
#include <e32math.h>
#include <e32std.h>
#include <e32svr.h>

static void WorkL(TInt n)
{
    HBufC *text = HBufC::NewLC(40);
    text->Des().Copy(_L("made on the heap"));
    text->Des().UpperCase();
    RDebug::Print(_L("%S"), text);
    if (n > 2) {
        User::Leave(-7);
    }
    CleanupStack::PopAndDestroy();
}

int main(int, char **)
{
    RDebug::Print(_L("Hello from a Symbian program"));
    TBuf<40> b(_L("12 x 12 = "));
    b.AppendNum(12 * 12);
    RDebug::Print(_L("%S"), &b);
    TInt64 big(1000000);
    big *= 1000000;
    big /= 7;
    RDebug::Print(_L("10^12 / 7 = %d (low word)"), big.Low());
    TRAPD(error, WorkL(3));
    RDebug::Print(_L("It left with %d and was caught"), error);
    CArrayFixFlat<TInt> *a = new CArrayFixFlat<TInt>(4);
    for (TInt i = 0; i < 10; i++) {
        a->AppendL(100 - i * i);
    }
    TKeyArrayFix key(0, ECmpTInt);
    a->Sort(key);
    RDebug::Print(_L("Sorted: %d %d %d ... %d"), a->At(0), a->At(1), a->At(2), a->At(9));
    delete a;
    User::After(500000);
    RDebug::Print(_L("Half a second later"));
    return 42;
}
