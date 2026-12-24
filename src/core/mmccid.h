/* ngage-emu: the memory card's CID (card identification register).
 *
 * 16 bytes, most significant first, as the card sends it (MultiMediaCard
 * system specification 3.x, CID register):
 *   byte 0      MID  manufacturer ID
 *   bytes 1-2   OID  OEM/application ID
 *   bytes 3-8   PNM  product name, 6 ASCII characters
 *   byte 9      PRV  product revision (BCD n.m)
 *   bytes 10-13 PSN  serial number
 *   byte 14     MDT  manufacturing date: month in the high 4 bits, year
 *                    since 1997 in the low 4 bits
 *   byte 15     CRC7 of bytes 0-14 in bits 7-1, bit 0 always 1
 * Copy-protected N-Gage game cards are tied to their card's CID; mmc.c
 * answers with it. */
#ifndef NG_MMCCID_H
#define NG_MMCCID_H

#include "ng_types.h"

#define NG_CID_BYTES 16

/* Default: MID 0, OID "NG", name "NGEMU ", revision 1.0, serial 1,
 * made January 2003 (the N-Gage's launch year), with its CRC. */
extern const u8 ng_cid_default[NG_CID_BYTES];

/* CRC7 (x^7 + x^3 + 1) of n bytes, as the card computes it. */
u8 ng_crc7(const u8 *p, int n);
/* The byte a register or a response ends with: the CRC7 of the n bytes
 * before it, and a 1 bit. */
u8 ng_crc7_byte(const u8 *p, int n);

/* Parses 32 hex digits (or 30: the CRC byte is added). Spaces, dashes and
 * colons are ignored. Returns 1, or 0 with a reason in err. */
int ng_cid_parse(const char *text, u8 out[NG_CID_BYTES], char *err, int errlen);

/* Finds a card ID written into a file or folder name the way N-Gage game
 * archives carry it, "(MMC-ID w3-w2-w1-w0)": the CID's four 32-bit words
 * in hex without leading zeros, last word first. Returns 1 for one with
 * a correct CRC; 2 for one whose CRC byte is wrong (some archives carry
 * hand-edited IDs, or ones with a wrong manufacturer, which nokia.dat
 * tells: nokiadat.h), out then holds it with the CRC corrected; 0 if the
 * name has no "MMC-ID"; -1 if what follows it is not an ID. */
int ng_cid_from_name(const char *name, u8 out[NG_CID_BYTES]);

/* 32 hex digits and a decoded summary, for display. */
void ng_cid_format(const u8 cid[NG_CID_BYTES], char hex[2 * NG_CID_BYTES + 1], char *desc, int desclen);

#endif
