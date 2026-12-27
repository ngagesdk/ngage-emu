/* ngboot: what the program, the kernel side and the image maker share. */
#ifndef NGBOOT_SHARED_H
#define NGBOOT_SHARED_H

#define NGBOOT_SLOT_MAGIC 0x544F4C53u /* "SLOT": the patch slot in the driver (make_ldd.py) */
#define NGBOOT_LOAD_PA    0x0A008000u /* where the image goes and starts: SDRAM + 32 KB, as Linux wants */
#define NGBOOT_PAGE       0x1000u
#define NGBOOT_MAX_PAGES  720u /* the page list is in the on-chip RAM, two bytes a page */

#define NGBOOT_NOT_IF_KEY 1u /* flags: do nothing while a key is held */

/* The driver's request; its layout is make_ldd.py's: four words, then more. */
typedef struct NgBootRequest
{
    unsigned int magic;
    unsigned int chunk; /* virtual address of the image */
    unsigned int pages;
    unsigned int flags;
} NgBootRequest;

#endif
