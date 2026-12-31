/* ngboot: what the program, the kernel side and the image maker share. */
#ifndef NGBOOT_SHARED_H
#define NGBOOT_SHARED_H

#define NGBOOT_SLOT_MAGIC 0x544F4C53u /* "SLOT": the patch slot in the driver (make_ldd.py) */
#define NGBOOT_LOAD_PA    0x0A008000u /* where the image goes and starts: SDRAM + 32 KB, as Linux wants */
#define NGBOOT_PAGE       0x1000u
#define NGBOOT_MAX_PAGES  720u /* the page list is in the on-chip RAM, two bytes a page */

/* In the device tree at the image's end: the date and time go into the four
 * bytes after it, in seconds since 1970, the high byte first. */
#define NGBOOT_TIME_MARK 0x3154474Eu /* "NGT1" */
#define NGBOOT_TIME_IN   0x4000u     /* so far from the end */

/* There as well: after this mark comes room for what the system before noted in the
 * on-chip RAM (PhantomOS: how it ended). ngboot's own code goes over it there. */
#define NGBOOT_NOTE_MARK  0x3145474Eu /* "NGE1" */
#define NGBOOT_NOTE_WORDS 48u

#define NGBOOT_NOT_IF_KEY 1u                /* flags: do nothing while a key is held */
#define NGBOOT_QD         2u                /* it should be an N-Gage QD: do nothing if the chip is another one */
#define NGBOOT_NOTE_AT(f) (((f) >> 4) << 2) /* flags from bit 4: the word of the image that the note goes to, 0: none */

/* The driver's request; its layout is make_ldd.py's: four words, then more. */
typedef struct NgBootRequest
{
    unsigned int magic;
    unsigned int chunk; /* virtual address of the image */
    unsigned int pages;
    unsigned int flags;
} NgBootRequest;

#endif
