/* What writing needs besides words.h: a language's words, nglinux/words/LANGUAGE.ngw on
 * the memory card, which are only read while something is written, and the user's own in
 * LANGUAGE.txt there: a word and the one before it on each line, "-" if that does not
 * matter. With a second language, both have their words, and the user's go to the first. All its memory is given back when the writing ends. */
#ifndef KEYBOARD_H
#define KEYBOARD_H

#include "settings.h"
#include "words.h"

#define KB_WORDS     STORE "words/"
#define KB_LANGUAGES 16

typedef struct Keyboard
{
    Words words, second;
    OwnWords own;
    Writer w;
    char path[sizeof KB_WORDS + 16];
    Store file;
    char *tail; /* what is after the cursor; the text that is written ends at it */
} Keyboard;

static const char *kb_path(char *to, int size, const char *language, const char *ending)
{
    snprintf(to, size, "%s%s%s", KB_WORDS, language, ending);
    return to;
}

static void kb_own_load(Keyboard *k)
{
    Store *s = &k->file;
    char line[8 * WORD_MAX];

    if (store_read(s, k->path)) {
        return;
    }
    while (store_line(s, line, sizeof line)) {
        char *p = line, *before = store_field(&p), *word = store_field(&p);

        text_from_utf8(before);
        text_from_utf8(word);
        if (*word) {
            own_add(&k->own, before, word);
        }
    }
    k->own.changed = 0;
}

static void kb_own_save(Keyboard *k)
{
    Store *s = &k->file;
    char utf[3 * WORD_MAX + 1];
    int i;

    if (store_begin(s)) {
        return; /* no card: it was only for the suggestions */
    }
    for (i = 0; i < k->own.n; i++) {
        text_to_utf8(utf, k->own.w[i].before);
        store_text(s, utf);
        store_char(s, '\t');
        text_to_utf8(utf, k->own.w[i].word);
        store_text(s, utf);
        store_text(s, "\r\n");
    }
    store_end(s, k->path, NULL);
}

/* The words of a language; w->n stays 0 without its file. */
static void kb_words(Keyboard *k, Words *w, const char *language)
{
    int fd = language[0] && store_mounted ? open(kb_path(k->path, sizeof k->path, language, ".ngw"), O_RDONLY) : -1;

    if (fd >= 0) {
        int size = (int)lseek(fd, 0, SEEK_END);
        void *p = size > 0 ? mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;

        if (p != MAP_FAILED && !words_open(w, p, size)) {
            munmap(p, size);
        }
        close(fd);
    }
}

/* plain: a name for a server or a password, nothing of which is to be remembered. NULL
 * if there is no memory. */
static Keyboard *kb_open(char *text, int max, int plain, int words)
{
    Keyboard *k = (Keyboard *)malloc(sizeof *k + (size_t)max + 1);

    if (!k) {
        return NULL;
    }
    memset(k, 0, sizeof *k);
    k->tail = (char *)(k + 1);
    k->tail[0] = 0;
    if (!plain) {
        kb_words(k, &k->words, set.words);
    }
    if (k->words.n) {
        if (strcmp(set.words, set.words2)) {
            kb_words(k, &k->second, set.words2);
        }
        kb_path(k->path, sizeof k->path, set.words, ".txt");
        kb_own_load(k);
    }
    writer_begin(&k->w, text, max, &k->words, &k->second, &k->own, !words ? WRITE_SMALL : set.t9 ? WRITE_T9
                                                                                                 : WRITE_WORDS);
    k->w.plain = plain;
    return k;
}

/* The cursor to another place in the text */
static void kb_cursor(Keyboard *k, int at)
{
    char *s = k->w.s;
    int n = (int)strlen(s), all = n + (int)strlen(k->tail);

    at = at < 0 ? 0 : at > all ? all
                               : at;
    if (letter_sign(at < n ? s[at] : k->tail[at - n])) { /* not between a letter and its sign */
        at += at > n ? 1 : -1;
    }
    if (at < n) {
        memmove(k->tail + n - at, k->tail, strlen(k->tail) + 1);
        memcpy(k->tail, s + at, n - at);
        s[at] = 0;
    } else {
        memcpy(s + n, k->tail, at - n);
        s[at] = 0;
        memmove(k->tail, k->tail + at - n, strlen(k->tail + at - n) + 1);
    }
    writer_moved(&k->w);
}

static void kb_close(Keyboard *k)
{
    if (by_words(k->w.mode) && set.t9 != (k->w.mode == WRITE_T9)) { /* the next text begins so, too */
        set.t9 = !set.t9;
        set_save();
    }
    letter_dots = 0;
    if (k->own.changed) {
        kb_own_save(k);
    }
    if (k->words.n) {
        munmap((void *)k->words.d, k->words.size);
    }
    if (k->second.n) {
        munmap((void *)k->second.d, k->second.size);
    }
    free(k);
}

typedef struct Language
{
    char file[8], name[16];
} Language;

/* Those on the card, by name. Returns how many. */
static int kb_languages(Language *to)
{
    DIR *d = opendir(KB_WORDS);
    struct dirent e, *p;
    int n = 0, i;

    while (d && n < KB_LANGUAGES && !readdir_r(d, &e, &p) && p) {
        int length = (int)strlen(e.d_name) - 4, fd;
        unsigned char head[WORDS_HEAD];
        Language l;

        if (length < 1 || length >= (int)sizeof l.file || strcmp(e.d_name + length, ".ngw")) {
            continue;
        }
        memcpy(l.file, e.d_name, length);
        l.file[length] = 0;
        fd = open(kb_path((char *)head, sizeof head, l.file, ".ngw"), O_RDONLY);
        if (fd < 0) {
            continue;
        }
        i = (int)read(fd, head, sizeof head);
        close(fd);
        if (i != (int)sizeof head || memcmp(head, "NGW1", 4) || !head[16] || head[31]) {
            continue;
        }
        memcpy(l.name, head + 16, sizeof l.name);
        for (i = n++; i && strcmp(to[i - 1].name, l.name) > 0; i--) {
            to[i] = to[i - 1];
        }
        to[i] = l;
    }
    if (d) {
        closedir(d);
    }
    return n;
}

#endif
