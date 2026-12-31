"""The letters that only Vietnamese has, as ui/letters.h has them: a Latin letter and a sign."""
import ast
import os
import re


def letters():
    """[(character, byte, sign)], first the small letters and each capital after its small one"""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ui", "letters.h")
    with open(path, encoding="utf-8") as f:
        s = f.read()
    table = s[s.index("letter_signed[] ="):]
    table = b"".join(ast.literal_eval("b" + p) for p in re.findall(r'"[^"]*"', table[:table.index(";")]))
    last = re.search(r"letter_signed_last\[\] = \{([^}]*)\}", s)[1]
    small = list(range(0x1EA1, 0x1EFB, 2)) + [int(x, 16) for x in last.split(",")]
    if len(table) != 2 * len(small):
        raise SystemExit("letters.h: %d bytes for %d letters" % (len(table), len(small)))
    out = []
    for i, u in enumerate(small):
        c, sign = table[2 * i], table[2 * i + 1]
        capital = 0x0B if c == 0x0C else c - 32
        out += [(chr(u), c, sign), (chr(u - 1), capital, sign)]
    return out
