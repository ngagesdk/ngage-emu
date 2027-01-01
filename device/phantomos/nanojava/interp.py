"""Nano-Java's interpreter, faster: interp.py src/vm/interp.c changes the file.

Each instruction ends with its own jump to the next one's code, where there was one switch
for all, which first looks whether the instruction is a valid one. The short forms that have
the number of a variable in the instruction get code of their own. build.sh calls this."""
import re
import sys

path = sys.argv[1]
with open(path, encoding="utf-8", newline="") as f:
    text = f.read().replace("\r", "")


def once(old, new):
    global text
    if text.count(old) != 1:
        sys.exit("%s: not once in it: %s" % (path, old))
    text = text.replace(old, new)


def each(old, form, first, count):
    """One line for several instructions: a line for each"""
    once(old, "\n".join("        case 0x%02x: %s" % (first + n, form.replace("#", str(n))) for n in range(count)) + "\n")


each("        case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x08:\n"
     "            PUSH_I(*pc - 0x03); pc++; break;                        /* iconst_<n> */\n", "PUSH_I(# - 1); pc++; break;", 0x02, 7)
for load, store in ((0x1a, 0x3b), (0x22, 0x43), (0x2a, 0x4b)):  # int, float, reference
    cases = "        case 0x%02x: case 0x%02x: case 0x%02x: case 0x%02x: "
    each((cases + "*sp++ = lv[*pc - 0x%02x]; pc++; break;\n") % (load, load + 1, load + 2, load + 3, load), "*sp++ = lv[#]; pc++; break;", load, 4)
    each((cases + "lv[*pc - 0x%02x] = *--sp; pc++; break;\n") % (store, store + 1, store + 2, store + 3, store), "lv[#] = *--sp; pc++; break;", store, 4)

once("return; }         goto dispatch; }", "return; }         NEXT; }")
head, start, rest = text.partition("        switch (*pc) {\n")
body, end, tail = rest.partition("\n        default:\n")
if not start or not end:
    sys.exit("%s: its switch is not there" % path)
codes, lines = [], []
for line in body.split("\n"):
    if re.match(r" {8}case 0x", line):
        here = re.findall(r"case 0x([0-9a-f]{2}):", line)
        codes += here
        line = "        " + " ".join("op_%s:" % c for c in here) + " " + line.lstrip()
        line = re.sub(r" break;( \})?( */\*.*\*/)?$", r" NEXT;\1\2", line)
    elif re.match(r" {12}(?!case |default)(.* )?break;( *\}| */\*.*\*/)?$", line) and not re.match(r" {13}", line):
        line = re.sub(r"break;", "NEXT;", line)
    lines.append(line)
if len(codes) != 201 or len(set(codes)) != 201:
    sys.exit("%s: %d instructions, not 201" % (path, len(codes)))
table = "    static const void *const code_of[256] = {\n        [0 ... 255] = &&op_bad,\n" + "".join("        [0x%s] = &&op_%s,\n" % (c, c) for c in codes) + "    };\n"
text = head + start + "\n".join(lines) + "\n        op_bad: default:\n" + tail
once("    if (t->depth == 0)\n        return;\n    LOAD_FRAME();\n    if (t->exception)", table + "\n    if (t->depth == 0)\n        return;\n    LOAD_FRAME();\n    if (t->exception)")
once("#define LOAD_FRAME() do {", "#define NEXT goto *code_of[*pc]\n#define LOAD_FRAME() do {")
with open(path, "w", encoding="utf-8", newline="") as f:
    f.write(text)
