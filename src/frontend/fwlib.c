/* ngage-emu: the installed firmwares (see fwlib.h). */
#include "fwlib.h"

#include <SDL3/SDL.h>

#include <string.h>

#define FOLDER        "firmware"
#define NAME_FILE     "NAME.txt"
#define SELECTED_FILE "SELECTED.txt"

static const char *const all_files[] = { NG_FW_FLASH_FILE, NG_FW_ROM_FILE, NG_FW_CHANGES_FILE,
                                         NG_FW_ADSP_FILE, NG_FW_BT_FILE, NAME_FILE };

/* ---- files ---- */

char *ng_fwlib_path(const char *data, int number, const char *file)
{
    char *path = NULL;
    if (number <= 1) {
        SDL_asprintf(&path, "%s%s", data, file);
    } else {
        SDL_asprintf(&path, "%s" FOLDER "/%d/%s", data, number, file);
    }
    return path;
}

typedef struct Wanted
{
    const char *name;
    int found;
} Wanted;

static SDL_EnumerationResult SDLCALL look_for(void *userdata, const char *dirname, const char *name)
{
    Wanted *w = (Wanted *)userdata;
    (void)dirname;
    if (!SDL_strcmp(name, w->name)) {
        w->found = 1;
        return SDL_ENUM_SUCCESS;
    }
    return SDL_ENUM_CONTINUE;
}

int ng_fwlib_file(const char *data, int number, const char *file)
{
    char *dir = ng_fwlib_path(data, number, ""), *path = ng_fwlib_path(data, number, file);
    Wanted w = { file, 0 };
    int there = -1;
    if (dir && path) {
        if (SDL_GetPathInfo(path, NULL)) {
            there = 1;
        } else if (number > 1 && !SDL_GetPathInfo(dir, NULL)) {
            there = 0;
        } else if (SDL_EnumerateDirectory(dir, look_for, &w)) {
            /* A file that cannot be looked at is not one that is missing. */
            there = w.found;
        }
    }
    SDL_free(path);
    SDL_free(dir);
    return there;
}

int ng_fwlib_present(const char *data, int number)
{
    int flash = ng_fwlib_file(data, number, NG_FW_FLASH_FILE);
    return flash ? flash : ng_fwlib_file(data, number, NG_FW_ROM_FILE);
}

int ng_fwlib_next(const char *data, int from)
{
    int i, there;
    for (i = from; i <= NG_FWLIB_MAX; i++) {
        there = ng_fwlib_present(data, i);
        if (there) {
            return there < 0 ? -1 : i;
        }
    }
    return 0;
}

int ng_fwlib_free(const char *data)
{
    int i, there;
    for (i = 1; i <= NG_FWLIB_MAX; i++) {
        there = ng_fwlib_present(data, i);
        if (there <= 0) {
            return there < 0 ? -1 : i;
        }
    }
    return 0;
}

/* A file's first line; 0 if there is no such file. */
static int read_line(const char *path, char *out, size_t cap)
{
    char *text = path ? (char *)SDL_LoadFile(path, NULL) : NULL;
    out[0] = 0;
    if (!text) {
        return 0;
    }
    text[strcspn(text, "\r\n")] = 0;
    SDL_strlcpy(out, text, cap);
    SDL_free(text);
    return 1;
}

/* Next to the old file first, so that a full disk leaves that. */
static int write_line(const char *path, const char *line, char *err, int errlen)
{
    char *part = NULL, *text = NULL;
    int ok;
    SDL_asprintf(&part, "%s.new", path ? path : "");
    SDL_asprintf(&text, "%s\n", line);
    ok = path && part && text && SDL_SaveFile(part, text, SDL_strlen(text)) && SDL_RenamePath(part, path);
    if (!ok) {
        SDL_snprintf(err, (size_t)errlen, "cannot write %s: %s", path ? path : "(data directory)", SDL_GetError());
        if (part) {
            SDL_RemovePath(part);
        }
    }
    SDL_free(part);
    SDL_free(text);
    return ok;
}

int ng_fwlib_remove_file(const char *data, int number, const char *file, char *err, int errlen)
{
    char *path;
    SDL_PathInfo pi;
    int there = ng_fwlib_file(data, number, file), ok = 1;
    if (!there) {
        return 1;
    }
    path = ng_fwlib_path(data, number, file);
    if (there < 0 || !path || !SDL_GetPathInfo(path, &pi)) {
        SDL_snprintf(err, (size_t)errlen, "cannot inspect %s: %s", path ? path : file, SDL_GetError());
        ok = 0;
    } else if (pi.type != SDL_PATHTYPE_FILE || !SDL_RemovePath(path)) {
        SDL_snprintf(err, (size_t)errlen, "cannot remove %s: %s", path,
                     pi.type != SDL_PATHTYPE_FILE ? "not a file" : SDL_GetError());
        ok = 0;
    }
    SDL_free(path);
    return ok;
}

/* ---- one and all ---- */

/* "V" before a version such as 4.03, but not before a QD's SLSW_4_10. */
static const char *v(const NgFirmware *f) { return SDL_isdigit(f->version.version[0]) ? "V" : ""; }

/* The name of one that was given none. */
static void own_name(NgFirmware *f)
{
    if (f->version.model[0]) {
        SDL_snprintf(f->name, sizeof f->name, "%s %s%s", f->version.model, v(f), f->version.version);
    } else {
        SDL_strlcpy(f->name, f->from_rom ? "System ROM" : "Firmware", sizeof f->name);
    }
}

int ng_fwlib_read(const char *data, int number, NgFirmware *out)
{
    char *path;
    u8 *image;
    size_t size = 0;
    memset(out, 0, sizeof *out);
    if (ng_fwlib_present(data, number) <= 0) {
        return 0;
    }
    out->number = number;
    out->from_rom = ng_fwlib_file(data, number, NG_FW_FLASH_FILE) == 0;
    out->has_changes = ng_fwlib_file(data, number, NG_FW_CHANGES_FILE) > 0;
    out->has_adsp = ng_fwlib_file(data, number, NG_FW_ADSP_FILE) > 0;
    path = ng_fwlib_path(data, number, out->from_rom ? NG_FW_ROM_FILE : NG_FW_FLASH_FILE);
    image = path ? (u8 *)SDL_LoadFile(path, &size) : NULL;
    /* A dump of one chip is a NEM-4's (main.c). */
    out->model = image && size == NG_FLASH_IMAGE_SIZE ? ng_model_of_image(image) : ng_model(NG_MODEL_NEM4);
    if (image) {
        ng_fw_version(image, size, &out->version);
    }
    SDL_free(image);
    SDL_free(path);
    path = ng_fwlib_path(data, number, NAME_FILE);
    if (!read_line(path, out->name, sizeof out->name) || !out->name[0]) {
        own_name(out);
    }
    SDL_free(path);
    return 1;
}

int ng_fwlib_list(const char *data, NgFirmware *out, int cap)
{
    int n = 0, i = 0;
    while (n < cap && (i = ng_fwlib_next(data, i + 1)) > 0) {
        n += ng_fwlib_read(data, i, &out[n]);
    }
    return i < 0 ? -1 : n;
}

/* The number text is, or 0. */
static int as_number(const char *text)
{
    size_t digits = strspn(text, "0123456789");
    return digits && !text[digits] && digits < 4 ? SDL_atoi(text) : 0;
}

int ng_fwlib_find(const NgFirmware *list, int n, const char *text)
{
    int i, number = as_number(text);
    for (i = 0; i < n; i++) {
        if (number ? list[i].number == number : !SDL_strcasecmp(list[i].name, text)) {
            return list[i].number;
        }
    }
    return 0;
}

void ng_fwlib_describe(const NgFirmware *f, char *out, int cap)
{
    if (f->version.model[0]) {
        SDL_snprintf(out, (size_t)cap, "%s, version %s of %s", f->version.model, f->version.version, f->version.date);
    } else {
        SDL_strlcpy(out, "without a version text", (size_t)cap);
    }
    SDL_strlcat(out, f->from_rom ? ", only a system ROM dump" : "", (size_t)cap);
    SDL_strlcat(out, f->has_changes ? ", with saved phone state" : ", not used yet", (size_t)cap);
    SDL_strlcat(out, f->has_adsp || !f->model->has_adsp ? "" : ", no audio DSP image", (size_t)cap);
}

/* ---- which one a run uses ---- */

int ng_fwlib_selected(const char *data, char *err, int errlen)
{
    char *path = NULL, line[32];
    int first = ng_fwlib_next(data, 1), number;
    if (first < 0) {
        SDL_snprintf(err, (size_t)errlen, "cannot read data directory %s: %s", data, SDL_GetError());
        return -1;
    }
    SDL_asprintf(&path, "%s" SELECTED_FILE, data);
    number = first && read_line(path, line, sizeof line) ? as_number(line) : 0;
    SDL_free(path);
    if (!number) {
        return first;
    }
    if (number > NG_FWLIB_MAX || ng_fwlib_present(data, number) <= 0) {
        /* Another one in its place would be another phone. */
        SDL_snprintf(err, (size_t)errlen, "the selected firmware, number %d, is not there: select one with ngage-emu firmware NAME",
                     number);
        return -1;
    }
    return number;
}

int ng_fwlib_select(const char *data, int number, char *err, int errlen)
{
    char *path = NULL, line[16];
    int ok;
    if (ng_fwlib_present(data, number) <= 0) {
        SDL_snprintf(err, (size_t)errlen, "no firmware is installed as number %d", number);
        return 0;
    }
    SDL_asprintf(&path, "%s" SELECTED_FILE, data);
    SDL_snprintf(line, sizeof line, "%d", number);
    ok = write_line(path, line, err, errlen);
    SDL_free(path);
    return ok;
}

/* ---- names ---- */

/* Does another firmware than `number` have this name? */
static int taken(const NgFirmware *list, int n, const char *name, int number)
{
    int i;
    for (i = 0; i < n; i++) {
        if (list[i].number != number && !SDL_strcasecmp(list[i].name, name)) {
            return 1;
        }
    }
    return 0;
}

static int list_all(const char *data, NgFirmware **list, char *err, int errlen)
{
    int n;
    *list = (NgFirmware *)SDL_malloc(NG_FWLIB_MAX * sizeof **list);
    n = *list ? ng_fwlib_list(data, *list, NG_FWLIB_MAX) : -1;
    if (n < 0) {
        SDL_snprintf(err, (size_t)errlen, "cannot read data directory %s: %s", data, SDL_GetError());
        SDL_free(*list);
        *list = NULL;
    }
    return n;
}

int ng_fwlib_check_name(const char *name, char *err, int errlen)
{
    size_t i, len = SDL_strlen(name);
    for (i = 0; i < len && name[i] >= ' ' && name[i] <= '~'; i++) {
    }
    if (!len || i < len || len >= NG_FWLIB_NAME || name[0] == ' ' || name[len - 1] == ' ' || name[0] == '-') {
        SDL_snprintf(err, (size_t)errlen,
                     "a firmware's name has 1 to %d ASCII characters, no space at its ends and no dash at its start",
                     NG_FWLIB_NAME - 1);
        return 0;
    }
    if (!name[strspn(name, "0123456789")]) {
        SDL_snprintf(err, (size_t)errlen, "a firmware's name cannot be a number");
        return 0;
    }
    return 1;
}

int ng_fwlib_rename(const char *data, int number, const char *name, char *err, int errlen)
{
    NgFirmware *list;
    char *path;
    int n, ok = 0;
    if (!ng_fwlib_check_name(name, err, errlen)) {
        return 0;
    }
    n = list_all(data, &list, err, errlen);
    if (n < 0) {
        return 0;
    }
    if (taken(list, n, name, number)) {
        SDL_snprintf(err, (size_t)errlen, "there is another firmware named %s", name);
    } else {
        path = ng_fwlib_path(data, number, NAME_FILE);
        ok = write_line(path, name, err, errlen);
        SDL_free(path);
    }
    SDL_free(list);
    return ok;
}

int ng_fwlib_auto_name(const char *data, int number, char *err, int errlen)
{
    NgFirmware *list, own;
    char name[NG_FWLIB_NAME], *path;
    int n, i, ok = 1;
    if (!ng_fwlib_remove_file(data, number, NAME_FILE, err, errlen)) {
        return 0;
    }
    n = list_all(data, &list, err, errlen);
    if (n < 0) {
        return 0;
    }
    if (ng_fwlib_read(data, number, &own) && taken(list, n, own.name, number)) {
        for (i = 2; i <= NG_FWLIB_MAX + 1; i++) {
            SDL_snprintf(name, sizeof name, "%.40s (%d)", own.name, i);
            if (!taken(list, n, name, number)) {
                break;
            }
        }
        path = ng_fwlib_path(data, number, NAME_FILE);
        ok = write_line(path, name, err, errlen);
        SDL_free(path);
    }
    SDL_free(list);
    return ok;
}

/* ---- removing ---- */

int ng_fwlib_remove(const char *data, int number, char *err, int errlen)
{
    char *path = NULL, ignored[256];
    size_t i;
    const int selected = ng_fwlib_selected(data, ignored, (int)sizeof ignored);
    int next;
    if (ng_fwlib_present(data, number) <= 0) {
        SDL_snprintf(err, (size_t)errlen, "no firmware is installed as number %d", number);
        return 0;
    }
    /* Only the files known here: anything else in its folder is someone's. */
    for (i = 0; i < SDL_arraysize(all_files); i++) {
        if (!ng_fwlib_remove_file(data, number, all_files[i], err, errlen)) {
            return 0;
        }
    }
    if (number > 1) {
        path = ng_fwlib_path(data, number, "");
        if (path) {
            path[SDL_strlen(path) - 1] = 0;
            SDL_RemovePath(path); /* fails if it is not empty, which is fine */
        }
        SDL_free(path);
    }
    if (selected != number) {
        return 1;
    }
    next = ng_fwlib_next(data, 1);
    if (next > 0) {
        return ng_fwlib_select(data, next, err, errlen);
    }
    path = NULL;
    SDL_asprintf(&path, "%s" SELECTED_FILE, data);
    if (path) {
        SDL_RemovePath(path);
    }
    SDL_free(path);
    return 1;
}
