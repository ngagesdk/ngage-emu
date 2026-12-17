/* ngage-emu: the memory card token of ECP-protected N-Gage games.
 *
 * ECP-protected games check the card they run from: they ask the MMC
 * driver for its card information (DoControl 6) and compare 8 bytes of it
 * with a token kept, encrypted, in the game's own files. Per RazvanG's
 * FeatureLab research note ("N-Gage FeatureLab: ECP MMC ID Token
 * Recovery", FeatureLab 0.9.6):
 *   nc.dat       16 bytes, the token encrypted
 *   cwivenc.dat  white-box AES decryption tables for this title
 *                ("Standard_Beta", version 2)
 *   cis.dat, cwp.dat  part of the set; not used for the token
 * The 16 decrypted bytes L encode the token T as L[i] = a*T[i] + b + f(i)
 * and L[i+8] = L[i] + delta (mod 256), i = 0..7, with an odd a, f(i) = i
 * or i XOR 2, and T starting 00 04 00 0B; exactly one solution must fit.
 *
 * The token is CID bytes 1-8 (the OEM ID and the product name): the game
 * takes bytes 14 down to 7 of the card ID read as four little-endian
 * words, the CID's words in reverse order (checked against an archive's
 * "(MMC-ID ...)" name, see mmccid.h). The rest of the CID is not part of
 * the check. */
#ifndef NG_ECP_H
#define NG_ECP_H

#include "ng_types.h"

#include <stddef.h>

#define NG_ECP_TOKEN 8

/* Decrypts nc.dat (16 bytes) with the tables in cwivenc.dat. Returns 1,
 * or 0 with a reason in err. */
int ng_ecp_decrypt(const u8 *nc, size_t nc_n, const u8 *wb, size_t wb_n, u8 plain[16], char *err, int errlen);

/* Finds the token in decrypted bytes. Returns 1, or 0 with a reason. */
int ng_ecp_affine(const u8 plain[16], u8 token[NG_ECP_TOKEN], char *err, int errlen);

/* The product revision of the ECP cards whose CID is known (Glimmerati,
 * FIFA 2004): 0.1. */
#define NG_ECP_PRV 0x01

/* Puts the token into CID bytes 1-8 of cid, the revision NG_ECP_PRV into
 * byte 9, and sets its CRC. The game's files hold only the token: the
 * manufacturer, serial and date are the card's own. */
void ng_ecp_apply(u8 cid[16], const u8 token[NG_ECP_TOKEN]);

/* Whether cid already carries the token. */
int ng_ecp_matches(const u8 cid[16], const u8 token[NG_ECP_TOKEN]);

#endif
