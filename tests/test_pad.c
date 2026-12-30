/* A real N-Gage as the controller (src/frontend/pad.h): its messages, and a connection
 * over TCP, without Bluetooth. */
#include "keys.h"
#include "pad.h"

#include <SDL3/SDL.h>
#include <stdio.h>

void test_pad(int *checks, int *failures);

#define CHECK(x)                          \
    do {                                  \
        ++*checks;                        \
        if (!(x)) {                       \
            ++*failures;                  \
            printf("FAIL pad: %s\n", #x); \
        }                                 \
    } while (0)

void test_pad(int *checks, int *failures)
{
    u8 b[20] = { 'N', 'G', 'P', '1', 1 << NG_KEY_UP | 1 << NG_KEY_LSOFT, 0, 0, 0, 'N', 'G', 'P', '1', 0, 1 << (NG_KEY_POWER - 8), 0, 0xfe, 'N', 'G', 'P', '1' };
    unsigned long long address;
    char err[128] = "";
    u32 keys = 0;
    NgPad *p;

    CHECK(ng_pad_address("00:60:57:12:34:56", &address) && address == 0x006057123456ull);
    CHECK(ng_pad_address("006057AbCdEf", &address) && address == 0x006057abcdefull);
    CHECK(!ng_pad_address("00:60:57:12:34", &address) && !ng_pad_address("00:60:57:12:34:5g", &address) && !ng_pad_address("00:60:57:12:34:56:78", &address));

    CHECK(ng_pad_take(b, 7, &keys) == 7 && keys == 0);
    CHECK(ng_pad_take(b, 8, &keys) == 0 && keys == (NG_KEY_BIT(NG_KEY_UP) | NG_KEY_BIT(NG_KEY_LSOFT)));
    CHECK(ng_pad_take(b, 20, &keys) == 4 && b[0] == 'N' && b[3] == '1');
    CHECK(keys == NG_KEY_BIT(NG_KEY_POWER)); /* bits without a key are left out */
    b[0] = 'X';
    CHECK(ng_pad_take(b, 8, &keys) == -1 && keys == NG_KEY_BIT(NG_KEY_POWER));

    CHECK(!ng_pad_open("nowhere", err, (int)sizeof err) && err[0]);
    CHECK(ng_pad_keys(NULL) == 0);
    p = ng_pad_open("tcp:127.0.0.1:9", err, (int)sizeof err); /* nobody there: it goes on trying */
    CHECK(p != NULL);
    SDL_Delay(50);
    CHECK(ng_pad_keys(p) == 0);
    ng_pad_close(p);
}
