/* A Symbian program for epoc.c: the memory card's number, as games ask for it */
#include <d_mmcif.h>
#include <e32std.h>
#include <e32svr.h>

int main(int, char **)
{
    RMmcCntrlIf card;
    TMmcCardInfo info;
    TBuf<40> number;
    TUint cards = 0;

    TInt error = User::LoadLogicalDevice(_L("GD1DRV"));
    RDebug::Print(_L("The driver: %d"), error);
    error = card.Open(0, card.VersionRequired());
    RDebug::Print(_L("Open: %d"), error);
    if (error) {
        return error;
    }
    error = card.StackInfo(cards);
    RDebug::Print(_L("Cards: %d, %x"), error, cards);
    RDebug::Print(_L("Without a choice: %d"), card.CardInfo(info));
    RDebug::Print(_L("Card 0: %d"), card.SelectCard(0));
    /* The driver of the N-Gage writes 20 bytes, not what the header has */
    TUint8 *bytes = (TUint8 *)&info;
    error = card.CardInfo(info);
    for (TInt i = 15; i >= 0; i--) {
        number.AppendNumFixedWidth(bytes[i], EHex, 2);
    }
    RDebug::Print(_L("Number: %d, %S, type %d"), error, &number, *(TInt *)(bytes + 16));
    card.Close();
    return 42;
}
