/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * GNUBoy's link cable. The user interface has the connection to Arena, and gives gnuboy
 * two pipes with these records; ui/cable.h is its side. */
#ifndef CABLE_H
#define CABLE_H

#define CABLE_IN  30 /* the files that gnuboy finds open, or not */
#define CABLE_OUT 31

typedef struct
{
    char what; /* gnuboy's: l list, i invite or agree, n no, x pull it out, b byte, a answer
                * the phone's: u user, . end of the list, ? invitation, c cable is in, e it
                * is out, b and a */
    unsigned char number, byte, spare;
    char name[40];  /* as Arena has it */
    char shown[40]; /* as the phone shows it */
    char text[44];  /* the game, or what is wrong */
} CableNote;

#ifndef CABLE_NOTE_ONLY
int cable_linked(void);
void cable_control(int value); /* written to SC */
void cable_run(int cycles);    /* so many have gone by */
void cable_wait(int us);       /* until the next picture: a byte that comes has its answer */
void cable_look(void);         /* once in each picture, while no cable is in */
void cable_menu(void);
const char *cable_name(void); /* of the other one; NULL: no cable is possible */
/* ngage.c's */
int cable_page(const char *title, const char *const *line, int lines, int at, const char *left, const char *right, int ms);
int cable_key(int ms);
#endif

#endif
