"""Makes ngfonts.h out of the kernel's fonts: fonts.py <tree>. 256 characters, one byte
a line, in the order of ui/letters.h, and after them those of ng_signed, for Vietnamese.
The kernel's fonts have code page 437; what that
has not is put together from its letters, or drawn here."""
import re
import sys

import vietnamese

MARKS = "\u00bf\u00a1\u00a3\u00a7\u20ac\u00b0\u00a5\u00ab\u00bb"  # from 0x10 on
UKRAINIAN = "\u0404\u0406\u0407\u0490\u0454\u0456\u0457\u0491"  # from 1 on
TURKISH = "\u011e\u015e\u0130\u011f\u015f\u0131"  # from 0x19 on
ROMANIAN = {0x0b: "\u0102", 0x0e: "\u0218", 0x1f: "\u021a", 0x0c: "\u0103", 0x0f: "\u0219", 0x7f: "\u021b"}
SAME = dict(zip("\u0410\u0412\u0415\u041a\u041c\u041d\u041e\u0420\u0421\u0422\u0425\u0430\u0435\u043e\u0440\u0441\u0443\u0445\u0401\u0451\u0406\u0407\u0456\u0457",
                "ABEKMHOPCTXaeopcyx\u00cb\u00ebI\u00cfi\u00ef"))
# In 5 columns: from the line of the capitals on, or with _ from that of the small ones
DRAWN = {
    0x411: "##### #.... #.... ####. #...# #...# ####.", 0x413: "##### #.... #.... #.... #.... #.... #....",
    0x414: "..##. .#.#. .#.#. .#.#. .#.#. ##### #...#", 0x416: "#.#.# #.#.# .###. ..#.. .###. #.#.# #.#.#",
    0x417: ".###. #...# ....# ..##. ....# #...# .###.", 0x418: "#...# #...# #..## #.#.# ##..# #...# #...#",
    0x419: "#.#.# #...# #..## #.#.# ##..# #...# #...#", 0x41b: "..### .#..# .#..# .#..# .#..# .#..# #...#",
    0x41f: "##### #...# #...# #...# #...# #...# #...#", 0x423: "#...# #...# #...# .#### ....# #...# .###.",
    0x424: "..#.. .###. #.#.# #.#.# #.#.# .###. ..#..", 0x426: "#..#. #..#. #..#. #..#. #..#. #..#. ##### ....#",
    0x427: "#...# #...# #...# .#### ....# ....# ....#", 0x428: "#.#.# #.#.# #.#.# #.#.# #.#.# #.#.# #####",
    0x429: "#.#.# #.#.# #.#.# #.#.# #.#.# #.#.# ##### ....#", 0x42a: "##... .#... .#... .###. .#..# .#..# .###.",
    0x42b: "#...# #...# #...# ##..# #.#.# #.#.# ##..#", 0x42c: "#.... #.... #.... ####. #...# #...# ####.",
    0x42d: ".###. #...# ....# ..### ....# #...# .###.", 0x42e: "#..#. #.#.# #.#.# ###.# #.#.# #.#.# #..#.",
    0x42f: ".#### #...# #...# .#### ..#.# .#..# #...#",
    0x431: "...## .##.. #.... ####. #...# #...# .###.", 0x432: "_####. #...# ####. #...# ####.",
    0x433: "_##### #.... #.... #.... #....", 0x434: "_..##. .#.#. .#.#. ##### #...#",
    0x436: "_#.#.# .###. ..#.. .###. #.#.#", 0x437: "_####. ....# ..##. ....# ####.",
    0x438: "_#...# #..## #.#.# ##..# #...#", 0x439: "..#.. ..... #...# #..## #.#.# ##..# #...#",
    0x43a: "_#..#. #.#.. ##... #.#.. #..#.", 0x43b: "_..### .#..# .#..# .#..# #...#",
    0x43c: "_#...# ##.## #.#.# #...# #...#", 0x43d: "_#...# #...# ##### #...# #...#",
    0x43f: "_##### #...# #...# #...# #...#", 0x442: "_##### ..#.. ..#.. ..#.. ..#..",
    0x444: "_..#.. .###. #.#.# #.#.# .###. ..#..", 0x446: "_#..#. #..#. #..#. #..#. ##### ....#",
    0x447: "_#...# #...# .#### ....# ....#", 0x448: "_#.#.# #.#.# #.#.# #.#.# #####",
    0x449: "_#.#.# #.#.# #.#.# #.#.# ##### ....#", 0x44a: "_##... .#... .###. .#..# .###.",
    0x44b: "_#...# #...# ##..# #.#.# ##..#", 0x44c: "_#.... #.... ####. #...# ####.",
    0x44d: "_.###. ....# ..### ....# .###.", 0x44e: "_#..#. #.#.# ###.# #.#.# #..#.",
    0x44f: "_.#### #...# .#### .#..# #...#",
    0x404: ".###. #...# #.... ###.. #.... #...# .###.", 0x454: "_.###. #.... ###.. #.... .###.",
    0x490: "....# ##### #.... #.... #.... #.... #....", 0x491: "_....# ##### #.... #.... #....",
    0x130: "..#.. ..... .###. ..#.. ..#.. ..#.. .###.",
    0xd8: ".##.# #..#. #.#.# #.#.# #.#.# .#..# #.##.", 0xf8: "_.##.# #..#. #.#.# .#..# #.##.",
    0xa7: ".###. #.... .###. #...# .###. ....# .###.", 0x20ac: "..### .#... ####. .#... ####. .#... ..###",
}
# Accents above capitals: 6x10 has one line for them, 8x16 two
ACCENTS = {0x300: (0x40, 0x60, 0x30), 0x301: (0x10, 0x0c, 0x18), 0x302: (0x20, 0x18, 0x24), 0x303: (0x68, 0x76, 0xdc), 0x308: (0x50, 0x6c, 0x6c)}
LIKE = {0xd0: "D", 0xde: "P", 0xf0: "d", 0xfe: "p"}


def character(code):
    """What ui/letters.h has there"""
    if code in ROMANIAN:
        return ROMANIAN[code]
    if 1 <= code <= 8:
        return UKRAINIAN[code - 1]
    if 0x19 <= code <= 0x1e:
        return TURKISH[code - 0x19]
    if 0x10 <= code < 0x10 + len(MARKS):
        return MARKS[code - 0x10]
    if 0x80 <= code < 0xc0:
        return chr(code - 0x80 + 0x410)
    return {0xd7: "\u0401", 0xf7: "\u0451"}.get(code, chr(code))


def drawn(text, h):
    """5 x 7 dots, as they are or made larger"""
    small = text[0] == "_"
    rows = [int(r.replace(".", "0").replace("#", "1"), 2) for r in text.strip("_").split()]
    out = [0] * h
    if h == 10:
        for i, r in enumerate(rows):
            out[(3 if small else 1) + i] = r << 3
        return out
    top, n, base = (5, 7, 5) if small else (2, 10, 7)
    lines = [(i * base // n, top + i) for i in range(n)] + [(base + i, top + n + i) for i in range(len(rows) - base)]
    for r, y in lines:
        for x in range(7):
            out[y] |= (rows[r] >> (4 - x * 5 // 7) & 1) << (7 - x)
    return out


def glyph(b, h, c):
    import unicodedata

    def kernel(ch):
        at = ch.encode("cp437")[0]
        return b[at * h:at * h + h]

    c = SAME.get(c, c)
    if (c in TURKISH or c in ROMANIAN.values()) and ord(c) not in DRAWN:
        out = list(kernel("i" if c == "\u0131" else unicodedata.normalize("NFD", c)[0]))
        first, last = (3, 7) if h == 10 else (5, 11)  # lines of small letters
        if c == "\u0131":
            out[:first] = [0] * first
        elif c in "\u015e\u015f\u0218\u0219\u021a\u021b":
            out[last + 1:last + 3] = (0x20, 0x40) if h == 10 else (0x18, 0x30)
        elif c in "\u011f\u0103":
            out[:first] = (0x50, 0x20, 0) if h == 10 else (0, 0x44, 0x6c, 0x38, 0)
        else:
            out[0:1 if h == 10 else 2] = (0x50,) if h == 10 else (0x44, 0x38)
        return out
    if ord(c) in DRAWN:
        return drawn(DRAWN[ord(c)], h)
    if ord(c) in LIKE:
        return kernel(LIKE[ord(c)])
    try:
        return kernel(c)
    except UnicodeEncodeError:
        pass
    parts = unicodedata.normalize("NFD", c)
    if len(parts) != 2 or ord(parts[1]) not in ACCENTS:
        return kernel("?")
    out = list(kernel(parts[0]))
    if c.islower():  # the accent of one that the font has
        other = {0x303: "\u00f1", 0x301: "\u00e9"}[ord(parts[1])]
        first = 3 if h == 10 else 5
        return kernel(other)[:first] + out[first:]
    lines = ACCENTS[ord(parts[1])]
    for i, line in enumerate(lines[:1] if h == 10 else lines[1:]):
        out[i] = line
    return out


# What is above a letter, in lines from the top. 6x10: small letters have three lines for it
# and capitals, which are made lower, two; 8x16: five and four. A tone beside a hat: right of it.
TONES = {
    10: {0x301: "...#. ..#..", 0x300: ".#... ..#..", 0x309: ".##.. ..#..", 0x303: ".#.#. #.#.."},
    16: {0x301: "....##.. ...##... ..##....", 0x300: ".##..... ..##.... ...##...", 0x309: "..###... ....##.. ...##...", 0x303: ".###.##. ##.###.."},
}
BESIDE = {
    10: {0x301: ".....# ....#.", 0x300: "....#. .....#", 0x309: "....## .....#", 0x303: "...#.# ..#.#."},
    16: {0x301: "......## .....##.", 0x300: ".....##. ......##", 0x309: ".....##. ......## .....##.", 0x303: ".###.##. ##.###.."},
}
HATS = {
    10: {0x302: ".#... #.#..", 0x306: "#.#.. .#..."},
    16: {0x302: "..##.... .#..#...", 0x306: ".#..#... ..##...."},
}


def signed(b, h, c):
    """A letter of Vietnamese: the Latin one, a hat, a horn or a stroke, and a tone"""
    import unicodedata

    def put(lines, at):
        for i, line in enumerate(lines.split()):
            if 0 <= at + i < h:
                out[at + i] |= sum(0x80 >> k for k, x in enumerate(line) if x == "#")

    parts = unicodedata.normalize("NFD", {"\u0111": "d", "\u0110": "D"}.get(c, c))
    marks = [ord(x) for x in parts[1:]]
    small, low = parts[0].islower(), h == 10
    out = list(glyph(b, h, "\u0131" if parts[0] == "i" else parts[0]))
    if c in "\u0111\u0110":
        put(("..####" if low else "..#####.") if small else "###.." if low else "####....", (2 if low else 3) if small else 4 if low else 6)
        return out
    hat = [m for m in marks if m in HATS[h]]
    tone = [m for m in marks if m in TONES[h]]
    if not small and (hat or tone):  # lower, for the marks
        lines = out[1:8] if low else out[2:12]
        out[:8 if low else 12] = [0, 0] + [lines[i] for i in (0, 1, 2, 4, 5, 6)] if low else [0] * 4 + [lines[i] for i in (0, 1, 2, 4, 5, 7, 8, 9)]
    top = 0 if low else 0 if not small else 1
    if hat:
        put(HATS[h][hat[0]], (1 if small else 0) if low else 2 if small else 1)
        for m in tone:
            put(BESIDE[h][m], 0)
    else:
        for m in tone:
            put(TONES[h][m], top)
    if 0x31b in marks:
        put(".....# ....#." if low else "......## ......## .....##.", (2 if small else 1 if not tone else 2) if low else (4 if small else 1 if not tone else 3))
    if 0x323 in marks:
        put(("....#." if parts[0] == "y" else "..#...") if low else (".....##. .....##." if parts[0] == "y" else "...##... ...##..."), 9 if low else 13)
    return out


def tiny(b, c):
    """4 x 6: a letter without its accent, where the font has none with it"""
    import unicodedata

    c = SAME.get(c, c)
    for ch in (c, unicodedata.normalize("NFD", c)[0], {"\u0131": "i"}.get(c, "?")):
        try:
            at = ch.encode("cp437")[0]
            return b[at * 6:at * 6 + 6]
        except UnicodeEncodeError:
            pass


def main():
    more = vietnamese.letters()
    print("/* From the kernel's lib/fonts, GPL-2.0, and tools/fonts.py. */")
    print("#define NG_SIGNED %d" % len(more))
    print("static const unsigned char ng_signed[NG_SIGNED][2] = { %s };" % ", ".join("{ 0x%02x, 0x%02x }" % (c, sign) for _, c, sign in more))
    for name, h in (("6x10", 10), ("8x16", 16), ("mini_4x6", 6)):
        with open("%s/lib/fonts/font_%s.c" % (sys.argv[1], name)) as f:
            s = f.read()
        s = re.sub(r"/\*.*?\*/", "", s[s.index("}, {"):], flags=re.S)
        b = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", s)]
        if len(b) != 256 * h:
            sys.exit("font %s: %d bytes" % (name, len(b)))
        if h == 6:
            out = [v for c in range(256) for v in (tiny(b, character(c)) if c >= 0x7f or c < 32 else b[c * 6:c * 6 + 6])]
            out += [v for c, _, _ in more for v in tiny(b, {"\u0111": "d", "\u0110": "D"}.get(c, c))]
            print("static const unsigned char ng_font_4x6[] = { %s };" % ", ".join("0x%02x" % (v & 0xf0) for v in out))
            continue
        out = [v for c in range(256) for v in (glyph(b, h, character(c)) if c >= 0x80 or c in ROMANIAN or 1 <= c <= 8 or 0x19 <= c <= 0x1e or c - 0x10 in range(len(MARKS)) else b[c * h:c * h + h])]
        out += [v for c, _, _ in more for v in signed(b, h, c)]
        print("static const unsigned char ng_font_%s[] = { %s };" % (name, ", ".join("0x%02x" % v for v in out)))


if __name__ == "__main__":
    main()
