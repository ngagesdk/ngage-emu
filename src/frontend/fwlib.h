/* ngage-emu: the installed firmwares, for the emulator and its front-end.
 *
 * Each has a number and a folder of its own. Number 1 is in the data
 * directory itself, where the only one there could be always was; the
 * others are in its folder "firmware": firmware/2, firmware/3 and so on.
 * A folder holds
 *   FLASH.BIN or SYM.ROM  the firmware
 *   FLASH-CHANGES.BIN     what the phone has written to its flash since: its
 *                         C: drive and settings, which belong to this firmware
 *   ADSP.USB              the audio DSP's image, if there is one
 *   BTMODULE.BIN          the Bluetooth module's firmware, if there is one
 *   NAME.txt              its name, if that is not its model and version
 * The model and version are read from the firmware itself (nokiafw.h).
 * SELECTED.txt in the data directory has the number of the one a run uses;
 * without it, that is the first. The emulator's settings, such as the IMEI,
 * are in the data directory and count for all of them.
 *
 * `data` is the data directory with a separator at its end. */
#ifndef NG_FWLIB_H
#define NG_FWLIB_H

#include "model.h"
#include "nokiafw.h"

#define NG_FWLIB_MAX  99 /* the highest number */
#define NG_FWLIB_NAME 48

#define NG_FW_ROM_FILE     "SYM.ROM"
#define NG_FW_FLASH_FILE   "FLASH.BIN"
#define NG_FW_CHANGES_FILE "FLASH-CHANGES.BIN"
#define NG_FW_ADSP_FILE    "ADSP.USB"
#define NG_FW_BT_FILE      "BTMODULE.BIN"

typedef struct NgFirmware
{
    int number;
    char name[NG_FWLIB_NAME];
    const NgModel *model; /* the phone it is for */
    NgFwVersion version;  /* its texts are empty when it has none */
    int from_rom;         /* a SYM.ROM dump */
    int has_changes, has_adsp;
} NgFirmware;

/* The path of a firmware's file, to be freed with SDL_free. "" as file: its
 * folder, with a separator at the end. */
char *ng_fwlib_path(const char *data, int number, const char *file);

/* 1 if this file of a firmware is there, 0 if not, -1 if the folder cannot
 * be read (SDL_GetError says why). */
int ng_fwlib_file(const char *data, int number, const char *file);

/* Is a firmware installed under this number? 1, 0 or -1, as above. */
int ng_fwlib_present(const char *data, int number);

/* The lowest number with a firmware from `from` on; 0 for none, -1 on error. */
int ng_fwlib_next(const char *data, int from);

/* The lowest number without one, 0 when all are taken, -1 on error. */
int ng_fwlib_free(const char *data);

/* Reads what is known of one firmware; 0 if it is not there. */
int ng_fwlib_read(const char *data, int number, NgFirmware *out);

/* All of them, by number. Returns how many, -1 on error. */
int ng_fwlib_list(const char *data, NgFirmware *out, int cap);

/* The one a name or number means, 0 for none. Capitals do not matter. */
int ng_fwlib_find(const NgFirmware *list, int n, const char *text);

/* The number a run uses. 0: nothing is installed; -1 with a reason in err:
 * an error, or the one selected is no longer there. */
int ng_fwlib_selected(const char *data, char *err, int errlen);

/* These return 1, or 0 with a reason in err. */
int ng_fwlib_select(const char *data, int number, char *err, int errlen);
/* A name has 1 to 47 letters, digits and other ASCII characters, but is not
 * a number. ng_fwlib_rename also refuses one that another firmware has. */
int ng_fwlib_check_name(const char *name, char *err, int errlen);
int ng_fwlib_rename(const char *data, int number, const char *name, char *err, int errlen);
/* Removes a firmware with all that belongs to it, for good. If it was the
 * one selected, the first of the others is. */
int ng_fwlib_remove(const char *data, int number, char *err, int errlen);
/* Removes one file of a firmware, if it is there. */
int ng_fwlib_remove_file(const char *data, int number, const char *file, char *err, int errlen);
/* Forgets the name given to a firmware: it is its model and version again,
 * with a number after it when another one has that name. */
int ng_fwlib_auto_name(const char *data, int number, char *err, int errlen);

/* Its model, version, date and what is kept with it, for people. */
void ng_fwlib_describe(const NgFirmware *f, char *out, int cap);

#endif
