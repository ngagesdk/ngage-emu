/* Tests for the SIM card model (simcard.c): the exchange ENOS performs at
 * start-up, byte for byte (T=0, ISO/IEC 7816-3; commands from GSM 11.11). */
#include "arm915t.h"
#include "asic.h"
#include "bus.h"
#include "simcard.h"
#include "test.h"

#include <string.h>

static NgSimCard card;
static u8 got[NG_SIM_MAX_OUT * 4];
static int got_n;

/* Sends bytes to the card and collects all it answers. */
static void send(const u8 *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        got_n += ng_simcard_byte(&card, b[i], got + got_n);
    }
}

static void apdu(const u8 *hdr, const u8 *data, int data_n)
{
    got_n = 0;
    send(hdr, 5);
    if (data_n) {
        send(data, data_n);
    }
}

static void sw(const char *name, u8 sw1, u8 sw2)
{
    CHECK_EQ(name, got_n >= 2 ? (got[got_n - 2] << 8) | got[got_n - 1] : 0, (sw1 << 8) | sw2);
}

/* The SIM interface (asic.c) with the card behind it, as ENOS's driver uses
 * it: status +00 (write 1 to clear), receive count minus one +08, data +0C. */
#define UART 0x0C150800u

static NgBus u_bus;
static ArmCpu u_cpu;
static NgAsic u_asic;
static u64 u_t;

static void u_write(u32 reg, u32 v)
{
    u_cpu.cycles = u_t;
    ng_bus_write(&u_bus, UART + reg, v, 2, NULL);
}

static u32 u_read(u32 reg)
{
    u_cpu.cycles = u_t;
    return ng_bus_read(&u_bus, UART + reg, 2, NULL);
}

/* Lets time pass until a status bit in mask is up; 0 if it never comes. */
static u32 u_wait(u32 mask)
{
    u64 end = u_t + 20000000u;
    u32 st;
    while ((st = u_read(0x00) & mask) == 0 && u_t < end) {
        u_t += 1000u;
        ng_asic_advance(&u_asic, u_t);
    }
    return st;
}

/* Sends bytes with the receive count set to want, then reads want bytes. */
static void u_xfer(const u8 *b, int n, int want, u8 *in)
{
    int i;
    u_write(0x08, (u32)want - 1u);
    for (i = 0; i < n; i++) {
        u_write(0x0C, b[i]);
    }
    u_wait(0x10);
    u_write(0x00, 0xFFFFu);
    for (i = 0; i < want; i++) {
        in[i] = (u8)u_read(0x0C);
    }
}

/* ENOS writes EF LOCI after a location update, the last part with a
 * one-byte UPDATE BINARY. With the receive count at 1 for the data byte,
 * the driver must see the transmission finish before the card's status
 * word arrives, or it takes the status's first byte for its own and falls
 * out of step with the card. */
static void test_sim_uart(void)
{
    static const u8 select[5] = { 0xA0, 0xA4, 0x00, 0x00, 0x02 };
    static const u8 loci[2] = { 0x6F, 0x7E };
    static const u8 update[5] = { 0xA0, 0xD6, 0x00, 0x0A, 0x01 };
    static const u8 status_byte = 0x00;
    u8 in[4];
    u32 st;

    ng_bus_init(&u_bus);
    ng_asic_init(&u_asic, &u_bus, &u_cpu);
    ng_asic_reset(&u_asic);
    u_asic.sim_on = 1; /* powered, its ATR already read */

    u_xfer(select, 5, 1, in);
    CHECK_EQ("uart: SELECT procedure byte", in[0], 0xA4);
    u_xfer(loci, 2, 2, in);
    CHECK_EQ("uart: SELECT EF LOCI", (in[0] << 8) | in[1], 0x9F0F);
    u_xfer(update, 5, 1, in);
    CHECK_EQ("uart: UPDATE BINARY procedure byte", in[0], 0xD6);

    u_write(0x08, 0);
    u_write(0x0C, status_byte);
    st = u_wait(0x08 | 0x10);
    CHECK_EQ("uart: sent before the answer arrives", st, 0x08u);
    u_write(0x00, 0xFFFFu);
    u_write(0x08, 1); /* line turned round: the status word */
    u_wait(0x10);
    u_write(0x00, 0xFFFFu);
    in[0] = (u8)u_read(0x0C);
    in[1] = (u8)u_read(0x0C);
    CHECK_EQ("uart: UPDATE BINARY status", (in[0] << 8) | in[1], 0x9000);
}

/* The PIN: 5 bytes of header, the codes with 0xFF after the digits. */
static void test_chv(void)
{
    static const u8 select[5] = { 0xA0, 0xA4, 0x00, 0x00, 0x02 };
    static const u8 ef_imsi[2] = { 0x6F, 0x07 }, ef_iccid[2] = { 0x2F, 0xE2 };
    static const u8 status[5] = { 0xA0, 0xF2, 0x00, 0x00, 0x16 };
    static const u8 read9[5] = { 0xA0, 0xB0, 0x00, 0x00, 0x09 };
    static const u8 verify[5] = { 0xA0, 0x20, 0x00, 0x01, 0x08 }, change[5] = { 0xA0, 0x24, 0x00, 0x01, 0x10 };
    static const u8 disable[5] = { 0xA0, 0x26, 0x00, 0x01, 0x08 }, enable[5] = { 0xA0, 0x28, 0x00, 0x01, 0x08 };
    static const u8 unblock[5] = { 0xA0, 0x2C, 0x00, 0x00, 0x10 };
    static const u8 good[8] = { '2', '4', '6', '8', 0xFF, 0xFF, 0xFF, 0xFF };
    static const u8 bad[8] = { '2', '4', '6', '9', 0xFF, 0xFF, 0xFF, 0xFF };
    static const u8 both[16] = { '2', '4', '6', '8', 0xFF, 0xFF, 0xFF, 0xFF, '1', '3', '5', '7', '9', 0xFF, 0xFF, 0xFF };
    static const u8 puk[16] = { '1', '2', '3', '4', '5', '6', '7', '8', '2', '4', '6', '8', 0xFF, 0xFF, 0xFF, 0xFF };
    u8 atr[NG_SIM_MAX_OUT];
    int i;

    ng_simcard_init(&card, NULL, NULL);
    ng_simcard_reset(&card, atr);
    apdu(verify, good, 8);
    sw("VERIFY CHV while it is off", 0x98, 0x08);
    CHECK_EQ("a PIN of three digits", ng_simcard_set_pin(&card, "246"), -1);
    CHECK_EQ("a PIN with a letter", ng_simcard_set_pin(&card, "246a"), -1);
    CHECK_EQ("a PIN", ng_simcard_set_pin(&card, "2468"), 0);
    apdu(status, NULL, 0);
    CHECK_EQ("STATUS: CHV1 on", got[1 + 13], 0x30);
    apdu(select, ef_iccid, 2);
    apdu(read9, NULL, 0);
    sw("ICCID without the PIN", 0x90, 0x00);
    apdu(select, ef_imsi, 2);
    sw("SELECT without the PIN", 0x9F, 0x0F);
    apdu(read9, NULL, 0);
    sw("IMSI without the PIN", 0x98, 0x04);
    apdu(verify, bad, 8);
    sw("wrong PIN", 0x98, 0x04);
    apdu(status, NULL, 0);
    CHECK_EQ("two tries left", got[1 + 18], 0x82);
    apdu(verify, good, 8);
    sw("right PIN", 0x90, 0x00);
    apdu(status, NULL, 0);
    CHECK_EQ("three tries again", got[1 + 18], 0x83);
    apdu(read9, NULL, 0);
    sw("IMSI with the PIN", 0x90, 0x00);
    apdu(change, both, 16);
    sw("CHANGE CHV", 0x90, 0x00);
    ng_simcard_reset(&card, atr);
    apdu(select, ef_imsi, 2);
    apdu(read9, NULL, 0);
    sw("IMSI after a reset", 0x98, 0x04);
    for (i = 0; i < 3; i++) {
        apdu(verify, good, 8); /* the old one */
        sw("the PIN before", 0x98, i < 2 ? 0x04 : 0x40);
    }
    apdu(verify, both + 8, 8);
    sw("the right PIN, too late", 0x98, 0x40);
    apdu(unblock, both, 16);
    sw("wrong PUK", 0x98, 0x04);
    apdu(unblock, puk, 16);
    sw("PUK", 0x90, 0x00);
    apdu(read9, NULL, 0);
    sw("IMSI after the PUK", 0x90, 0x00);
    apdu(enable, good, 8);
    sw("ENABLE CHV that is on", 0x98, 0x08);
    apdu(disable, good, 8);
    sw("DISABLE CHV", 0x90, 0x00);
    ng_simcard_reset(&card, atr);
    apdu(select, ef_imsi, 2);
    apdu(read9, NULL, 0);
    sw("IMSI with the PIN off", 0x90, 0x00);
    apdu(enable, good, 8);
    sw("ENABLE CHV", 0x90, 0x00);
}

void test_simcard(void)
{
    static const u8 select[5] = { 0xA0, 0xA4, 0x00, 0x00, 0x02 };
    static const u8 df_gsm[2] = { 0x7F, 0x20 };
    static const u8 ef_imsi[2] = { 0x6F, 0x07 };
    static const u8 ef_none[2] = { 0x6F, 0x14 };
    static const u8 status[5] = { 0xA0, 0xF2, 0x00, 0x00, 0x16 };
    static const u8 read9[5] = { 0xA0, 0xB0, 0x00, 0x00, 0x09 };
    static const u8 getresp[5] = { 0xA0, 0xC0, 0x00, 0x00, 0x0F };
    static const u8 badcla[5] = { 0x00, 0xA4, 0x00, 0x00, 0x02 };
    static const u8 imsi[9] = { 0x08, 0x09, 0x10, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98 };
    u8 atr[NG_SIM_MAX_OUT];
    int n;

    ng_simcard_init(&card, NULL, NULL);
    n = ng_simcard_reset(&card, atr);
    CHECK_EQ("ATR length", n, 4);
    CHECK_EQ("ATR TS (direct convention)", atr[0], 0x3B);

    /* SELECT: the INS procedure byte after the header, then 9F len */
    apdu(select, NULL, 0);
    CHECK_EQ("SELECT procedure byte", got_n == 1 ? got[0] : 0, 0xA4);
    got_n = 0;
    send(df_gsm, 2);
    CHECK_EQ("SELECT DF GSM answer length", got_n, 2);
    CHECK_EQ("SELECT DF GSM", got[0], 0x9F);
    CHECK_EQ("DF response length", got[1], 0x16);

    /* STATUS: procedure byte, 22 bytes, 90 00 */
    apdu(status, NULL, 0);
    CHECK_EQ("STATUS length", got_n, 1 + 22 + 2);
    CHECK_EQ("STATUS file id", (got[1 + 4] << 8) | got[1 + 5], 0x7F20);
    CHECK_EQ("STATUS: 3 V and 1.8 V card, CHV1 off", got[1 + 13], 0xB0);
    sw("STATUS SW", 0x90, 0x00);

    /* IMSI: select, GET RESPONSE, READ BINARY */
    apdu(select, ef_imsi, 2);
    sw("SELECT IMSI", 0x9F, 0x0F);
    apdu(getresp, NULL, 0);
    CHECK_EQ("GET RESPONSE length", got_n, 1 + 15 + 2);
    CHECK_EQ("EF IMSI size", (got[1 + 2] << 8) | got[1 + 3], 9);
    apdu(read9, NULL, 0);
    CHECK_EQ("READ BINARY length", got_n, 1 + 9 + 2);
    CHECK_EQ("IMSI bytes", memcmp(got + 1, imsi, 9), 0);
    sw("READ BINARY SW", 0x90, 0x00);

    apdu(select, ef_none, 2);
    sw("SELECT missing file", 0x94, 0x04);
    apdu(badcla, NULL, 0);
    sw("wrong class", 0x6E, 0x00);

    test_chv();
    test_sim_uart();
}
