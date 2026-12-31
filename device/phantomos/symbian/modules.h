/* Loads a program or library from the memory card (E32 images of Symbian 6.1),
 * with the libraries that it needs, which are on the card or in the phone's
 * flash. For kernel.h. */

/* What a file has at its start. The words of a library in the flash (see
 * ROM_*) are others. */
enum
{
    E32_UID1 = 0,
    E32_UID3 = 2,
    E32_MARK = 4, /* "EPOC" */
    E32_CODE = 12,
    E32_DATA,
    E32_HEAP_MIN,
    E32_HEAP_MAX,
    E32_STACK,
    E32_BSS,
    E32_ENTRY,
    E32_CODE_BASE,
    E32_DATA_BASE,
    E32_LIBRARIES, /* how many it needs */
    E32_EXPORT_AT,
    E32_EXPORTS,
    E32_TEXT, /* the size of the code without the addresses of imports, which come next */
    E32_CODE_AT,
    E32_DATA_AT,
    E32_IMPORT_AT,
    E32_RELOC_AT,
    E32_DATA_RELOC_AT,
    E32_WORDS = 31
};
enum
{
    ROM_ENTRY = 4,
    ROM_CODE = 5,
    ROM_DATA = 6,
    ROM_DATA_SIZE = 9,
    ROM_BSS = 10,
    ROM_HEAP_MIN = 11,
    ROM_HEAP_MAX = 12,
    ROM_STACK = 13,
    ROM_EXPORTS = 15,
    ROM_EXPORT_LIST = 16,
    ROM_DATA_BASE = 22,
    ROM_WORDS = 25
};
#ifndef POSIX_FADV_DONTNEED
#define POSIX_FADV_DONTNEED 4
#endif
#define UID_LIBRARY 0x10000079u
#define UID_PROGRAM 0x1000007au
#define MARK_EPOC   0x434f5045u

/* What was loaded from the card. Its header looks as if it were in the flash. */
static struct module
{
    u32 header[ROM_WORDS], size;
    int started; /* its start code was called */
    char path[PATH_SIZE];
} modules[64];

static u32 stream_new_for_games(u32 *callback);

/* Games ask HAL for the phone's model, by themselves (SSX Out of Bounds) or in
 * GAMEUTILS.DLL, and on the first one leave their vibration out; so does the library
 * for it, see vibra.h. If a game has that library, the phone is a later model. */
#define VIBRA_LIBRARY 0x101fb429u
#define HAL           0x100039e8u
#define HAL_MODEL     4 /* the library asks for this one, SSX and GAMEUTILS.DLL for the next */
#define HAL_MACHINE   5
#define NGAGE         0x101f8c19u
#define LATER_NGAGE   0x101fb2b0u /* "GD102" in GAMEUTILS.DLL */

static u32 hal_get; /* HAL::Get() */
static int has_vibration;

static int hal_get_for_games(int what, u32 *value)
{
    int error = ((int (*)(int, u32 *))hal_get)(what, value);

    if ((what == HAL_MODEL || what == HAL_MACHINE) && !error && has_vibration && *value == NGAGE) {
        *value = LATER_NGAGE;
    }
    return error;
}

/* The name of a file as Symbian would write it */
static int symbian_name(u16 *to, const char *path)
{
    u32 n = (u32)strlen(card_folder);
    int i;

    path += !strncmp(path, card_folder, n) && path[n] == '/' ? n : 0;
    to[0] = 'E';
    to[1] = ':';
    for (i = 0; path[i] && i < 250; i++) {
        to[i + 2] = path[i] == '/' ? '\\' : (u8)path[i];
    }
    return i + 2;
}

/* A library in the flash, by the number in an import's name: "WS32[10003b21].DLL".
 * All that games ask for are in this folder. To look through the flash itself took a
 * phone a second for each library that is not there. */
static u32 library_in_rom(u32 uid)
{
    u32 folder = rom_path("system/libs"), at, end;

    if (!uid || !folder) {
        return 0;
    }
    end = folder + 4 + *(u32 *)folder;
    for (at = folder + 4; at < end; at += (10u + ((u8 *)at)[9] * 2u + 3u) & ~3u) {
        const u32 *h = (const u32 *)((u32 *)at)[1]; /* its header is right before its code */

        if (!(((u8 *)at)[8] & 0x10) && h && !((u32)h & 3) && h[0] == UID_LIBRARY && h[2] == uid && h[5] == (u32)h + 100) {
            return (u32)h;
        }
    }
    return 0;
}

/* Games sold on cards call one function to see whether the card is one of those.
 * For a game whose folder does not tell the number of its card there is no answer,
 * so the function returns at once, as in https://mupf.dev/ngage-copy-protection-analysis.html */
static u32 no_answer(u32 a) { return a; }

/* Faster ones of EUSER's functions for float and double: float.S, which goes on with those
 * of the ROM in float_rom when a number is unusual. A difference is a sum there. */
void float_add(void);
void float_sub(void);
void float_mul(void);
void float_div(void);
void double_add(void);
void double_sub(void);
void double_mul(void);
void double_div(void);
u32 float_rom[6];

static u32 float_function(u32 library, u32 ordinal)
{
    static const struct
    {
        unsigned short ordinal, of_sum, rom;
        void (*ours)(void);
    } f[] = {
        { 1455, 1455, 0, float_add },
        { 1614, 1455, 0, float_sub },
        { 1571, 1571, 1, float_mul },
        { 1513, 1513, 2, float_div },
        { 1454, 1454, 3, double_add },
        { 1613, 1454, 3, double_sub },
        { 1570, 1570, 4, double_mul },
        { 1512, 1512, 5, double_div },
    };
    int i;

    for (i = 0; i < 8; i++) {
        if (f[i].ordinal == ordinal) {
            float_rom[f[i].rom] = export(library, f[i].of_sum);
            return (u32)f[i].ours;
        }
    }
    return 0;
}

/* What the games' library for the light, LIGHTDRV.DLL, uses of DSCLIENT.DLL: close,
 * close the light, connect, open the light, switch it. The server behind it wants
 * NOSDRIVER, the way to ENOS, which is not there; Warhammer 40,000 then ended at once.
 * The light is PhantomOS's own, so all of them do nothing and say that it went well. */
#define DSCLIENT 0x101f6efbu
static u32 light_went_well(void) { return 0; }

static int is_light_function(u32 ordinal)
{
    return ordinal == 8 || ordinal == 9 || ordinal == 10 || ordinal == 29 || ordinal == 56;
}

static u32 imported(u32 library, u32 ordinal, int from_link)
{
    u32 uid = ((u32 *)library)[2], own = from_link && uid == 0x10003d3f ? link_function(ordinal) : 0;
    if (own) {
        return own;
    }
    own = from_link ? 0 : network_function(library, uid, ordinal);
    if (own) {
        return own;
    }
    own = uid == 0x100039e5 ? float_function(library, ordinal) : 0;
    if (own) {
        return own;
    }
    if (uid == 0x10003996) { /* sound: see sound.h. The second function also asks for the card */
        return (u32)stream_new_for_games;
    }
    if (uid == HAL && ordinal == 1) {
        hal_get = export(library, ordinal);
        return (u32)hal_get_for_games;
    }
    if (uid == DSCLIENT && is_light_function(ordinal)) {
        return (u32)light_went_well;
    }
    if (uid == 0x101f8a5b && ordinal == 1 && !number_is_known) {
        return (u32)no_answer;
    }
    return export(library, ordinal);
}

/* A file of the card as Symbian would search it: beside the program, then in the
 * folder for libraries. name is without a folder. */
static int find_on_card(char *path, const char *name)
{
    char *end;
    int fd, i;
    for (i = 0; i < 2; i++) {
        if (i) {
            snprintf(path, PATH_SIZE, "%s/system/libs/%s", card_folder, name);
        } else {
            strlcpy(path, program_path, PATH_SIZE);
            end = strrchr(path, '/');
            strlcpy(end + 1, name, (size_t)(path + PATH_SIZE - end - 1));
        }
        fd = open(path, O_RDONLY);
        if (fd >= 0) {
            return fd;
        }
    }
    return -1;
}

static u32 load_module(const char *path, int *error);

static int same_path(const char *a, const char *b)
{
    for (; *a && upper((u8)*a) == upper((u8)*b); a++, b++) {
    }
    return *a == *b;
}

/* A library by its name, with or without a number in it: where its header is */
static u32 find_module(const char *name, int *error)
{
    /* Not on the stack: a library may need one that needs another, and so on */
    static char path[PATH_SIZE];
    char file[80];
    const char *number = strchr(name, '['), *rest = number ? strchr(number, ']') : 0;
    u32 at = library_in_rom(number ? (u32)strtoul(number + 1, 0, 16) : 0);
    u16 wide[80];
    int i, fd, length;

    *error = 0;
    if (at) {
        return at;
    }
    strlcpy(file, name, sizeof file);
    if (rest && number - name < (int)sizeof file) { /* without the number */
        file[number - name] = 0;
        strlcat(file, rest + 1, sizeof file);
    }
    for (i = 0; file[i]; i++) {
        wide[i] = (u8)file[i];
    }
    length = i;
    /* One that is there already serves, wherever it came from */
    for (i = 0; number && i < (int)(sizeof modules / sizeof modules[0]); i++) {
        const char *own = strrchr(modules[i].path, '/');
        if (modules[i].path[0] == '/' && own && same_path(own + 1, file) && modules[i].header[2] == (u32)strtoul(number + 1, 0, 16)) {
            return (u32)modules[i].header;
        }
    }
    fd = find_on_card(path, file);
    if (fd >= 0) {
        if (same_path(file, "gamecomms.dll")) {
            link_replace(fd, path, sizeof path);
        }
        close(fd);
        return load_module(path, error);
    }
    at = rom_file(rom_path("system/libs"), wide, length);
    if (!at) {
        *error = E_NOT_FOUND;
    }
    return at;
}

static void relocate(const u8 *file, u32 at, u32 section, const u32 *h, u32 code, u32 data)
{
    const u32 *r = (const u32 *)(file + at);
    const u8 *p = (const u8 *)(r + 2), *end = p + r[0];

    while (p < end) {
        const u32 *block = (const u32 *)p;
        const u16 *e = (const u16 *)(p + 8);
        for (; (const u8 *)e < p + block[1]; e++) {
            u32 *word = (u32 *)(section + block[0] + (*e & 0xfff));
            u32 type = *e >> 12;
            if (type) { /* 1: it points into the code, 2: the data, 3: one of them */
                *word += type == 2 || (type == 3 && h[E32_DATA_BASE] && *word >= h[E32_DATA_BASE]) ? data - h[E32_DATA_BASE] : code - h[E32_CODE_BASE];
            }
        }
        if (block[1] < 8) {
            break;
        }
        p += block[1];
    }
}

/* Loads this file, or finds it if it is there already. Returns where its header is. */
/* The N-Gage Arena in six games, Pathway to Glory and Pocket Kingdom among them, has
 * a library that knows a list as element 0x405 and texts that call it 0x406, as later
 * games do: the English ones, and French ones, too. Without its list the page for the
 * access point stays empty. So such a library reads 0x405 for it. */
#define LIST_OLD    0x405u
#define LIST_NEW    0x406u
#define READ_NUMBER 103 /* TResourceReader::ReadInt32() in BAFL.DLL */

static u32 read_number;

static u32 read_number_for_lists(void *reader)
{
    u32 n = ((u32 (*)(void *))read_number)(reader);

    return n == LIST_NEW ? LIST_OLD : n;
}

static int has_old_lists(const char *path, const u32 *code, u32 size)
{
    u32 i, old = 0;

    if (!same_path(strrchr(path, '/') + 1, "ncuiutil.dll")) {
        return 0;
    }
    for (i = 0; i < size / 4; i++) {
        if (code[i] == LIST_NEW) {
            return 0;
        }
        old |= code[i] == LIST_OLD;
    }
    return (int)old;
}

static u32 load_module(const char *path, int *error)
{
    struct module *m;
    u32 h[E32_WORDS], size, code, data, i, k, n, *list, *slot;
    const u32 *p;
    const u8 *file;
    int fd, length, old_lists;

    *error = 0;
    for (m = modules; m < modules + 64 && m->path[0]; m++) {
        if (same_path(m->path, path)) {
            return (u32)m->header;
        }
    }
    fd = open(path, O_RDONLY);
    if (m == modules + 64 || fd < 0) {
        *error = fd < 0 ? E_NOT_FOUND : E_NO_MEMORY;
        return 0;
    }
    length = (int)lseek(fd, 0, SEEK_END);
    file = length < (int)sizeof h ? 0 : mmap(0, (u32)length, PROT_READ, MAP_PRIVATE, fd, 0);
    if (!file || file == MAP_FAILED) {
        close(fd);
        *error = E_NOT_SUPPORTED;
        return 0;
    }
    memcpy(h, file, sizeof h);
    if (h[E32_MARK] != MARK_EPOC || h[E32_CODE_AT] + h[E32_CODE] > (u32)length || h[E32_DATA_AT] + h[E32_DATA] > (u32)length) {
        munmap((void *)file, (u32)length);
        close(fd);
        say("%s is not a whole Symbian file\n", path);
        *error = E_NOT_SUPPORTED;
        return 0;
    }
    data = (h[E32_CODE] + 0xfff) & ~0xfffu;
    size = (data + h[E32_DATA] + h[E32_BSS] + 0xfff) & ~0xfffu;
    /* A program is where it was linked for, others anywhere */
    code = h[E32_UID1] == UID_PROGRAM ? h[E32_CODE_BASE] : 0;
    if (code) {
        if (h[E32_DATA_BASE] > code) {
            data = h[E32_DATA_BASE] - code;
            size = (data + h[E32_DATA] + h[E32_BSS] + 0xfff) & ~0xfffu;
        }
    }
    if (code) {
        map(code, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    } else {
        code = place(CODE, size, PROT_READ | PROT_WRITE | PROT_EXEC);
    }
    data += code;
    m->size = size;
    strlcpy(m->path, path, sizeof m->path); /* libraries may need each other */
    path = m->path;                         /* the caller's is used for them, too */
    memcpy(m->header, h, 12);
    memcpy((void *)code, file + h[E32_CODE_AT], h[E32_CODE]);
    if (h[E32_DATA_AT]) {
        memcpy((void *)data, file + h[E32_DATA_AT], h[E32_DATA]);
    }
    if (h[E32_RELOC_AT] && code != h[E32_CODE_BASE]) {
        relocate(file, h[E32_RELOC_AT], code, h, code, data);
    }
    if (h[E32_DATA_RELOC_AT] && code != h[E32_CODE_BASE]) {
        relocate(file, h[E32_DATA_RELOC_AT], data, h, code, data);
    }
    m->header[ROM_ENTRY] = code + h[E32_ENTRY];
    m->header[ROM_CODE] = code;
    m->header[ROM_HEAP_MIN] = h[E32_HEAP_MIN];
    m->header[ROM_HEAP_MAX] = h[E32_HEAP_MAX];
    m->header[ROM_STACK] = h[E32_STACK];
    m->header[ROM_EXPORTS] = h[E32_EXPORTS];
    list = (u32 *)(code + h[E32_EXPORT_AT] - h[E32_CODE_AT]);
    m->header[ROM_EXPORT_LIST] = (u32)list;
    for (i = 0; i < h[E32_EXPORTS]; i++) {
        list[i] += code;
    }
    if (h[E32_UID1 + 2] == VIBRA_LIBRARY) {
        has_vibration = 1;
    }
    old_lists = has_old_lists(path, (u32 *)code, h[E32_CODE]);
    slot = (u32 *)(code + h[E32_TEXT]);
    p = (const u32 *)(file + h[E32_IMPORT_AT] + 4);
    say("%s at %x\n", strrchr(path, '/') + 1, code);
    for (i = 0; i < h[E32_LIBRARIES] && !*error; i++) {
        const char *name = (const char *)file + h[E32_IMPORT_AT] + p[0];
        u32 library = find_module(name, error);
        n = p[1];
        p += 2;
        if (!library) {
            say("%s needs %s, which is not there\n", path, name);
            break;
        }
        for (k = 0; k < n; k++) {
            *slot++ = imported(library, p[k], !strncmp(path, LINK_FOLDER, sizeof LINK_FOLDER - 1));
            if (old_lists && p[k] == READ_NUMBER && !strncmp(name, "BAFL", 4)) {
                read_number = slot[-1];
                slot[-1] = (u32)read_number_for_lists;
            }
        }
        p += n;
    }
    flush(code, code + size);
    munmap((void *)file, (u32)length);
    /* Linux need not remember the file: a game's code is up to 2 MB, and now it is
     * in memory itself */
    my_syscall6(__NR_arm_fadvise64_64, fd, POSIX_FADV_DONTNEED, 0, 0, 0, 0);
    close(fd);
    if (*error) {
        m->path[0] = 1; /* its place stays used, but nobody finds it */
        return 0;
    }
    return (u32)m->header;
}

/* A library's start code gets ready what the library needs, and Civilization's does
 * so with something. EUSER calls it when it loads a library that was not there yet:
 * of that one and of those it needs, these first. They follow it in the table. The
 * ROM's libraries do without. */
static int is_new(u32 header)
{
    struct module *m = (struct module *)header;
    return m >= modules && m < modules + 64 && !m->started;
}

static int start_codes(u32 header, u32 *to, int most)
{
    struct module *m;
    int n = 0;

    for (m = modules + 63; m >= (struct module *)header; m--) {
        if (m->path[0] == '/' && !m->started && m->header[0] == UID_LIBRARY) {
            if (n < most) {
                to[n++] = m->header[ROM_ENTRY];
            }
            m->started = 1;
        }
    }
    return n;
}

/* The file's name of the library with this address in it, as Symbian would write
 * it. Of one in the ROM it only tells the drive. */
static int name_of_library(u32 address, u32 *to)
{
    static const u16 rom[] = { 'Z', ':' };
    struct module *m;
    u16 name[256];

    if (address >= ROM && address < ROM_END) {
        write16(to, rom, 2);
        return 0;
    }
    for (m = modules; m < modules + 64 && m->path[0]; m++) {
        if (address >= m->header[ROM_CODE] && address < m->header[ROM_CODE] + m->size) {
            write16(to, name, symbian_name(name, m->path));
            return 0;
        }
    }
    return E_NOT_FOUND;
}
