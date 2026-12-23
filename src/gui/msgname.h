/* ngage-emu-gui: what is known of the messages between the phone's
 * operating system and its cellular DSP (cell.h, asic.c), in words. */
#ifndef GUI_MSGNAME_H
#define GUI_MSGNAME_H

#include "ng_types.h"

#include <stddef.h>

/* Describes a whole message, header first. */
void gui_msg_name(const u8 *b, int n, int from_phone, char *out, size_t cap);
/* Is it one of those that come many times a second from a cell where
 * nothing happens: broadcasts, empty paging blocks, the signal's level? */
int gui_msg_routine(const u8 *b, int n, int from_phone);

#endif
