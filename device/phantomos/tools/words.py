"""Makes the word files for writing with the number keys (ui/words.h) out of word lists
with counts: words.py <folder for the results> <folder for the lists> [language ...].

The lists are those of FrequencyWords, https://github.com/hermitdave/FrequencyWords, made
from the subtitles of OpenSubtitles 2018; its content is under CC BY-SA 4.0, and so are
the files that this makes. Those that are not in the folder are downloaded."""
import math
import os
import re
import struct
import sys
import unicodedata
import urllib.request

import vietnamese

COMMIT = "0e18d96445b6cb9a8ca34ab2f88b5056785ac378"
URL = "https://raw.githubusercontent.com/hermitdave/FrequencyWords/%s/content/2018/%s/%s"
LONGEST = 24
SHORT = {1: 300, 2: 700, 3: 9000}  # shorter words are only taken from so many at the start: many are none
MARKS = "\u00bf\u00a1\u00a3\u00a7\u20ac\u00b0\u00a5\u00ab\u00bb"  # from 0x10 on, as in ui/letters.h

# The name in the settings; single letters that are words
LANGUAGES = {
    "en": ("English", "ai"),
    "de": ("Deutsch", ""),
    "fr": ("Fran\u00e7ais", "a\u00e0y"),
    "es": ("Espa\u00f1ol", "aeyou"),
    "ru": ("\u0420\u0443\u0441\u0441\u043a\u0438\u0439", "\u0430\u0432\u0438\u043a\u043e\u0441\u0443\u044f"),
    "tr": ("T\u00fcrk\u00e7e", "o"),
    "pt": ("Portugu\u00eas", "aoe\u00e9\u00e0\u00f3"),
    "ro": ("Rom\u00e2n\u0103", "aeo\u0219i"),
    "vi": ("Ti\u1ebfng Vi\u1ec7t", "\u00e0\u00e1\u1ea1\u1eeb\u01a1\u1edf\u00f4\u1ed3\u1ed5\u00fd\u1ef7\u00ea\u1ebf\u00f2\u1ee7\u1edd\u1eeba\u1ea3oy"),
    "uk": ("\u0423\u043a\u0440\u0430\u0457\u043d\u0441\u044c\u043a\u0430", "\u0430\u0431\u0432\u0436\u0437\u0439\u043e\u0443\u044f\u0454\u0456"),
}
UKRAINIAN = "\u0404\u0406\u0407\u0490\u0454\u0456\u0457\u0491"  # from 1 on, there too
TURKISH = "\u011e\u015e\u0130\u011f\u015f\u0131"  # from 0x19 on
ROMANIAN = dict(zip("\u0102\u0218\u021a\u0103\u0219\u021b", (0x0b, 0x0e, 0x1f, 0x0c, 0x0f, 0x7f)))
VIETNAMESE = {c: bytes((base, sign)) for c, base, sign in vietnamese.letters()}
# A syllable without its tone: what it begins with, the vowels, what it ends with
SYLLABLE = re.compile("(b|ch?|d|\u0111|gh?|gi|h|kh?|l|m|n|ngh?|nh|ph?|qu|r|s|th?|tr|v|x)?"
                      "(i[a\u00ea]?|y[a\u00ea]?|u[a\u00ea\u00f4\u01a1iy]?|uy[a\u00ea]|o[aeio\u0103]?|\u01b0[a\u01a1iu]?|a[iouy]?|\u0103|\u00e2[uy]?|eo?|\u00eau?|\u00f4i?|\u01a1i?"
                      "|i\u00eau|y\u00eau|iu|o[a\u0103][iyo]|oeo|u\u00e2y?|u\u00f4i|\u01b0\u01a1[iu]|uyu)"
                      "(ch?|m|ng?|nh|p|t)?")
TONES = "\u0300\u0301\u0303\u0309\u0323"
ONLY_RUSSIAN = "\u044b\u044d\u0451\u044a"
# The list has no word with an apostrophe
APOSTROPHE = """п'ять ім'я сім'я сім'ї сім'ю пам'ять пам'яті пам'ятаю пам'ятаєш пам'ятає пам'ятаєте пам'ятай запам'ятай
    дев'ять п'ятниця п'ятницю п'ятнадцять п'ятдесят здоров'я зв'язок зв'язку зв'язатися обов'язково об'єкт комп'ютер
    кар'єра інтерв'ю м'ясо м'яч п'ю п'єш п'є п'яний в'язниця в'язниці подвір'я любов'ю кров'ю розв'язати з'явився
    з'явилася з'явитися з'їсти з'їв під'їзд від'їзд ім'ям об'єднати дерев'яний м'який комп'ютера""".split()
ACCENTS = {
    "en": "\u00e9",
    "de": "\u00e4\u00f6\u00fc\u00df\u00e9",
    "fr": "\u00e0\u00e2\u00e6\u00e7\u00e9\u00e8\u00ea\u00eb\u00ee\u00ef\u00f4\u00f9\u00fb\u00fc\u00ff",
    "tr": "\u00e7\u011f\u0131\u00f6\u015f\u00fc\u00e2\u00ee\u00fb",
    "pt": "\u00e1\u00e0\u00e2\u00e3\u00e7\u00e9\u00ea\u00ed\u00f3\u00f4\u00f5\u00fa\u00fc",
    "ro": "\u0103\u00e2\u00ee\u0219\u021b",
    "es": "\u00e1\u00e9\u00ed\u00f1\u00f3\u00fa\u00fc",
}
ELISIONS = "c' d' j' l' m' n' s' t' qu' jusqu' lorsqu' puisqu' quelqu'".split()  # words_parts() adds the rest
# The lists have "don" and "'t" as two words. After each ending: the words it is added to.
ENGLISH = {
    "n't": "do does did is are was were have has had would could should must need ca wo ai",
    "'s": "it that he she what there here who where let how",
    "'m": "I",
    "'re": "you we they",
    "'ll": "I you he she it we they that",
    "'ve": "I you we they would could should",
    "'d": "I you he she we they",
}
PIECES = "don didn doesn isn wasn aren weren couldn wouldn shouldn hadn hasn haven ain mustn needn".split()
CAPITALS = {
    "en": """monday tuesday wednesday thursday friday saturday sunday january february april june july august september
        october november december english german french spanish russian american london america england germany
        france spain russia europe christmas""",
}
# German nouns by their endings, also in the plural
NOUNS = ("ung", "heit", "keit", "schaft", "t\u00e4t", "ion", "ismus")
NOT_NOUNS = ("jung", "blutjung")
DEUTSCH = """montag dienstag mittwoch donnerstag freitag samstag sonntag januar februar m\u00e4rz april mai juni juli august
    september oktober november dezember deutschland berlin frau mann kind kinder haus zeit jahr jahre tag tage woche
    stunde minute minuten uhr geld freund freunde freundin mutter vater eltern bruder schwester sohn tochter familie
    leute mensch menschen welt stadt land auto stra\u00dfe schule buch hand kopf herz auge augen name wort nacht abend
    mittag wasser telefon handy nummer nachricht problem frage antwort ende anfang idee gott polizei arzt hund
    katze t\u00fcr zimmer bett tisch k\u00fcche bier wein kaffee bus zug flughafen bahnhof wetter sonne regen geburtstag
    weihnachten gl\u00fcck angst""".split()


def data(text):
    """A text's bytes: one a character, or two (ui/letters.h)"""
    return b"".join(VIETNAMESE.get(c) or bytes([code(c)]) for c in text)


def code(c):
    """A character's byte, as letter_from() in ui/letters.h; 0 without one"""
    u = ord(c)
    if u < 0x80 or (0xc0 <= u <= 0xff and u not in (0xd7, 0xf7)):
        return u
    if 0x410 <= u <= 0x44f:
        return u - 0x410 + 0x80
    if c in UKRAINIAN:
        return 1 + UKRAINIAN.index(c)
    if c in TURKISH:
        return 0x19 + TURKISH.index(c)
    if c in ROMANIAN:
        return ROMANIAN[c]
    if c in MARKS:
        return 0x10 + MARKS.index(c)
    return {0x401: 0xd7, 0x451: 0xf7}.get(u, 0)


def key(c):
    """The number key of a letter, as letter_key() there"""
    c = c.lower()[0]
    u = ord(c)
    if 0x430 <= u <= 0x44f:
        return str(2 + (u - 0x430) // 4)
    if u == 0x451:
        return "3"
    if c in UKRAINIAN:
        return "34423442"[UKRAINIAN.index(c)]
    c = {"\u00e6": "a", "\u00f0": "d", "\u00f8": "o", "\u00fe": "t", "\u00df": "s", "\u0131": "i", "\u0111": "d"}.get(c, unicodedata.normalize("NFD", c)[0])
    return "22233344455566677778889999"[ord(c) - 97] if "a" <= c <= "z" else ""


def fetch(folder, language, kind):
    name = "%s_%s.txt" % (language, kind)
    path = os.path.join(folder, name)
    if not os.path.exists(path):
        with urllib.request.urlopen(URL % (COMMIT, language, name), timeout=60) as r:
            data = r.read()
        with open(path + ".part", "wb") as f:
            f.write(data)
        os.replace(path + ".part", path)
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            word, _, count = line.rstrip("\r\n").rpartition(" ")
            if word and count.isdigit():
                out.append((unicodedata.normalize("NFC", word), int(count)))
    return out


def ukrainian(rows, russian):
    """Without the Russian words that this list has, too: those that are not more frequent
    than Russian subtitles in it explain, going by the words that cannot be Ukrainian."""
    there = dict(russian)
    alien = [(n, there[w]) for w, n in rows if w in there and any(c in ONLY_RUSSIAN for c in w)]
    share = sum(n for n, _ in alien) / sum(n for _, n in alien)
    out = []
    for word, count in rows:
        if any(ord(c) >= 0x400 for c in word) or word == "i":
            word = word.replace("i", "\u0456")
        if not any(c in ONLY_RUSSIAN for c in word) and count > 2 * share * there.get(word, 0):
            out.append((word, count))
    return out + [(w, 400) for w in APOSTROPHE]


def syllable(word):
    """Can this be Vietnamese? The list has the syllables one by one, as they are written, and
    the English words and names of the subtitles."""
    parts = unicodedata.normalize("NFD", word)
    tones = [c for c in parts if c in TONES]
    fits = SYLLABLE.fullmatch(unicodedata.normalize("NFC", "".join(c for c in parts if c not in TONES)))
    closed = fits and fits[3] in ("c", "ch", "p", "t")  # those have one of two tones
    return bool(fits) and (tones in (["\u0301"], ["\u0323"]) if closed else len(tones) < 2)


def german(word, all_words):
    single = word
    if word.endswith("en") and word[:-2] in all_words:
        single = word[:-2]
    if len(word) > 4 and single.endswith(NOUNS) and single not in NOT_NOUNS:
        return True
    return word in DEUTSCH


def words(language, rows):
    """Each word with its count"""
    single = LANGUAGES[language][1]
    counts = dict(rows)
    out = {}
    for i, (word, count) in enumerate(rows):
        word = word.replace("\u0153", "oe").replace("\u0130", "i")
        if language == "ro":  # old programs have s and t with a cedilla
            word = word.replace("\u015f", "\u0219").replace("\u0163", "\u021b")
        if language == "vi":
            if count < 20 or not syllable(word) or (len(word) == 1 and word not in single):
                continue
            out[word] = out.get(word, 0) + count
            continue
        if i >= SHORT.get(len(word), len(rows)) and "'" not in word:
            continue
        if language in ("ru", "uk"):
            if not all(ord(c) >= 0x400 or c == "'" for c in word):
                continue
        elif not all("a" <= c <= "z" or c == "'" or c in ACCENTS[language] for c in word):
            continue
        if "'" in word and not (language == "fr" and (word in ELISIONS or word == "aujourd'hui") or word in APOSTROPHE):
            continue
        if len(word) == 1 and word not in single:
            continue
        if len(word) > LONGEST:
            continue
        if language == "en" and word in PIECES:
            continue
        if language == "de" and german(word, counts):
            word = word[0].upper() + word[1:]
        elif word in CAPITALS.get(language, "").split():
            word = word[0].upper() + word[1:]
        elif language == "en" and word == "i":
            word = "I"
        out[word] = out.get(word, 0) + count
    if language == "en":
        for ending, before in ENGLISH.items():
            total = sum(counts.get(b.lower(), 0) for b in before.split())
            for b in before.split():
                if ending == "n't":  # "didn" is only in there for "didn't", but "can" and "won" are words
                    n = counts.get(b + "n", 0) // (3 if b in ("ca", "wo") else 1)
                else:  # the ending's count, shared out as those words are frequent
                    n = min(counts.get(b.lower(), 0), counts.get(ending, 0) * counts.get(b.lower(), 0) // max(total, 1))
                if n:
                    out[b + ending] = n
    return out


def marks(rows):
    """Those of key 1, the most frequent first. Of the ignored list, as they are no words."""
    usual = ".,?!1'@-:/()&%+=*#$_\"[]"
    counts = dict(r for r in rows if len(r[0]) == 1)
    own = [c for c in "\u00bf\u00a1\u20ac\u00a3" if counts.get(c, 0) > 1000]
    first = sorted(".,?!" + "".join(c for c in own if c in "\u00bf\u00a1"), key=lambda c: -counts.get(c, 0))
    rest = [c for c in usual if c not in first] + [c for c in "\u20ac\u00a3" if c not in first]
    return ("".join(first) + "".join(rest))[:31]


def make(language, folder):
    name = LANGUAGES[language][0]
    rows = fetch(folder, language, "50k")
    if language == "uk":
        rows = ukrainian(rows, fetch(folder, "ru", "50k"))
    counted = words(language, rows)
    low, high = math.log(min(counted.values())), math.log(max(counted.values()))
    rows = []
    for word, count in counted.items():
        weight = 1 + int(254 * (math.log(count) - low) / max(high - low, 1))
        rows.append(("".join(key(c) for c in word), -weight, word))
    rows.sort()
    at = 64 + 4 * len(rows)
    parts, texts = [], []
    for _, weight, word in rows:
        coded = data(word) + b"\0"
        parts.append(struct.pack("<I", at | -weight << 24))
        texts.append(coded)
        at += len(coded)
    index, text = b"".join(parts), b"".join(texts)
    head = struct.pack("<4sIII16s32s", b"NGW1", len(rows), at, {"ru": 1, "uk": 2, "tr": 3, "ro": 4, "vi": 5}.get(language, 0),
                       data(name)[:15], data(marks(fetch(folder, language, "ignored"))))
    return head + index + text, len(rows)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    os.makedirs(sys.argv[1], exist_ok=True)
    os.makedirs(sys.argv[2], exist_ok=True)
    for language in sys.argv[3:] or LANGUAGES:
        made, n = make(language, sys.argv[2])
        with open(os.path.join(sys.argv[1], language + ".ngw"), "wb") as f:
            f.write(made)
        print("%s: %d words, %d bytes" % (language, n, len(made)))


if __name__ == "__main__":
    main()
