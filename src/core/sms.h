/* ngage-emu: text messages as they go over the air: the transfer layer's
 * SMS-DELIVER and SMS-SUBMIT (3GPP TS 23.040 9.2) with the GSM 7-bit default
 * alphabet (TS 23.038 6.2.1). */
#ifndef NG_SMS_H
#define NG_SMS_H

#include "ng_types.h"

#define NG_SMS_TEXT   160u /* characters in one message */
#define NG_SMS_DIGITS 20u
#define NG_SMS_TPDU   164u /* the longest SMS-SUBMIT; a DELIVER is shorter */

/* A message for the phone: from this number (digits, a + before them or not),
 * with this text (ASCII without [ \ ] ^ ` { | } ~, which take an escape) and
 * time (seven octets as in 23.040 9.2.3.11). Returns the length, 0 if number
 * or text cannot be sent. */
u32 ng_sms_deliver(u8 out[NG_SMS_TPDU], const char *number, const char *text, const u8 time[7]);

/* Number and text of a message from the phone; '?' for characters that ASCII
 * does not have. 0 if it is none. */
int ng_sms_submit(const u8 *m, u32 n, char number[NG_SMS_DIGITS + 2u], char text[NG_SMS_TEXT + 1u]);

#endif
