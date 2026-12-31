/* Writing with the number keys in the Linux user interface (device/phantomos/ui/words.h), and
 * the alphabet of its text messages (gsm7.h) and contacts in files (vcard.h). The words here are made up for this. */
#include "test.h"

#include "../device/phantomos/ui/gsm7.h"
#include "../device/phantomos/ui/vcard.h"
#include "../device/phantomos/ui/words.h"

#include <stdio.h>
#include <string.h>

#define CHECK(x) CHECK_EQ(#x, !(x), 0)

/* In the order of their keys, the most frequent first */
static const struct
{
    const char *word;
    int weight;
} list[] = {
    { "c'", 200 }, { "a", 150 }, { "act", 90 }, { "cat", 80 }, { "Bau", 70 }, { "bat", 60 }, { "est", 180 }, { "good", 200 }, { "home", 190 }, { "gone", 100 }, { "hood", 20 }, { "goodness", 50 }, { "homework", 40 }, { "\xfc\x62\x65r", 99 }, { "don't", 170 }
};
#define WORDS_N ((int)(sizeof list / sizeof list[0]))

static void put(unsigned char *p, unsigned int v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static void keys_of(const char *word, char *keys)
{
    for (; *word; word++) {
        if (letter_key(*word)) {
            *keys++ = (char)letter_key(*word);
        }
    }
    *keys = 0;
}

/* Returns its size */
static int make(unsigned char *d)
{
    int order[WORDS_N], i, j, at = WORDS_HEAD + 4 * WORDS_N;

    memset(d, 0, WORDS_HEAD);
    memcpy(d, "NGW1", 4);
    strcpy((char *)d + 16, "Test");
    strcpy((char *)d + 32, ".,?!'");
    for (i = 0; i < WORDS_N; i++) {
        char a[WORD_MAX], b[WORD_MAX];

        keys_of(list[i].word, a);
        for (j = i; j; j--) {
            int c;

            keys_of(list[order[j - 1]].word, b);
            c = strcmp(b, a);
            if (c < 0 || (!c && list[order[j - 1]].weight >= list[i].weight)) {
                break;
            }
            order[j] = order[j - 1];
        }
        order[j] = i;
    }
    for (i = 0; i < WORDS_N; i++) {
        const char *s = list[order[i]].word;

        put(d + WORDS_HEAD + 4 * i, (unsigned int)at | (unsigned int)list[order[i]].weight << 24);
        strcpy((char *)d + at, s);
        at += (int)strlen(s) + 1;
    }
    put(d + 4, WORDS_N);
    put(d + 8, (unsigned int)at);
    return at;
}

static unsigned char file[1024];
static Words words, second /* none, but for one test */;
static OwnWords own;
static char text[200];
static Writer w;

/* < > the arrows, = OK, c Clear, $ the end, the rest as on the keys, a space a pause */
static const char *type(const char *keys)
{
    for (; *keys; keys++) {
        if (*keys == ' ') {
            writer_rest(&w);
        } else {
            writer_key(&w, *keys == '<' ? WRITE_LEFT : *keys == '>' ? WRITE_RIGHT
                                                   : *keys == '='   ? WRITE_OK
                                                   : *keys == 'c'   ? WRITE_CLEAR
                                                   : *keys == '$'   ? WRITE_END
                                                                    : *keys);
        }
    }
    return text;
}

static void start(int max, WriteMode mode)
{
    text[0] = 0;
    writer_begin(&w, text, max, &words, &second, &own, mode);
}

static void test_word_file(void)
{
    unsigned char bad[sizeof file];
    int size = make(file), i;
    Words x;

    CHECK(words_open(&words, file, size));
    CHECK(words.n == WORDS_N && !words.letters);
    for (i = 0; i < WORDS_N; i++) { /* each is there for all of its keys */
        char keys[WORD_MAX];
        Hit hits[WORDS_HITS];
        int n, k, found = 0;

        keys_of(list[i].word, keys);
        n = words_hits(&words, &second, &own, keys, NULL, hits);
        for (k = 0; k < n; k++) {
            found |= hits[k].whole && !strcmp(hits[k].word, list[i].word);
        }
        CHECK(found);
    }
    for (i = 0; i < size; i += 7) { /* cut */
        CHECK(!words_open(&x, file, i) && !x.n);
    }
    for (i = 0; i < size; i++) { /* damaged: nothing outside of it is read */
        Hit hits[WORDS_HITS];

        memcpy(bad, file, sizeof bad);
        bad[i] ^= 0xFF;
        if (words_open(&x, bad, size)) {
            words_hits(&x, &second, &own, "4663", "", hits);
            words_hits(&x, &second, &own, "2378", NULL, hits);
        }
    }
}

/* A language of three words besides: "god" has the keys of "hoe", "zu" those of nothing here */
static void test_two_languages(void)
{
    static const char *const more[] = { "hoe", "good", "\xfc\x62\x65rall" };
    static unsigned char d[WORDS_HEAD + 64];
    char keys[WORD_MAX];
    Hit hits[WORDS_HITS];
    int order[3] = { 0, 1, 2 }, i, at = WORDS_HEAD + 12, n;

    memcpy(d, "NGW1", 4);
    strcpy((char *)d + 16, "Second");
    for (i = 0; i < 3; i++) { /* 463, 4663, 82372 55: in this order */
        put(d + WORDS_HEAD + 4 * i, (unsigned int)at | 195u << 24);
        strcpy((char *)d + at, more[order[i]]);
        at += (int)strlen(more[order[i]]) + 1;
    }
    put(d + 4, 3);
    put(d + 8, (unsigned int)at);
    CHECK(words_open(&second, d, at));
    CHECK(words_know(&words, "Home") && !words_know(&second, "home") && words_know(&second, "hoe") && !words_know(&second, "ho"));
    n = words_hits(&words, &second, &own, "4663", NULL, hits);
    CHECK(n >= 4 && !strcmp(hits[0].word, "good") && !strcmp(hits[1].word, "home")); /* what both have is there once */
    n = words_hits(&words, &second, &own, "463", NULL, hits);
    CHECK(n && !strcmp(hits[0].word, "hoe") && hits[0].whole);
    keys_of(more[2], keys);
    n = words_hits(&words, &second, &own, "8237", "cat", hits); /* after a word of the first language */
    CHECK(n == 2 && hits[0].score == 1099 && hits[1].score == 195 - WORDS_OTHER);
    n = words_hits(&words, &second, &own, "8237", "hoe", hits);
    CHECK(n == 2 && hits[0].score == 1099 - WORDS_OTHER && hits[1].score == 195);
    memset(&second, 0, sizeof second);
}

static void test_romanian(void)
{
    static const char *const utf = "\xC4\x82\xC4\x83\xC8\x98\xC8\x99\xC8\x9A\xC8\x9B"; /* the three, large and small */
    char s[20], back[40];
    int i;

    strcpy(s, utf);
    text_from_utf8(s);
    CHECK(strlen(s) == 6);
    text_to_utf8(back, s);
    CHECK(!strcmp(back, utf));
    for (i = 0; i < 6; i += 2) {
        CHECK(letter_small(s[i]) == s[i + 1] && letter_capital(s[i + 1]) == s[i] && letter_small(s[i + 1]) == s[i + 1]);
        CHECK(letter_key(s[i]) == "278"[i / 2] && letter_key(s[i + 1]) == "278"[i / 2]);
    }
    strcpy(back, "\xC5\xA3\xC5\xA2"); /* t with a cedilla */
    text_from_utf8(back);
    CHECK(back[0] == s[5] && back[1] == s[4]);
    for (i = 1; i < 256; i++) { /* each character is there and back again */
        unsigned int u = letter_unicode((char)i);

        CHECK(i == 9 || i == 13 || (u < ' ' && u != 10) || letter_from(u) == i || (i > 0x7F && letter_from(u) == 0));
    }
}

/* What was written, in UTF-8 */
static const char *utf8(const char *s)
{
    static char to[600];

    text_to_utf8(to, s);
    return to;
}

#define TIENG "ti\xE1\xBA\xBFng" /* Vietnamese, the language */

static void test_vietnamese(void)
{
    static unsigned char d[WORDS_HEAD + 4 + 7] = "NGW1";
    static const unsigned short last[] = { 0x111, 0x1A1, 0x1B0, 0x129, 0x169 };
    char s[200], back[600], *p;
    const char *q;
    int i, k, seen = 0;
    GsmText t;

    for (i = 0; i < 2 * LETTER_SIGNS; i++) { /* each letter is there and back again, and different */
        unsigned int u = i < 90 ? 0x1EA0u + (unsigned int)i : last[(i - 90) / 2] - (i & 1 ? 0u : 1u);
        int code = letter_from(u);
        char one[3], other[3];

        CHECK(code >> 8 && letter_put(one, code) == 2 && letter_sign(one[1]) && !letter_sign(one[0]));
        q = one;
        CHECK(letter_next(&q) == u && q == one + 2 && letter_count(one) == 1);
        CHECK(letter_base(one[0]) > 1 && letter_key(one[0]) && !letter_key(one[1]));
        letter_put(other, letter_from(i & 1 ? u - 1 : u + 1)); /* its capital or small one */
        CHECK(letter_small(one[0]) == letter_small(other[0]) && one[1] == other[1]);
        for (k = 0; k < i && k < 90; k++) {
            CHECK(letter_from(0x1EA0u + (unsigned int)k) != code);
        }
        text_to_utf8(back, one);
        text_from_utf8(back);
        CHECK(!strcmp(back, one));
    }

    strcpy(s, "a"); /* the tones, and back to none */
    for (i = 0; i < 6; i++) {
        letter_put(s, letter_tone(s));
        seen |= 1 << i;
    }
    CHECK(seen == 63 && !strcmp(s, "a") && !letter_tone("b") && !letter_tone(""));

    strcpy(s, TIENG);
    text_from_utf8(s);
    CHECK(strlen(s) == 6);
    put(d + 4, 1);
    put(d + 8, sizeof d);
    put(d + 12, 5);
    put(d + WORDS_HEAD, 100u << 24 | (WORDS_HEAD + 4));
    memcpy(d + WORDS_HEAD + 4, s, 7);
    CHECK(words_open(&words, d, sizeof d) && words.letters == 5);
    memset(&own, 0, sizeof own);
    start(60, WRITE_WORDS);
    CHECK(!strcmp(utf8(type("84364=")), "Ti\xE1\xBA\xBFng "));
    type("84"); /* a word that is not known: with the key for its tone */
    CHECK(w.n == 1);
    type(">");
    type("=");
    CHECK(w.spelling);
    type("888 444 33333*****8=");
    CHECK(!strcmp(utf8(text), "Ti\xE1\xBA\xBFng vi\xE1\xBB\x87t "));
    CHECK(own.n && letter_count(own.w[own.n - 1].word) == 4);
    CHECK(!strcmp(utf8(type("8438=")), "Ti\xE1\xBA\xBFng vi\xE1\xBB\x87t vi\xE1\xBB\x87t "));

    start(60, WRITE_SMALL);
    CHECK(!strcmp(utf8(type("3333")), "\xC4\x90") && strlen(text) == 2); /* D with its stroke */
    CHECK(!strcmp(utf8(type("3")), "\xC3\x8A") && !strcmp(utf8(type("33")), "D"));
    CHECK(!strcmp(utf8(type(" 66666*")), "D\xE1\xBB\x9B") && !strcmp(type("c"), "D"));
    CHECK(!strcmp(type("*"), "D+"));
    start(2, WRITE_SMALL); /* no half a letter */
    type("2 3333");
    CHECK(strlen(text) < 3 && !letter_sign(text[1]));

    strcpy(s, TIENG); /* a message: two bytes each, or without the tones if it is long */
    text_from_utf8(s);
    gsm_text(&t, s);
    CHECK(t.wide && t.n == 5 && t.room == 155);
    for (p = s + strlen(s); p < s + 100; p++) {
        *p = 'x';
    }
    *p = 0;
    gsm_text(&t, s);
    CHECK(!t.wide && t.n == 99 && !memcmp(t.code, "tiengx", 6));
}

static int cards(const char *vcf, VCard *all, int max)
{
    VCard v;
    int n = 0;

    memset(&v, 0, sizeof v);
    for (; *vcf; vcf++) {
        if (vc_char(&v, (unsigned char)*vcf) && n < max) {
            all[n++] = v;
        }
    }
    if (vc_char(&v, -1) && n < max) {
        all[n++] = v;
    }
    return n;
}

static void test_vcard(void)
{
    static VCard v[4];
    static char big[4000];
    char t[VC_TEXT], name[VC_NAME];
    int i;

    /* 2.1 with a soft line end, as old phones write it; no line end after the last */
    CHECK(cards("BEGIN:VCARD\r\nVERSION:2.1\r\nN;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:M=C3=BC=\r\nller;J=C3=B6rg\r\n"
                "TEL;CELL;PREF:+49 30/123-456\r\nTEL;WORK;VOICE:0301\r\nTEL;WORK;FAX:0302\r\nEMAIL:a@b.c\r\nEND:VCARD",
                v, 4) == 1);
    CHECK(!strcmp(v[0].name, "J\xF6rg M\xFCller") && v[0].n == 3 && !strcmp(v[0].tel[0].number, "+4930123456"));
    vc_name_of(&v[0], 0, name);
    CHECK(!strcmp(name, "J\xF6rg M\xFCller"));
    vc_name_of(&v[0], 2, name);
    CHECK(!strcmp(name, "J\xF6rg M\xFCller fax"));
    /* 3.0: folded, a group, protected characters, FN before and after N; 4.0: a tel: address */
    CHECK(cards("begin:vcard\nFN:Doe\\, Ja\n ne\nN:Doe;Jane;;;\nitem1.TEL;type=HOME:(030) 99\nEND:VCARD\n\n"
                "BEGIN:VCARD\nN:Roe;Rick;;;\nFN:Rick R.\nTEL;TYPE=\"cell,voice\";VALUE=uri:tel:+1-555;ext=5\nEND:VCARD\n",
                v, 4) == 2);
    CHECK(!strcmp(v[0].name, "Doe, Jane") && v[0].n == 1 && !strcmp(v[0].tel[0].number, "03099") && !strcmp(v[0].tel[0].kind, "home"));
    CHECK(!strcmp(v[1].name, "Rick R.") && !strcmp(v[1].tel[0].number, "+1555"));
    /* a picture, which is longer than a line can be here, and a name that is too long */
    strcpy(big, "BEGIN:VCARD\nPHOTO;ENCODING=b:");
    memset(big + strlen(big), 'A', 3000);
    strcat(big, "==\nFN:A name that has more characters than fit\nTEL:1p2\nTEL:x\nEND:VCARD\nEND:VCARD\n");
    CHECK(cards(big, v, 4) == 1 && strlen(v[0].name) == VC_NAME - 1 && v[0].n == 1 && !strcmp(v[0].tel[0].number, "1"));
    vc_name_of(&v[0], 0, name);
    CHECK(strlen(name) == VC_NAME - 1);
    /* what is written can be read, whatever is in the name */
    for (i = 0; i < 3; i++) {
        static const char *const names[] = { "Mum", "a;b\\=\xFC \x81\x0F", "\x80\x81\x82\x83\x84\x85\x86\x87\x88\x89\x8a\x8b\x8c\x8d\x8e\x8f\x90\x91\x92\x93\x94\x95\x96\x97" };

        vcard_text(t, names[i], "+49*1#");
        CHECK(strlen(t) < sizeof t && cards(t, v, 4) == 1);
        CHECK(!strcmp(v[0].name, names[i]) && v[0].n == 1 && !strcmp(v[0].tel[0].number, "+49*1#"));
    }
}

static void test_words_mode(void)
{
    char shown[WORD_MAX];

    memset(&own, 0, sizeof own);
    start(160, WRITE_WORDS);
    CHECK(w.n == 0);
    type("46");
    writer_shown(&w, shown);
    CHECK(!strcmp(shown, "Go")); /* the first two letters of the best one, a capital at the start */
    CHECK(!strcmp(type("63="), "Good "));
    CHECK(!strcmp(type("4663>="), "Good home "));
    CHECK(!strcmp(type("4663*0"), "Good home home "));
    CHECK(!strcmp(type("22810"), "Good home home act. ")); /* the space goes before the mark */
    CHECK(!strcmp(type("4663$"), "Good home home act. Good"));
    CHECK(!strcmp(type("0228=$"), "Good home home act. Good act")); /* nor is one left at the end */

    start(160, WRITE_WORDS);
    CHECK(!strcmp(type("46636="), "Goodness ")); /* longer than what was typed */
    CHECK(!strcmp(type("1"), "Goodness."));
    CHECK(!strcmp(type("1"), "Goodness,"));
    CHECK(!strcmp(type("228="), "Goodness, act ")); /* a space of its own after a mark */
    CHECK(!strcmp(type("c"), "Goodness, act"));
    CHECK(!strcmp(type("ccc"), "Goodness, "));
    CHECK(!strcmp(type("8237=3668="), "Goodness, \xfc\x62\x65r don't "));

    start(160, WRITE_WORDS); /* c'est */
    CHECK(!strcmp(type("2378="), "C'est "));

    start(160, WRITE_WORDS); /* another capital */
    CHECK(!strcmp(type("228=228#="), "Act Act "));
    CHECK(!strcmp(type("228c c"), "Act Act ")); /* only the keys go */

    start(6, WRITE_WORDS); /* no room */
    type("46636=");
    CHECK(strlen(text) <= 6);
    CHECK(strlen(type("4663=4663=0011")) <= 6);
}

static void test_own_words(void)
{
    memset(&own, 0, sizeof own);
    start(160, WRITE_WORDS);
    type("228="); /* Act */
    type("99");   /* nothing begins so */
    CHECK(w.n == 0);
    type("=");
    CHECK(w.spelling && !strcmp(text, "Act "));
    CHECK(!strcmp(type("99 999 "), "Act xy"));
    CHECK(!strcmp(type("0"), "Act xy "));
    CHECK(own.changed);
    CHECK(!strcmp(type("99="), "Act xy xy ")); /* known now */

    start(160, WRITE_WORDS);
    type("228=");
    CHECK(w.n == 1 && !strcmp(w.hits[0].word, "xy")); /* what came after it before */
    CHECK(!strcmp(type("="), "Act xy "));

    start(160, WRITE_WORDS); /* the arrows go past the last one, to spell it */
    type("8237<=");
    CHECK(w.spelling && !text[0]);
    CHECK(!strcmp(type("8 2 33 777 $"), "Taer"));
    CHECK(!strcmp(own.w[own.n - 1].word, "taer")); /* the capital was the sentence's */

    start(160, WRITE_WORDS); /* the end does not lose a word that is not known */
    type("9999$");
    CHECK(w.spelling);

    for (own.n = 0, w.at = 0; w.at < OWN_WORDS + 5; w.at++) { /* the oldest go */
        char word[8];

        sprintf(word, "a%c%c", 'a' + w.at / 26, 'a' + w.at % 26);
        own_add(&own, "-", word);
    }
    CHECK(own.n == OWN_WORDS && !strcmp(own.w[0].word, "aaf"));
}

static void test_t9_mode(void)
{
    char shown[WORD_MAX];
    int i;

    memset(&own, 0, sizeof own);
    start(160, WRITE_T9);
    type("46");
    CHECK(w.n == 2); /* go and ho, what longer words begin with, each of them once */
    writer_shown(&w, shown);
    CHECK(!strcmp(shown, "Go"));
    type("63");
    CHECK(w.n == 4); /* good, home, gone and hood, not goodness and homework */
    for (i = 0; i < w.n; i++) {
        CHECK(w.hits[i].whole && strlen(w.hits[i].word) == 4);
    }
    CHECK(!strcmp(type(">="), "Home "));
    CHECK(!strcmp(type("22810"), "Home act. "));
    start(160, WRITE_T9);
    type("4663=228=");
    start(160, WRITE_T9);
    type("4663=");
    CHECK(!w.n); /* what came next before is not suggested, as with words */
    CHECK(!strcmp(type("=4663="), "Good good "));
    start(160, WRITE_T9);
    CHECK(!strcmp(type("2378="), "C'est "));
    type("99=");
    CHECK(w.spelling && !strcmp(type("99 999 0"), "C'est xy "));
    CHECK(!strcmp(type("99=#2"), "C'est xy xy a")); /* small letters are next */
    CHECK(w.mode == WRITE_SMALL);
    CHECK(!strcmp(type("####"), "C'est xy xy a") && w.mode == WRITE_T9);
    words.n = 0;
    start(20, WRITE_T9);
    CHECK(w.mode == WRITE_SMALL);
    words.n = WORDS_N;
}

static void test_letters_mode(void)
{
    memset(&own, 0, sizeof own);
    start(20, WRITE_SMALL); /* as it was without words */
    CHECK(!strcmp(type("44 33555 555666"), "Hello"));
    CHECK(!strcmp(type("0"), "Hello "));
    CHECK(!strcmp(type("#2"), "Hello A"));
    CHECK(!strcmp(type("#22"), "Hello A22"));
    CHECK(!strcmp(type("#228="), "Hello A22act "));
    start(20, WRITE_SMALL);
    w.plain = 1;
    CHECK(!strcmp(type("22#2##2222 2"), "bA2a"));
    memset(&own, 0, sizeof own);
    type("$");
    CHECK(!own.n);
    words.n = 0; /* no file: no words */
    start(20, WRITE_WORDS);
    CHECK(w.mode == WRITE_SMALL && !strcmp(type("2###2"), "Aa"));
    words.n = WORDS_N;
}

static void test_utf8(void)
{
    char s[] = "a\xc3\xa4\xd0\x96\xd1\x91\xe2\x82\xac\xe2\x80\x99\xf0\x9f\x98\x80\xe4z\xc3", back[64];
    int i;

    text_from_utf8(s);
    CHECK(!strcmp(s, "a\xe4\x86\xf7\x14'?\xe4z\xc3"));
    for (i = 1; i < 256; i++) {
        char one[2];

        one[0] = (char)i;
        one[1] = 0;
        if (i > 8 && i < ' ' && i != '\n' && (i < 0x10 || i == 0x1F)) {
            continue; /* no character has these */
        }
        CHECK(i == 0x1E || letter_small(letter_capital(one[0])) == letter_small(one[0])); /* but for the i without a dot */
        text_to_utf8(back, one);
        text_from_utf8(back);
        CHECK(!strcmp(back, one));
    }
    CHECK(letter_key('\1') == '3' && letter_key('\6') == '4' && letter_key('\7') == '4' && letter_key('\4') == '2' && letter_small('\2') == '\6');
    CHECK(letter_key('\x80') == '2' && letter_key('\xbf') == '9' && letter_key('\xf7') == '3' && letter_key('\xdf') == '7' && !letter_key('\''));
}

static void test_turkish(void)
{
    static unsigned char d[WORDS_HEAD + 4 + 5] = "NGW1";
    static const char word[] = "i\xe7in";

    put(d + 4, 1);
    put(d + 8, sizeof d);
    put(d + 12, 3);
    put(d + WORDS_HEAD, 100u << 24 | (WORDS_HEAD + 4));
    memcpy(d + WORDS_HEAD + 4, word, sizeof word);
    CHECK(words_open(&words, d, sizeof d) && words.letters == 3);
    memset(&own, 0, sizeof own);
    start(60, WRITE_WORDS);
    CHECK(!strcmp(type("4246="), "\x1b\xe7in ")); /* the capital has its dot */
    CHECK(!strcmp(type("4246="), "\x1b\xe7in i\xe7in "));
    text[5] = 0; /* the cursor goes back */
    writer_moved(&w);
    CHECK(!w.space && w.n == 1 && !strcmp(type("="), "\x1b\xe7in i\xe7in "));
    CHECK(letter_small('I') == 0x1e && letter_capital(0x1e) == 'I' && letter_key(0x1c) == '4' && letter_key(0x1a) == '7');
    letter_dots = 0;
    CHECK(letter_small('I') == 'i' && letter_capital('i') == 'I' && letter_small(0x1b) == 'i');
}

static void test_alphabet(void)
{
    unsigned char two[2];
    char s[200];
    GsmText t;
    int i;

    for (i = 0; i < 0x80; i++) {
        char c = gsm_char(i, 0);

        CHECK(i == GSM_ESCAPE || i == '\r' || c == '?' || (gsm_codes(c, two) == 1 && two[0] == i));
    }
    CHECK(gsm_codes('\x14', two) == 2 && two[1] == 0x65 && gsm_char(0x65, 1) == '\x14');
    gsm_text(&t, "\xe4\x14@");
    CHECK(!t.wide && t.n == 4 && t.room == 156 && t.code[0] == 0x7B && t.code[1] == 0x1B && t.code[2] == 0x65 && !t.code[3]);
    gsm_text(&t, "\x80\xa1");
    CHECK(t.wide && t.n == 2 && t.room == 68);
    memset(s, 'x', 160);
    s[160] = 0;
    s[0] = '\xea';
    s[1] = '\xc0';
    gsm_text(&t, s); /* too long for two bytes each: without the accents */
    CHECK(!t.wide && t.n == 160 && t.room == 0 && t.code[0] == 'e' && t.code[1] == 'A');
    s[60] = 0;
    gsm_text(&t, s);
    CHECK(t.wide && t.n == 60 && t.room == 100);
    s[60] = 'x';
    s[2] = '\xa0';
    gsm_text(&t, s);
    CHECK(t.wide && t.room == -90);
}

void test_words(void)
{
    test_word_file();
    test_two_languages();
    test_romanian();
    test_vcard();
    test_words_mode();
    test_own_words();
    test_t9_mode();
    test_letters_mode();
    test_utf8();
    test_turkish();
    test_vietnamese();
    test_alphabet();
}
