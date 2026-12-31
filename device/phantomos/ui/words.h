/* Writing with the number keys: one press for each letter, as with T9, longer words that
 * begin so, and words that the user has written after the last one before. The words of a
 * language come from a file that tools/words.py makes. This has no screen, keys or files,
 * so that tests/test_words.c can run it on a PC; write_text() in ui.c has those.
 *
 * Text has one byte a character, as the font (letters.h). The file, all numbers with
 * the lowest byte first:
 *   "NGW1", number of words, size, 1 for Russian, 2 for Ukrainian, 3 for Turkish, 4 for Romanian, 5 for Vietnamese; 16 bytes with the language's name; 32
 *   with the marks of key 1;
 *   for each word: where it is (24 bits), how frequent (8 bits, a logarithm);
 *   the words, each with a 0 at its end, in the order of their keys. */
#ifndef WORDS_H
#define WORDS_H

#include "letters.h"

#define WORDS_HEAD 64
#define WORD_MAX   25 /* with the 0 */
#define WORDS_HITS 16 /* Vietnamese has many words on the same keys */
#define OWN_WORDS  300

typedef struct Words
{
    const unsigned char *d;
    int n, size, letters /* 1 Russian, 2 Ukrainian, 3 Turkish, 4 Romanian, 5 Vietnamese */; /* n is 0: there are none */
} Words;

/* What the user has written. The oldest first; words by themselves have before[0] '-'. */
typedef struct OwnWords
{
    int n, changed;
    struct
    {
        char before[WORD_MAX], word[WORD_MAX]; /* before is empty for the start of a sentence */
    } w[OWN_WORDS];
} OwnWords;

typedef struct Hit
{
    char word[WORD_MAX];
    int score, whole; /* whole: it has not more letters than were typed */
} Hit;

static unsigned int words_get(const Words *w, int at)
{
    const unsigned char *p = w->d + at;

    return p[0] | (unsigned int)p[1] << 8 | (unsigned int)p[2] << 16 | (unsigned int)p[3] << 24;
}

/* 0 if it is not such a file. Only what is used of it is read, as that is from the memory card. */
static int words_open(Words *w, const void *d, int size)
{
    Words is = { (const unsigned char *)d, 0, size, 0 };
    unsigned int n;

    memset(w, 0, sizeof *w);
    if (size < WORDS_HEAD || memcmp(d, "NGW1", 4)) {
        return 0;
    }
    n = words_get(&is, 4);
    if (!n || n > 0xffff || words_get(&is, 8) != (unsigned int)size || WORDS_HEAD + 4 * (int)n >= size || is.d[size - 1] || is.d[31] || is.d[63]) {
        return 0;
    }
    is.n = (int)n;
    is.letters = words_get(&is, 12) & 7;
    *w = is;
    return 1;
}

static const char *words_word(const Words *w, int i)
{
    int at = (int)(words_get(w, WORDS_HEAD + 4 * i) & 0xffffff);

    return at < w->size ? (const char *)w->d + at : "";
}
static int words_weight(const Words *w, int i) { return w->d[WORDS_HEAD + 4 * i + 3]; }

/* Does the word begin with these keys? 0, or on which side of those that do it is. */
static int words_side(const char *word, const char *keys, int *whole)
{
    int k;

    for (; *keys; word++) {
        if (!*word) {
            return -1;
        }
        k = letter_key(*word);
        if (k && k != *keys) {
            return k - *keys;
        }
        keys += k != 0;
    }
    while (*word && !letter_key(*word)) {
        word++;
    }
    *whole = !*word;
    return 0;
}

static int words_same(const char *a, const char *b)
{
    while (*a && letter_small(*a) == letter_small(*b)) {
        a++;
        b++;
    }
    return !*a && !*b;
}

/* The first word whose keys are not before these */
static int words_from(const Words *w, const char *keys)
{
    int low = 0, high = w->n, whole;

    while (low < high) {
        int mid = (low + high) / 2;

        if (words_side(words_word(w, mid), keys, &whole) < 0) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low;
}

/* Puts a word among the best */
static int hit_add(Hit *hits, int n, const char *word, int score, int whole)
{
    int i;

    for (i = 0; i < n; i++) {
        if (words_same(hits[i].word, word)) {
            return n;
        }
    }
    for (i = n < WORDS_HITS ? n++ : n; i && hits[i - 1].score < score; i--) {
        if (i < WORDS_HITS) {
            hits[i] = hits[i - 1];
        }
    }
    if (i < WORDS_HITS) {
        int k;

        for (k = 0; word[k] && k < WORD_MAX - 1; k++) {
            hits[i].word[k] = word[k];
        }
        hits[i].word[k] = 0;
        hits[i].score = score;
        hits[i].whole = whole;
    }
    return n;
}

/* A word in two parts, as in French: "c'" and "est". The first ends with a '. */
static int words_parts(const Words *w, const char *keys, Hit *hits, int n)
{
    char first[8], word[2 * WORD_MAX];
    int length = (int)strlen(keys), k, i, j, a, b, whole;

    for (k = 1; k < length && k < (int)sizeof first; k++) {
        memcpy(first, keys, (size_t)k);
        first[k] = 0;
        for (i = words_from(w, first); i < w->n && !words_side(words_word(w, i), first, &whole) && whole; i++) {
            const char *p = words_word(w, i);

            a = (int)strlen(p);
            if (a < 2 || a >= WORD_MAX || p[a - 1] != '\'') {
                continue;
            }
            memcpy(word, p, (size_t)a);
            for (j = words_from(w, keys + k); j < w->n && !words_side(words_word(w, j), keys + k, &whole) && whole; j++) {
                p = words_word(w, j);
                b = (int)strlen(p);
                if (words_weight(w, j) < 100 || !strchr("aeiouyh", letter_base(*p)) || a + b >= WORD_MAX || p[b - 1] == '\'') {
                    continue;
                }
                memcpy(word + a, p, (size_t)b + 1);
                n = hit_add(hits, n, word, 960 + words_weight(w, j), 1);
            }
        }
    }
    return n;
}

/* Is a word one of these, with a capital or without? */
static int words_know(const Words *w, const char *word)
{
    char keys[WORD_MAX];
    int n = 0, i, whole;

    for (i = 0; word[i]; i++) {
        if (letter_key(word[i])) {
            keys[n++] = (char)letter_key(word[i]);
        }
    }
    keys[n] = 0;
    for (i = words_from(w, keys); n && i < w->n && !words_side(words_word(w, i), keys, &whole) && whole; i++) {
        if (words_same(words_word(w, i), word)) {
            return 1;
        }
    }
    return 0;
}

/* Adds the words of a language to the best; less is taken off how frequent they are. */
static int words_add(const Words *w, const char *keys, int less, Hit *hits, int n)
{
    char after[WORD_MAX];
    int i, end, whole;

    if (!w->n) {
        return n;
    }
    if (!w->letters) {
        n = words_parts(w, keys, hits, n);
    }
    strcpy(after, keys);
    after[strlen(keys) - 1]++;
    end = words_from(w, after);
    for (i = words_from(w, keys), whole = 1; i < end; i++) {
        int score = words_weight(w, i) - less;

        if (whole) { /* those come first; words after them are only read if they can be among the best */
            words_side(words_word(w, i), keys, &whole);
        }
        score += whole ? 1000 : 0;
        if (n < WORDS_HITS || score > hits[n - 1].score) {
            n = hit_add(hits, n, words_word(w, i), score, whole);
        }
    }
    return n;
}

/* The words for some keys, the best first: those with as many letters, then longer ones.
 * before: the word before, empty at the start of a sentence, or NULL. Those of two
 * languages: the one that does not have the word before comes after the other. Returns
 * how many. */
#define WORDS_OTHER 40
static int words_hits(const Words *w, const Words *second, const OwnWords *own, const char *keys, const char *before, Hit *hits)
{
    int i, n = 0, whole, less = 0;

    for (i = own->n - 1; i >= 0 && before; i--) { /* the newest first */
        if (own->w[i].before[0] != '-' && words_same(own->w[i].before, before) && !words_side(own->w[i].word, keys, &whole)) {
            n = hit_add(hits, n, own->w[i].word, 300 + (*keys && whole ? 1000 : 0), *keys && whole);
        }
    }
    if (!*keys) { /* only what has come next before */
        return n;
    }
    for (i = own->n - 1; i >= 0; i--) { /* those that the language's words do not have */
        if (own->w[i].before[0] == '-' && !words_side(own->w[i].word, keys, &whole)) {
            n = hit_add(hits, n, own->w[i].word, 200 + (whole ? 1000 : 0), whole);
        }
    }
    if (second->n && before && before[0]) {
        less = words_know(w, before) - words_know(second, before);
    }
    n = words_add(w, keys, less < 0 ? WORDS_OTHER : 0, hits, n);
    return words_add(second, keys, less > 0 ? WORDS_OTHER : 0, hits, n);
}

/* before as above, or "-" for the word alone. The last one is the newest. */
static void own_add(OwnWords *own, const char *before, const char *word)
{
    int i;

    if (strlen(before) >= WORD_MAX || strlen(word) >= WORD_MAX) {
        return;
    }
    for (i = 0; i < own->n && !(words_same(own->w[i].word, word) && !strcmp(own->w[i].before, before)); i++) {
    }
    if (i == own->n - 1 && i >= 0 && !strcmp(own->w[i].word, word)) {
        return;
    }
    if (i == OWN_WORDS) {
        i = 0; /* no room: the oldest goes */
    }
    if (i < own->n) {
        memmove(&own->w[i], &own->w[i + 1], (size_t)(own->n - 1 - i) * sizeof own->w[0]);
        own->n--;
    }
    strcpy(own->w[own->n].before, before);
    strcpy(own->w[own->n++].word, word);
    own->changed = 1;
}

/* --- the text while it is written --- */

typedef enum WriteMode
{
    WRITE_WORDS,
    WRITE_T9, /* only words with as many letters as were typed, and none before the first key */
    WRITE_SMALL,
    WRITE_CAPITAL, /* the first letter of a sentence is one in WRITE_SMALL, too */
    WRITE_DIGITS
} WriteMode;

typedef enum WriteKey /* and '0' to '9', '*', '#' */
{
    WRITE_OK = 1,
    WRITE_CLEAR,
    WRITE_LEFT,
    WRITE_RIGHT,
    WRITE_END /* nothing more comes: takes the word */
} WriteKey;

typedef struct Writer
{
    char *s; /* the text, with room for max characters and a 0 */
    int max, lines /* it may have more than one */, plain /* no capitals and spaces by themselves */;
    const Words *words, *second; /* of the second language, which may have none */
    OwnWords *own;
    WriteMode mode;
    char keys[WORD_MAX]; /* of the word that is being written */
    int spelling;        /* a word that is not known, until its end */
    int spelled;         /* where it begins */
    Hit hits[WORDS_HITS];
    int n, at, chosen; /* at n: none of them, to spell it. chosen: by the user, not only the first */
    int other;         /* a capital instead of a small letter, or the other way round */
    int last, turn;    /* the key that was pressed, for its next character */
    int space;         /* the last character is a space that nobody typed */
} Writer;

static int by_words(WriteMode mode) { return mode == WRITE_WORDS || mode == WRITE_T9; }

static int writer_length(const Writer *w) { return (int)strlen(w->s); }

static int is_end(char c) { return c == '.' || c == '!' || c == '?' || c == '\n'; }

/* Does a sentence begin here? */
static int writer_starts(const Writer *w)
{
    int i = writer_length(w);

    while (i && w->s[i - 1] == ' ') {
        i--;
    }
    return !i || is_end(w->s[i - 1]);
}

/* The word before the end: empty if a sentence begins there. 0 if there is none. */
static int writer_before(const Writer *w, int end, char *word)
{
    int i;

    while (end && w->s[end - 1] == ' ') {
        end--;
    }
    word[0] = 0;
    if (!end || is_end(w->s[end - 1])) {
        return 1;
    }
    for (i = end; i && (letter_base(w->s[i - 1]) || w->s[i - 1] == '\'' || letter_sign(w->s[i - 1])); i--) {
    }
    if (i == end || end - i >= WORD_MAX) {
        return 0;
    }
    memcpy(word, w->s + i, (size_t)(end - i));
    word[end - i] = 0;
    return 1;
}

/* For WRITE_T9: only the words with as many letters as keys. While there are none, what
 * longer ones begin with, so that the text can be read before its last key. */
static int hits_whole(Hit *hits, int n, int letters)
{
    int only = n && hits[0].whole, i, j, k, left, to = 0;

    for (i = 0; i < n; i++) {
        if (only && !hits[i].whole) {
            continue;
        }
        hits[to] = hits[i];
        for (k = 0, left = letters; hits[to].word[k] && (left || !letter_key(hits[to].word[k])); k++) {
            left -= letter_key(hits[to].word[k]) != 0;
        }
        hits[to].word[k] = 0;
        for (j = 0; j < to && !words_same(hits[j].word, hits[to].word); j++) {
        }
        to += j == to;
    }
    return to;
}

static void writer_look(Writer *w)
{
    char before[WORD_MAX];
    int i;

    w->at = w->chosen = w->n = 0;
    if (!w->keys[0]) {
        w->other = 0;
    }
    if (!by_words(w->mode) || w->spelling || (w->mode == WRITE_T9 && !w->keys[0])) {
        return;
    }
    i = writer_length(w);
    if (!w->keys[0] && i && w->s[i - 1] != ' ' && w->s[i - 1] != '\n') {
        return; /* a word cannot begin here */
    }
    w->n = words_hits(w->words, w->second, w->own, w->keys, writer_before(w, i, before) && w->mode == WRITE_WORDS ? before : NULL, w->hits);
    if (w->mode == WRITE_T9) {
        w->n = hits_whole(w->hits, w->n, (int)strlen(w->keys));
    }
    for (i = 0; i < w->n && writer_starts(w); i++) {
        w->hits[i].word[0] = letter_capital(w->hits[i].word[0]);
    }
}

static void writer_begin(Writer *w, char *s, int max, const Words *words, const Words *second, OwnWords *own, WriteMode mode)
{
    memset(w, 0, sizeof *w);
    w->s = s;
    w->max = max;
    w->words = words;
    w->second = second;
    w->own = own;
    w->mode = by_words(mode) && !words->n ? WRITE_SMALL : mode;
    w->last = -1;
    letter_dots = words->n && words->letters == 3;
    writer_look(w);
}

static int writer_put(Writer *w, char c)
{
    int n = writer_length(w);

    if (n >= w->max) {
        return 0;
    }
    w->s[n] = c;
    w->s[n + 1] = 0;
    w->space = 0;
    return 1;
}

/* The word that is written, or the suggestion; whole: with the letters that were not typed. */
static void writer_word(const Writer *w, char *to, int whole)
{
    const char *p = w->at < w->n ? w->hits[w->at].word : "";
    int left = (int)strlen(w->keys), i = 0;

    for (; *p && (whole || left || !letter_key(*p)); p++) {
        left -= letter_key(*p) != 0;
        to[i++] = *p;
    }
    to[i] = 0;
    if (w->other) {
        to[0] = letter_small(to[0]) == to[0] ? letter_capital(to[0]) : letter_small(to[0]);
    }
}

/* What is shown in the text: as many letters as keys, unless the user chose a longer word. */
static void writer_shown(const Writer *w, char *to)
{
    to[0] = 0;
    if (w->keys[0] && w->at < w->n) {
        writer_word(w, to, w->chosen);
    } else {
        strcpy(to, w->keys); /* no word: the digits */
    }
}

/* The word is not known: its letters one by one, then. */
static void writer_spell(Writer *w)
{
    w->keys[0] = 0;
    w->spelling = 1;
    w->spelled = writer_length(w);
    writer_look(w);
}

/* Remembers the word from at on, and what was before it. known: it is in the language's words. */
static void writer_learn(Writer *w, int at, int known)
{
    char word[WORD_MAX], before[WORD_MAX];
    int n = writer_length(w), i, letters = 0, starts, had;

    while (n > at && w->s[n - 1] == ' ') {
        n--;
    }
    for (i = at; i < n; i++) {
        if (!letter_base(w->s[i]) && w->s[i] != '\'' && !letter_sign(w->s[i])) {
            return;
        }
        letters += letter_base(w->s[i]) != 0;
    }
    if (!letters || n - at >= WORD_MAX) {
        return;
    }
    memcpy(word, w->s + at, (size_t)(n - at));
    word[n - at] = 0;
    had = writer_before(w, at, before);
    starts = had && !before[0];
    if (starts && !known && letter_small(word[1]) == word[1]) { /* the capital is the sentence's */
        word[0] = letter_small(word[0]);
    }
    if (!known && letters > 1) {
        own_add(w->own, "-", word);
    }
    if (had) {
        own_add(w->own, before, word);
    }
}

/* The end of a word that was spelled: it is known from now on. */
static void writer_spelled(Writer *w)
{
    if (w->spelling) {
        w->spelling = 0;
        writer_learn(w, w->spelled, 0);
    }
}

/* Takes the word that is written, or the suggestion. 0 if there is none that is known, or
 * no room. */
static int writer_take(Writer *w, int whole)
{
    char word[WORD_MAX];
    int n = writer_length(w), mine;

    writer_word(w, word, whole || w->chosen);
    if (w->at >= w->n || n + (int)strlen(word) > w->max) {
        return 0;
    }
    strcpy(w->s + n, word);
    mine = w->other && !writer_starts(w); /* its capital is worth knowing */
    writer_learn(w, n, !mine && (whole || w->chosen || w->hits[w->at].whole));
    w->space = 0;
    w->keys[0] = 0;
    return 1;
}

/* The characters of a key in a language: letters, the digit, letters with accents */
static const char *words_characters(const Words *w, int digit, int plain_ones)
{
    static const char *const plain[8] = { "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9" };
    static const char *const latin[8] = { "abc2\xe4\xe0\xe2\xe1\xe3\xe5\xe6\xe7", "def3\xe9\xe8\xea\xeb", "ghi4\xee\xef\xed\xec", "jkl5",
                                          "mno6\xf6\xf4\xf3\xf2\xf5\xf8\xf1", "pqrs7\xdf", "tuv8\xfc\xf9\xfb\xfa", "wxyz9\xff" };
    static const char *const turkish[8] = { "abc\xe7"
                                            "2\xe2",
                                            "def3", "gh\x1ei\x1c"
                                                    "4\xee",
                                            "jkl5", "mno\xf6"
                                                    "6",
                                            "pqrs\x1d"
                                            "7",
                                            "tu\xfc"
                                            "v8\xfb",
                                            "wxyz9" };
    static const char *const romanian[8] = { "abc\xc"
                                             "\xe2"
                                             "2",
                                             "def3", "ghi\xee"
                                                     "4",
                                             "jkl5", "mno6", "pqrs\xf"
                                                             "7",
                                             "tuv\x7f"
                                             "8",
                                             "wxyz9" };
    static const char *const vietnamese[8] = { "abc\14\3422", "defd\t\3523", "ghi4", "jkl5", "mno\364\366\t6", "pqrs7", "tuv\374\t8", "wxyz9" };
    static const char *const russian[8] = { "\xa0\xa1\xa2\xa3"
                                            "2abc",
                                            "\xa4\xa5\xf7\xa6\xa7"
                                            "3def",
                                            "\xa8\xa9\xaa\xab"
                                            "4ghi",
                                            "\xac\xad\xae\xaf"
                                            "5jkl",
                                            "\xb0\xb1\xb2\xb3"
                                            "6mno",
                                            "\xb4\xb5\xb6\xb7"
                                            "7pqrs",
                                            "\xb8\xb9\xba\xbb"
                                            "8tuv",
                                            "\xbc\xbd\xbe\xbf"
                                            "9wxyz" };
    static const char *const ukrainian[8] = { "\xa0\xa1\xa2\xa3\10"
                                              "2abc",
                                              "\xa4\xa5\5\xa6\xa7"
                                              "3def",
                                              "\xa8\6\7\xa9\xaa\xab"
                                              "4ghi",
                                              "\xac\xad\xae\xaf"
                                              "5jkl",
                                              "\xb0\xb1\xb2\xb3"
                                              "6mno",
                                              "\xb4\xb5\xb6\xb7"
                                              "7pqrs",
                                              "\xb8\xb9"
                                              "8tuv",
                                              "\xbc\xbe\xbf"
                                              "9wxyz" };

    if (digit < 2) {
        return !digit ? " 0\n" : plain_ones || !w->n ? ".,?!1'@-:/()&%+=*#$_[]"
                                                     : (const char *)w->d + 32;
    }
    return (plain_ones ? plain : w->letters == 5 ? vietnamese
                             : w->letters == 4   ? romanian
                             : w->letters == 3   ? turkish
                             : w->letters == 2   ? ukrainian
                             : w->letters        ? russian
                                                 : latin)[digit - 2];
}

/* Is a character, with its sign if it has one, in a text? */
static int letter_in(const char *s, const char *letter)
{
    for (; *s; s++) {
        if (*s == *letter && (letter_sign(s[1]) ? s[1] : 0) == (letter_sign(letter[1]) ? letter[1] : 0)) {
            return 1;
        }
    }
    return 0;
}

/* The same with those that the second language has besides, in to. */
static void writer_characters(const Writer *w, int digit, char *to, int max)
{
    const char *more = words_characters(w->second->n ? w->second : w->words, digit, w->plain);
    int n;

    strcpy(to, words_characters(w->words, digit, w->plain));
    for (n = (int)strlen(to); digit > 1 && *more && n < max - 2; more += 1 + letter_sign(more[1])) {
        if (!letter_in(to, more)) {
            to[n++] = *more;
            if (letter_sign(more[1])) {
                to[n++] = more[1];
            }
            to[n] = 0;
        }
    }
}

/* Takes the last character away */
static void writer_drop(Writer *w)
{
    int n = writer_length(w);

    n -= n > 1 && letter_sign(w->s[n - 1]);
    if (n) {
        w->s[n - 1] = 0;
    }
}

/* Another tone for the vowel at the end, for Vietnamese. 0 if there is none. */
static int writer_tone(Writer *w)
{
    int n = writer_length(w), next;

    if (w->plain || !((w->words->n && w->words->letters == 5) || (w->second->n && w->second->letters == 5))) {
        return 0;
    }
    n -= 1 + (n > 1 && letter_sign(w->s[n - 1]));
    next = n >= 0 ? letter_tone(w->s + n) : 0;
    if (next && n + 1 + (next >> 8 != 0) <= w->max) {
        letter_put(w->s + n, next);
    }
    return next;
}

/* A key for one character: again and soon, it is the next one of its characters. */
static void writer_tap(Writer *w, int key)
{
    char all[40], c;
    int n = writer_length(w), next;

    writer_characters(w, key - '0', all, sizeof all);
    if (key == w->last && n) {
        next = w->turn + 1 + letter_sign(all[w->turn + 1]);
        w->turn = all[next] && (all[next] != '\n' || w->lines) ? next : 0;
        writer_drop(w);
    } else {
        w->turn = 0;
    }
    c = w->mode == WRITE_DIGITS ? (char)key : all[w->turn];
    if (w->mode == WRITE_CAPITAL || (w->mode != WRITE_DIGITS && !w->plain && writer_starts(w))) {
        c = letter_capital(c);
    }
    if (writer_put(w, c) && w->mode != WRITE_DIGITS && letter_sign(all[w->turn + 1]) && !writer_put(w, all[w->turn + 1])) {
        writer_drop(w); /* room for only half of it */
    }
    w->last = w->mode == WRITE_DIGITS ? -1 : key;
}

/* The text is another one now, or its end is in another place. */
static void writer_moved(Writer *w)
{
    w->last = -1;
    w->space = 0;
    writer_look(w);
}

/* Some time has passed: the same key begins another character. */
static void writer_rest(Writer *w) { w->last = -1; }

static void writer_key(Writer *w, int key)
{
    int n = (int)strlen(w->keys), again = key == w->last;

    if (key != w->last) {
        w->last = -1;
    }
    if (key == '#') {
        if (by_words(w->mode) && !w->spelling && n && w->at < w->n) { /* a noun in German, a name */
            w->other = !w->other;
            return;
        }
        if (by_words(w->mode) && !w->spelling && n) {
            writer_spell(w);
            return;
        }
        writer_spelled(w);
        w->mode = w->mode == WRITE_DIGITS && !w->plain && w->words->n ? WRITE_WORDS : w->mode == WRITE_DIGITS ? WRITE_SMALL
                                                                                                              : (WriteMode)(w->mode + 1);
    } else if (key == WRITE_CLEAR) {
        if (n) {
            w->keys[n - 1] = 0;
        } else if (writer_length(w)) {
            writer_drop(w);
            w->space = 0;
            if (w->spelling && writer_length(w) <= w->spelled) {
                w->spelling = 0;
            }
        }
    } else if (key == WRITE_END) {
        if (n && w->at >= w->n) { /* not known: it is not the end */
            writer_spell(w);
            return;
        }
        if (n && !writer_take(w, 0)) {
            w->keys[0] = 0;
        }
        writer_spelled(w);
        if (w->space) {
            w->s[writer_length(w) - 1] = 0;
            w->space = 0;
        }
    } else if (key == WRITE_LEFT || key == WRITE_RIGHT || (key == '*' && w->n)) {
        if (w->n) { /* after the last one: to spell it, if it was begun */
            int all = w->n + (n > 0);

            w->at = (w->at + (key == WRITE_LEFT ? all - 1 : 1)) % all;
            w->chosen = 1;
        }
        return;
    } else if (key == '*') {
        if (!n && !writer_tone(w)) {
            writer_put(w, '+');
        }
    } else if (key == WRITE_OK) {
        if (w->spelling) {
            writer_spelled(w);
            w->space = writer_put(w, ' ');
        } else if (n && w->at >= w->n) {
            writer_spell(w);
            return;
        } else if (writer_take(w, 1) && w->s[writer_length(w) - 1] != '\'') {
            w->space = writer_put(w, ' ');
        }
    } else if (!by_words(w->mode) || (w->spelling && key > '1')) {
        writer_tap(w, key);
    } else if (key > '1') { /* a letter of a word */
        int end = writer_length(w);

        if (!n && end && (is_end(w->s[end - 1]) || w->s[end - 1] == ',') && w->s[end - 1] != '\n') {
            writer_put(w, ' ');
        }
        if (n < WORD_MAX - 1 && writer_length(w) + n < w->max) {
            w->keys[n] = (char)key;
            w->keys[n + 1] = 0;
        }
    } else { /* the end of a word: a space, or a mark */
        if (n && w->at >= w->n) {
            writer_spell(w);
            return;
        }
        if (n && !writer_take(w, 0)) {
            return;
        }
        writer_spelled(w);
        if (w->space && !again) { /* the mark or the space that is typed is instead of it */
            w->s[writer_length(w) - 1] = 0;
            w->space = 0;
        }
        writer_tap(w, key);
    }
    writer_look(w);
}

#endif
