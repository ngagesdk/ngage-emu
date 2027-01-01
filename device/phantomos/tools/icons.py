"""Makes ngicons.h out of Lucide's icons: icons.py <directory>. 24 x 24, four
bits a pixel for how much of it is covered, the left one in the high bits.
Knows what these files use: lines, circles, ellipses, rectangles and paths, all drawn
with a round pen two units wide."""
import math
import os
import re
import sys
import xml.etree.ElementTree as ET

N, FINE = 24, 4  # pixels; parts of one that are tested, each way


def arc(x1, y1, rx, ry, turn, large, sweep, x2, y2):
    """Points on an elliptical arc (SVG 1.1, F.6)"""
    if (x1, y1) == (x2, y2):
        return []
    c, s = math.cos(math.radians(turn)), math.sin(math.radians(turn))
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    x, y = c * dx + s * dy, c * dy - s * dx
    k = x * x / rx / rx + y * y / ry / ry
    if k > 1:
        rx, ry, k = rx * math.sqrt(k), ry * math.sqrt(k), 1
    f = math.sqrt(max(0, 1 / k - 1)) * (1 if large != sweep else -1)
    cx, cy = f * rx * y / ry, -f * ry * x / rx
    a = math.atan2((y - cy) / ry, (x - cx) / rx)
    d = math.atan2((-y - cy) / ry, (-x - cx) / rx) - a
    if sweep and d < 0:
        d += 2 * math.pi
    elif not sweep and d > 0:
        d -= 2 * math.pi
    n = max(2, int(abs(d) * max(rx, ry) * 2))
    out = []
    for i in range(1, n + 1):
        px, py = cx + rx * math.cos(a + d * i / n), cy + ry * math.sin(a + d * i / n)
        out.append((c * px - s * py + (x1 + x2) / 2, s * px + c * py + (y1 + y2) / 2))
    return out


def bezier(p):
    out = []
    for i in range(1, 17):
        q, t = p, i / 16
        while len(q) > 1:
            q = [((1 - t) * a[0] + t * b[0], (1 - t) * a[1] + t * b[1]) for a, b in zip(q, q[1:])]
        out.append(q[0])
    return out


def path(d):
    """The path's lines, as lists of points"""
    count = {"M": 2, "L": 2, "H": 1, "V": 1, "C": 6, "S": 4, "Q": 4, "T": 2, "A": 7, "Z": 0}
    lines, x, y, last, i = [], 0.0, 0.0, None, 0
    while True:
        m = re.compile(r"[\s,]*([a-zA-Z])?").match(d, i)
        i = m.end()
        if m[1]:
            cmd = m[1]
        elif not d[i:].strip():
            return lines
        elif cmd in "Mm":  # more points after a move are lines
            cmd = "L" if cmd == "M" else "l"
        up, v = cmd.upper(), []
        for k in range(count[up]):
            flag = up == "A" and k in (3, 4)
            m = re.compile(r"[\s,]*(%s)" % ("[01]" if flag else r"[-+]?(?:\d+\.?\d*|\.\d+)(?:e[-+]?\d+)?")).match(d, i)
            v.append(float(m[1]))
            i = m.end()
        ox, oy = (0, 0) if cmd == up else (x, y)
        if up == "Z":
            lines[-1].append(lines[-1][0])
            x, y = lines[-1][0]
        elif up == "M":
            x, y = ox + v[0], oy + v[1]
            lines.append([(x, y)])
        elif up in "HV":
            x, y = (ox + v[0], y) if up == "H" else (x, oy + v[0])
            lines[-1].append((x, y))
        elif up == "A":
            p = ox + v[5], oy + v[6]
            lines[-1] += arc(x, y, v[0], v[1], v[2], v[3] != 0, v[4] != 0, *p)
            x, y = p
        else:
            p = [(ox + v[k], oy + v[k + 1]) for k in range(0, len(v), 2)]
            if up in "ST":  # the control point is the last one's mirror image
                same = last and last[0] in ("CS" if up == "S" else "QT")
                p.insert(0, (2 * x - last[1][0], 2 * y - last[1][1]) if same else (x, y))
            if up != "L":
                last = up, p[-2]
            lines[-1] += p if up == "L" else bezier([(x, y)] + p)
            x, y = p[-1]
        if up not in "CSQT":
            last = None


def shapes(root):
    for e in root.iter():
        tag, a = e.tag.split("}")[-1], lambda k: float(e.get(k, 0))
        if tag == "path":
            yield from path(e.get("d"))
        elif tag == "line":
            yield [(a("x1"), a("y1")), (a("x2"), a("y2"))]
        elif tag == "circle":
            x, y, r = a("cx"), a("cy"), a("r")
            yield from path("M%f %fA%f %f 0 1 1 %f %fA%f %f 0 1 1 %f %fZ" % (x - r, y, r, r, x + r, y, r, r, x - r, y))
        elif tag == "ellipse":
            x, y, r, q = a("cx"), a("cy"), a("rx"), a("ry")
            yield from path("M%f %fA%f %f 0 1 1 %f %fA%f %f 0 1 1 %f %fZ" % (x - r, y, r, q, x + r, y, r, q, x - r, y))
        elif tag in ("polyline", "polygon"):
            yield from path("M" + e.get("points") + ("Z" if tag == "polygon" else ""))
        elif tag == "rect":
            x, y, w, h, r = a("x"), a("y"), a("width"), a("height"), a("rx")
            yield from path("M%f %fh%fa%f %f 0 0 1 %f %fv%fa%f %f 0 0 1 %f %fh%fa%f %f 0 0 1 %f %fv%fa%f %f 0 0 1 %f %fz" % (
                x + r, y, w - 2 * r, r, r, r, r, h - 2 * r, r, r, -r, r, 2 * r - w, r, r, -r, -r, 2 * r - h, r, r, r, -r)
                if r else "M%f %fh%fv%fh%fz" % (x, y, w, h, -w))
        elif tag != "svg":
            sys.exit("icons.py: what is <%s>?" % tag)


def near(x, y, a, b):
    """Whether the pen covers this point on its way from a to b"""
    dx, dy = b[0] - a[0], b[1] - a[1]
    n = dx * dx + dy * dy
    t = max(0, min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / n)) if n else 0
    return (x - a[0] - t * dx) ** 2 + (y - a[1] - t * dy) ** 2 <= 1


def pixels(file):
    """The icon's 288 bytes"""
    segments = [s for l in shapes(ET.parse(file).getroot()) for s in zip(l, l[1:])]
    out = []
    for y in range(N):
        for x in range(N):
            close = [s for s in segments if min(s[0][0], s[1][0]) < x + 2 and max(s[0][0], s[1][0]) > x - 1
                     and min(s[0][1], s[1][1]) < y + 2 and max(s[0][1], s[1][1]) > y - 1]
            n = sum(any(near(x + (i + .5) / FINE, y + (j + .5) / FINE, *s) for s in close)
                    for i in range(FINE) for j in range(FINE)) if close else 0
            out.append((n * 15 + 8) // 16)
    return bytes(out[i] << 4 | out[i + 1] for i in range(0, N * N, 2))


if __name__ == "__main__":
    print("/* Out of Lucide's icons, see icons/LICENSE. */")
    for name in sorted(os.listdir(sys.argv[1])):
        if name.endswith(".svg"):
            print("static const unsigned char ng_icon_%s[] = { %s };" % (name[:-4].replace("-", "_"), ", ".join(
                "0x%02X" % b for b in pixels(os.path.join(sys.argv[1], name)))))
