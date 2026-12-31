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
 * or i XOR 2, or i XOR 6, and T starting 00 04 00 0B. A unique
 * token/manufacturer pair verified against the original card-root nokia.dat
 * takes precedence. Without a match, retain the old two-family rule and
 * report the result as unverified. See RazvanG's 2026-12-31 CID update.
 *
 * The token is CID bytes 1-8 (the OEM ID and the product name). The game
 * gets its card's information from the MMC driver (DoControl 6, 20
 * bytes), the CID's 16 bytes there in reverse order, and takes its token
 * from bytes 14 down to 7, that is CID bytes 1 to 8 (RazvanG's review of
 * this integration, after SecurityLab CFG18). Checked: Glimmerati's nc.dat
 * gives 00 04 00 0B 24 18 4A 6C, bytes 1-8 of a real Glimmerati card's
 * CID (MMC-ID 5075817-6c0100c6-b24184a-7000400). The CID reaches the
 * driver as the card sends it, through the same response path as the CSD,
 * from which the phone gets the card's size right. Not checked: the
 * driver's 20-byte answer itself, which only a game asks for. The rest of
 * the CID is not part of the check. A game's card is write-protected
 * (CSD TMP_WRITE_PROTECT), and the game checks that too. */
#ifndef NG_ECP_H
#define NG_ECP_H

#include "ng_types.h"

#include <stddef.h>

#define NG_ECP_TOKEN 8

/* Decrypts nc.dat (16 bytes) with the tables in cwivenc.dat. Returns 1,
 * or 0 with a reason in err. */
int ng_ecp_decrypt(const u8 *nc, size_t nc_n, const u8 *wb, size_t wb_n, u8 plain[16], char *err, int errlen);

/* Recover a token and, only with unique independent evidence, its MID.
 * digest must be the exact 20-byte card-root nokia.dat or NULL.
 * manufacturer is -1 for unverified results. Distinct verified matches fail closed.
 * An embedded reference table is qualified against the RH-29 4.10 digest data.
 * A verified result does not recover the complete original physical CID. */
enum {
    NG_ECP_NO_IDENTITY = 0,
    NG_ECP_UNVERIFIED_LEGACY = 1,
    NG_ECP_VERIFIED_NOKIA_DAT = 2
};
int ng_ecp_identity(const u8 plain[16], const u8 *digest, size_t digest_n,
                    u8 token[NG_ECP_TOKEN], int *manufacturer, char *err, int errlen);

/* Historical compatibility API: no digest, old unique-solution gate. */
int ng_ecp_affine(const u8 plain[16], u8 token[NG_ECP_TOKEN], char *err, int errlen);

/* The product revision of the ECP cards whose CID is known (Glimmerati,
 * FIFA 2004): 0.1. */
#define NG_ECP_PRV 0x01

/* Puts the token into CID bytes 1-8 of cid and sets its CRC; unless the
 * CID is a real card's (genuine), also the revision NG_ECP_PRV into byte
 * 9. The game's files hold only the token: the manufacturer, revision,
 * serial and date are the physical card's own, and a real card's are
 * kept. */
void ng_ecp_apply(u8 cid[16], const u8 token[NG_ECP_TOKEN], int genuine);

/* Whether cid already carries the token. */
int ng_ecp_matches(const u8 cid[16], const u8 token[NG_ECP_TOKEN]);

#endif
