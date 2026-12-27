"""Makes ngfonts.h out of the kernel's fonts: fonts.py <tree>. The first 128
characters, one byte a line."""
import re
import sys

print("/* From the kernel's lib/fonts, GPL-2.0. */")
for name, h in (("6x10", 10), ("8x16", 16)):
    with open("%s/lib/fonts/font_%s.c" % (sys.argv[1], name)) as f:
        s = f.read()
    s = re.sub(r"/\*.*?\*/", "", s[s.index("}, {"):], flags=re.S)
    b = re.findall(r"0x[0-9a-fA-F]+", s)
    if len(b) != 256 * h:
        sys.exit("font %s: %d bytes" % (name, len(b)))
    print("static const unsigned char ng_font_%s[] = { %s };" % (name, ", ".join(b[:128 * h])))
