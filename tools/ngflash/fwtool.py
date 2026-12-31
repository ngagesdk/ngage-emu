"""fwtool: unpack and repack Nokia NEM-4 (N-Gage) firmware files. info, unpack
and pack take the N-Gage QD's (RH-29) too; extract and build do not.

  py fwtool.py info   nem440.3c1
  py fwtool.py unpack nem440.3c1 mcu
  py fwtool.py unpack nem440.303 ppm
  (edit mcu\\area_*.bin, ppm\\area_*.bin)
  py fwtool.py pack   mcu nem440.3c1 --with ppm
  py fwtool.py pack   ppm nem440.303 --with mcu

Drive Z: as files (see fwrom.py and README.md):

  py fwtool.py extract nem440.3c1 nem440.303 work
  (replace, delete or add files in work\\Z)
  py fwtool.py build work out

After changing the MCU file's contents, repack and flash BOTH files: the
phone keeps the language pack's copy of flash sector 0, and that copy holds
the MD5 of the main image too.

unpack writes the file's header fields and block layout to manifest.json and
the flash contents of each programmed area (the header's C8 ranges) to
area_<address>.bin, as the phone holds them: the MCU file's coded DSP area
(flash 0xA000-0x2B2FFF) is decoded for V4.03 (nem440), so the files show what
ends up in flash. The Bluetooth module firmware (block 0x25) goes to bt.bin.

pack rebuilds the file with the original block layout and fixes everything
that is known to be checked:

  - each 0x14 block's header and data checksums;
  - the coded area is coded again;
  - the bootstrap's ROM check: the MD5 table in flash sector 0 at 0x8F00
    (start, end, MD5 for the language pack and for the main image). A file
    holds sector 0, but the MD5s cover both files, so give the other half
    with --with (the PPM's sector 0 is the one the phone keeps).

Not known yet, so left as they are, with a warning when the contents changed:
  - D3, 64 bytes per file that UFS sends as message 17 before erasing. Unknown
    whether the algorithm checks it against the data.
  - the Symbian ROM header's iCheckSum at 0xA8 (its formula is not the plain
    word sum); nothing found so far reads it.
  - the 0x25 Bluetooth block's header checksum: pack refuses a changed bt.bin.

Unchanged input packs back byte for byte (checked for every NEM-4 file).
Try a changed image in the emulator before flashing a phone.
"""

import argparse
import hashlib
import json
import os
import sys

# ------------------------------------------------------------ file format


class FwError(Exception):
    pass


def parse(data):
    """Returns (file type, [(tag, bytes)], [items]) for an A0/A1/A2 file.
    Items in file order: ("14", addr, data) and ("25", header15, [chunks]);
    in the RH-29's MCU file, instead of the latter, ("21", header6) and one
    ("20", chunk) at a time between the 0x14 blocks."""
    if len(data) < 9:
        raise FwError("file too short")
    ftype = data[0]
    hlen = int.from_bytes(data[1:5], "big")
    n = int.from_bytes(data[5:9], "big")
    p = 9
    fields = []
    for _ in range(n):
        tag, ln = data[p], data[p + 1]
        fields.append((tag, data[p + 2 : p + 2 + ln]))
        p += 2 + ln
    if p != 5 + hlen:
        raise FwError("header length mismatch")
    items = []
    while p < len(data):
        t = data[p]
        if t == 0x14:
            hdr = data[p : p + 10]
            ln = int.from_bytes(hdr[6:9], "big")
            body = data[p + 10 : p + 10 + ln]
            if (0xFF - sum(hdr[1:9])) & 0xFF != hdr[9] or (-sum(body)) & 0xFF != hdr[5]:
                raise FwError("checksum error in block at file offset 0x%x" % p)
            items.append(("14", int.from_bytes(hdr[1:5], "big"), body))
            p += 10 + ln
        elif t == 0x25:
            hdr = data[p : p + 15]
            p += 15
            chunks = []
            while p < len(data) and data[p] == 0x20:
                ln = int.from_bytes(data[p + 1 : p + 5], "big")
                if (0xFF - sum(data[p + 1 : p + 5])) & 0xFF != data[p + 5]:
                    raise FwError("checksum error in 0x20 chunk at file offset 0x%x" % p)
                chunks.append(data[p + 6 : p + 6 + ln])
                p += 6 + ln
            items.append(("25", hdr, chunks))
        elif t in (0x20, 0x21):
            ln = int.from_bytes(data[p + 1 : p + 5], "big")
            if (0xFF - sum(data[p + 1 : p + 5])) & 0xFF != data[p + 5]:
                raise FwError("checksum error in block at file offset 0x%x" % p)
            if t == 0x21:
                items.append(("21", data[p : p + 6]))
                p += 6
            else:
                items.append(("20", data[p + 6 : p + 6 + ln]))
                p += 6 + ln
        else:
            raise FwError("unknown block type %02x at file offset 0x%x" % (t, p))
    return ftype, fields, items


def _chunk(c):
    ln = len(c).to_bytes(4, "big")
    return bytes([0x20]) + ln + bytes([(0xFF - sum(ln)) & 0xFF]) + c


def build(ftype, fields, items):
    hdr = len(fields).to_bytes(4, "big") + b"".join(bytes([t, len(v)]) + v for t, v in fields)
    out = bytearray([ftype]) + len(hdr).to_bytes(4, "big") + hdr
    for it in items:
        if it[0] == "14":
            _, addr, body = it
            h = bytearray([0x14]) + addr.to_bytes(4, "big") + bytes([(-sum(body)) & 0xFF]) + len(body).to_bytes(3, "big")
            h.append((0xFF - sum(h[1:9])) & 0xFF)
            out += h + body
        elif it[0] == "21":
            out += it[1]
        elif it[0] == "20":
            out += _chunk(it[1])
        else:
            _, h25, chunks = it
            out += h25
            for c in chunks:
                out += _chunk(c)
    return bytes(out)


def areas_of(fields):
    for tag, v in fields:
        if tag == 0xC8:
            return [(int.from_bytes(v[i : i + 4], "big"), int.from_bytes(v[i + 4 : i + 8], "big")) for i in range(0, len(v), 8)]
    raise FwError("no C8 field (programmed areas)")


# ------------------------------------------------------ the coded DSP area
# [DEV] V4.03's MCU file holds flash 0xA000-0x2B2FFF coded, a phone holds it
# plain: each 16-bit word w at byte address a is stored as L(w) ^ Q(a >> 1).
# Tables from the emulator (src/core/nokiafw.c), found by comparing the file
# with a phone's flash; the bootstrap's MD5 over the decoded area matches.
# [FILE] The coding depends on the address alone: V4.33 (nem433.0c1) and
# V3.47 (nem434.7c5) decode with the same tables, up to the end their own
# header names, and their main MD5s then match. [DEV] A V3.46 phone's flash
# holds the area coded the same way (docs/HARDWARE.md, step 9).

# Sector 0 at 0x174: start, end, key id, two key words. The key words differ
# between versions and between MCU files and language packs; the coding
# does not. The end does: 0x2B3000 in V4.03, 0x2B2000 in V4.33, 0x2B1000 in
# V3.47.
CODED_START, CODED_END = 0xA000, 0x2B3000  # CODED_END: the latest end known
CODED_KEY_IDS = (0x11C4, 0x0BC4)  # MCU files, language packs


def coded_end(sector0):
    """The coded area's end from sector 0's header at 0x174, or None if the
    header is not one this coding is known for."""
    if len(sector0) < 0x188:
        return None
    start, end, key = (int.from_bytes(sector0[o : o + 4], "little") for o in (0x174, 0x178, 0x17C))
    if start != CODED_START or not CODED_START < end <= CODED_END or end & 0xFFF or key not in CODED_KEY_IDS:
        return None
    return end

_LINV = (0x0401, 0x0012, 0x2004, 0x8008, 0x0010, 0x00A0, 0x0144, 0x0080, 0x0109, 0x0202, 0x4400, 0x0840, 0x1000, 0x2200, 0x5000, 0x8020)
_CONST = 0x6F33
_LIN = (0xE16C, 0x270B, 0xA21E, 0x0212, 0x3216, 0x775F, 0xAB4F, 0xBB5E, 0xA3BF, 0xA2A6, 0xFF6F, 0xD5ED, 0xA3BF, 0xFFEF, 0x1212, 0x0080, 0x5401, 0x77F7, 0xFDED, 0xA2B6, 0xD509)
_QUAD = {(1, 4): 0x0080, (2, 5): 0x1000, (2, 7): 0x00A0, (2, 12): 0x0012, (3, 9): 0x5401, (3, 14): 0xA5ED,
         (4, 10): 0x5400, (4, 12): 0x2216, (4, 13): 0x80A8, (5, 9): 0x80A0, (5, 10): 0x2212, (5, 11): 0xF7FF,
         (5, 15): 0x5000, (6, 10): 0x0010, (6, 12): 0x5400, (6, 15): 0xD5A9, (6, 17): 0x00A0, (7, 14): 0x1000,
         (7, 15): 0x0212, (7, 16): 0x5401, (8, 9): 0x2216, (8, 12): 0xD5A9, (8, 16): 0x0012, (9, 13): 0x0010,
         (10, 11): 0x80A8, (10, 15): 0x0080, (11, 16): 0x80A0}


def _invert(cols):
    """Inverse of a 16x16 GF(2) matrix given by its columns."""
    rows = [[(cols[j] >> i) & 1 for j in range(16)] + [int(k == i) for k in range(16)] for i in range(16)]
    for c in range(16):
        p = next(i for i in range(c, 16) if rows[i][c])
        rows[c], rows[p] = rows[p], rows[c]
        for i in range(16):
            if i != c and rows[i][c]:
                rows[i] = [x ^ y for x, y in zip(rows[i], rows[c])]
    return tuple(sum(rows[i][16 + j] << i for i in range(16)) for j in range(16))


_LFWD = _invert(_LINV)


def _table(cols):
    """Byte-wise lookup for a linear map: (low byte table, high byte table)."""
    lo, hi = [0] * 256, [0] * 256
    for b in range(256):
        for j in range(8):
            if (b >> j) & 1:
                lo[b] ^= cols[j]
                hi[b] ^= cols[8 + j]
    return lo, hi


def _masks(end=CODED_END):
    """Q(h) for every halfword address in the coded area."""
    try:
        import numpy as np
    except ImportError:
        np = None
    h0, h1 = CODED_START >> 1, end >> 1
    if np is not None:
        h = np.arange(h0, h1, dtype=np.uint32)
        v = np.full(h.shape, _CONST, dtype=np.uint16)
        bits = [((h >> i) & 1).astype(bool) for i in range(21)]
        for i in range(21):
            v[bits[i]] ^= _LIN[i]
        for (i, j), q in _QUAD.items():
            v[bits[i] & bits[j]] ^= q
        return v.tolist()
    out = []
    for h in range(h0, h1):
        v = _CONST
        for i in range(21):
            if (h >> i) & 1:
                v ^= _LIN[i]
        for (i, j), q in _QUAD.items():
            if (h >> i) & 1 and (h >> j) & 1:
                v ^= q
        out.append(v)
    return out


def _code(flash, base, decode, end=CODED_END):
    """Decode (or encode) the coded area, up to end, inside flash (a
    bytearray whose byte 0 is flash address base)."""
    lo, hi = _table(_LINV if decode else _LFWD)
    m = _masks(end)
    o = CODED_START - base
    for k in range(len(m)):
        p = o + 2 * k
        w = flash[p] | (flash[p + 1] << 8)
        if decode:
            w ^= m[k]
            v = lo[w & 0xFF] ^ hi[w >> 8]
        else:
            v = (lo[w & 0xFF] ^ hi[w >> 8]) ^ m[k]
        flash[p] = v & 0xFF
        flash[p + 1] = v >> 8


def code_areas(flash, decode):
    """Decode (or encode) in place the part of the coded area that the file
    holds: sector 0 from 0xA000 (MCU file and language packs) and, in the MCU
    file, 0x10000 up to the end its header names. Returns True if the file
    has a coded area this coding is known for."""
    lo_area, hi_area = flash.get(0), flash.get(0x10000)
    end = coded_end(lo_area) if lo_area is not None and len(lo_area) == 0x10000 else None
    if end is None:
        return False
    buf = bytearray(b"\xff" * end)
    buf[:0x10000] = lo_area
    if hi_area is not None:
        buf[0x10000:end] = hi_area[: end - 0x10000]
    _code(buf, 0, decode, end)
    lo_area[:] = buf[:0x10000]
    if hi_area is not None:
        hi_area[: end - 0x10000] = buf[0x10000:]
    return True


# ------------------------------------------------------------ the ROM check
# [ROM] The bootstrap (0x356C) checks MD5s from the table at flash 0x8F00:
# entries of { u32 start, u32 end (inclusive), MD5 } in ROM addresses,
# 0x8F00 the language pack, 0x8F18 the main image. ROM 0x50000000 is flash
# 0-7 MB, then 0x02000000-0x023FFFFF, then 0x04000000 on; the language pack
# at 0x51230000 is flash 0x04730000-0x047FFFFF followed by 0x00700000 on.

MD5_TABLE = (0x8F00, 0x8F18)


# [ROM] The RH-29 (table at 0x744): flash 0-15 MB, then 0x02000000 on; the
# language pack is flash 0x02330000-0x023FFFFF followed by 0x00F00000 on.


def is_rh29(fields):
    """1081 among the ASIC IDs in D4: an N-Gage QD's file."""
    return any(t == 0xD4 and b"\x10\x81" in (v[i : i + 2] for i in range(0, len(v), 2)) for t, v in fields)


def rom_bytes(get, start, end, rh29=False):
    """ROM addresses start..end (inclusive) as flash bytes via get(addr, n)."""
    if rh29 and start >= 0x51230000:
        pieces = [(0x02330000, 0xD0000), (0x00F00000, 0xF0000)]
        off = start - 0x51230000
    elif rh29:
        pieces = [(0x00000000, 0xF00000), (0x02000000, 0x330000)]
        off = start - 0x50000000
    elif start >= 0x51230000:
        pieces = [(0x04730000, 0xD0000), (0x00700000, 0x100000)]
        off = start - 0x51230000
    else:
        pieces = [(0x00000000, 0x700000), (0x02000000, 0x400000), (0x04000000, 0x800000)]
        off = start - 0x50000000
    n = end - start + 1
    out = bytearray()
    for base, size in pieces:
        if off >= size:
            off -= size
            continue
        take = min(size - off, n - len(out))
        out += get(base + off, take)
        off = 0
        if len(out) == n:
            break
    return bytes(out)


# ---------------------------------------------------------------- commands


def area_name(a):
    return "area_%08X.bin" % a


def flash_view(dirs):
    """Combined flash from unpacked folders (later ones win where they
    overlap, as when flashing). Returns get(addr, n) or raises KeyError."""
    pieces = []
    for d in dirs:
        man = json.load(open(os.path.join(d, "manifest.json")))
        for a, e in man["areas"]:
            pieces.append((a, e, open(os.path.join(d, area_name(a)), "rb").read()))

    def get(addr, n):
        out = bytearray()
        while len(out) < n:
            x = addr + len(out)
            for a, e, data in reversed(pieces):
                if a <= x <= e:
                    take = min(e + 1 - x, n - len(out))
                    out += data[x - a : x - a + take]
                    break
            else:
                raise KeyError(x)
        return bytes(out)

    return get


def cmd_info(args):
    data = open(args.file, "rb").read()
    ftype, fields, items = parse(data)
    print("type %02X, %d header fields, %d blocks" % (ftype, len(fields), len(items)))
    for t, v in fields:
        t0 = v.rstrip(b"\x00")
        txt = '"%s"' % t0.decode("ascii") if t0 and all(32 <= b < 127 for b in t0) else v.hex()
        print("  %02X %s" % (t, txt))
    for a, e in areas_of(fields):
        print("  area 0x%08X-0x%08X" % (a, e))
    bt = [it for it in items if it[0] == "25"]
    if bt:
        print("  Bluetooth firmware (block 25): %d bytes" % sum(len(c) for c in bt[0][2]))
    chunks = [it[1] for it in items if it[0] == "20"]
    if chunks:
        print("  Bluetooth firmware (block 21): %d bytes" % sum(len(c) for c in chunks))


def cmd_unpack(args):
    data = open(args.file, "rb").read()
    ftype, fields, items = parse(data)
    os.makedirs(args.dir, exist_ok=True)
    # An area runs to its C8 end or to the end of its last block, whichever
    # is later (some language packs end C8 one byte before their last block).
    areas = []
    for a, e in areas_of(fields):
        for it in items:
            if it[0] == "14" and a <= it[1] <= e:
                e = max(e, it[1] + len(it[2]) - 1)
        areas.append((a, e))
    flash = {a: bytearray(b"\xff" * (e - a + 1)) for a, e in areas}
    layout = []
    for it in items:
        if it[0] == "14":
            _, addr, body = it
            for a, e in areas:
                if a <= addr and addr + len(body) - 1 <= e:
                    flash[a][addr - a : addr - a + len(body)] = body
                    break
            else:
                raise FwError("block at 0x%08X lies outside the C8 areas" % addr)
            layout.append(["14", addr, len(body)])
        elif it[0] == "21":
            layout.append(["21", it[1].hex()])
        elif it[0] == "20":
            layout.append(["20", len(it[1])])
        else:
            _, h25, chunks = it
            open(os.path.join(args.dir, "bt.bin"), "wb").write(b"".join(chunks))
            layout.append(["25", h25.hex(), [len(c) for c in chunks]])
    chunks = [it[1] for it in items if it[0] == "20"]
    if chunks:
        open(os.path.join(args.dir, "bt.bin"), "wb").write(b"".join(chunks))
    decoded = not args.raw and code_areas(flash, decode=True)
    # A coded area this tool cannot decode (a header it does not know) leaves the
    # ROM check MD5s impossible to recompute.
    unknown_coding = not decoded and 0 in flash and bytes(flash[0][0x174:0x178]) not in (b"", b"\xff\xff\xff\xff")
    for a in flash:
        open(os.path.join(args.dir, area_name(a)), "wb").write(flash[a])
    man = {
        "source": os.path.basename(args.file),
        "type": ftype,
        "fields": [[t, v.hex()] for t, v in fields],
        "areas": areas,
        "coded_area_decoded": decoded,
        "coded_area_unknown": unknown_coding,
        "layout": layout,
        "md5": {area_name(a): hashlib.md5(flash[a]).hexdigest() for a in flash},
        "bt_md5": hashlib.md5(open(os.path.join(args.dir, "bt.bin"), "rb").read()).hexdigest() if any(x[0] in ("20", "25") for x in layout) else None,
    }
    json.dump(man, open(os.path.join(args.dir, "manifest.json"), "w"), indent=1)
    print("unpacked %s to %s: %d areas%s%s" % (args.file, args.dir, len(areas), ", coded DSP area decoded" if decoded else "", ", Bluetooth firmware in bt.bin" if man["bt_md5"] else ""))


def cmd_pack(args):
    man = json.load(open(os.path.join(args.dir, "manifest.json")))
    fields = [(t, bytes.fromhex(v)) for t, v in man["fields"]]
    areas = [tuple(x) for x in man["areas"]]
    flash = {}
    changed = []
    for a, e in areas:
        b = bytearray(open(os.path.join(args.dir, area_name(a)), "rb").read())
        if len(b) != e - a + 1:
            raise FwError("%s must stay %d bytes long" % (area_name(a), e - a + 1))
        if hashlib.md5(b).hexdigest() != man["md5"][area_name(a)]:
            changed.append(area_name(a))
        flash[a] = b
    # Bytes outside the blocks are never written to the phone.
    covered = {a: bytearray(len(flash[a])) for a in flash}
    for it in man["layout"]:
        if it[0] == "14":
            for a, e in areas:
                if a <= it[1] <= e:
                    covered[a][it[1] - a : it[1] - a + it[2]] = b"\x01" * it[2]
    for a in flash:
        stray = sum(1 for i in range(len(flash[a])) if not covered[a][i] and flash[a][i] != 0xFF) if area_name(a) in changed else 0
        if stray:
            print("warning: %d changed bytes in %s lie outside the file's blocks and are not flashed" % (stray, area_name(a)))
    # ROM check MD5s, in this file's sector 0, over this file and --with.
    view = list(args.with_dirs or []) + [args.dir]
    unknown = [d for d in view if json.load(open(os.path.join(d, "manifest.json"))).get("coded_area_unknown")]
    if unknown:
        if changed:
            print("warning: ROM check MD5s not updated: the coded DSP area of %s uses a key this tool does not know" % ", ".join(unknown))
    elif 0 in flash and len(flash[0]) > 0x8F30:
        get = flash_view(view)
        for at in MD5_TABLE:
            ent = flash[0][at : at + 24]
            start, end = int.from_bytes(ent[0:4], "little"), int.from_bytes(ent[4:8], "little")
            if start == 0xFFFFFFFF:
                continue
            try:
                md5 = hashlib.md5(rom_bytes(get, start, end, is_rh29(fields))).digest()
            except KeyError as e:
                if changed:
                        print("warning: MD5 at 0x%X (ROM 0x%08X-0x%08X) not updated: flash 0x%08X not in this file or --with" % (at, start, end, e.args[0]))
                continue
            if md5 != bytes(ent[8:24]):
                print("ROM check: MD5 at 0x%X (ROM 0x%08X-0x%08X) updated" % (at, start, end))
                changed.append("ROM check MD5 at 0x%X" % at)
                flash[0][at + 8 : at + 24] = md5
    if man["coded_area_decoded"] and not code_areas(flash, decode=False):
        raise FwError("the coded area's header in sector 0 (0x174) was changed; it must stay as it was")
    items = []
    bt, bt_at = b"", 0
    if man["bt_md5"]:
        bt = open(os.path.join(args.dir, "bt.bin"), "rb").read()
        if hashlib.md5(bt).hexdigest() != man["bt_md5"]:
            raise FwError("bt.bin changed: the Bluetooth block's checksum is not known yet, so it cannot be repacked")
    for it in man["layout"]:
        if it[0] == "14":
            addr, ln = it[1], it[2]
            for a, e in areas:
                if a <= addr <= e:
                    items.append(("14", addr, bytes(flash[a][addr - a : addr - a + ln])))
                    break
        elif it[0] == "21":
            items.append(("21", bytes.fromhex(it[1])))
        elif it[0] == "20":
            items.append(("20", bt[bt_at : bt_at + it[1]]))
            bt_at += it[1]
        else:
            chunks, p = [], 0
            for n in it[2]:
                chunks.append(bt[p : p + n])
                p += n
            items.append(("25", bytes.fromhex(it[1]), chunks))
    out = build(man["type"], fields, items)
    open(args.out, "wb").write(out)
    print("packed %s (%d bytes)" % (args.out, len(out)))
    if changed:
        print("changed: %s" % ", ".join(changed))
        print("note: D3 (64 bytes, sent before erasing) and the ROM header checksum at 0xA8 are kept as they were;")
        print("      whether the phone checks them against changed contents is not known yet. Test in the emulator first.")


def cmd_extract(args):
    import fwrom

    work = args.work
    os.makedirs(work, exist_ok=True)
    halves = {}
    for f in (args.mcu, args.ppm):
        d = os.path.join(work, "_unpacked", os.path.basename(f))
        cmd_unpack(argparse.Namespace(file=f, dir=d, raw=False))
        man = json.load(open(os.path.join(d, "manifest.json")))
        halves["mcu" if any(a == 0x10000 for a, e in man["areas"]) else "ppm"] = d
    if set(halves) != {"mcu", "ppm"}:
        raise FwError("give the MCU file (.3c1, .0c1) and one language pack (.3xx, .0xx)")
    json.dump(halves, open(os.path.join(work, "_unpacked", "halves.json"), "w"))
    zdir = os.path.join(work, "Z")
    if os.path.exists(zdir) and os.listdir(zdir):
        raise FwError("%s is not empty; extract into a new folder" % zdir)
    try:
        rom, listing = fwrom.extract(halves["mcu"], halves["ppm"], zdir, os.path.join(work, "_unpacked", fwrom.LIST))
    except fwrom.RomError as e:
        raise FwError(str(e))
    nf = sum(1 for v in listing.values() if not v.get("dir"))
    nx = sum(1 for v in listing.values() if v.get("xip"))
    print("drive Z: written to %s: %d files (%d of them executables), %d folders" % (zdir, nf, nx, len(listing) - nf))
    for d in halves.values():
        if json.load(open(os.path.join(d, "manifest.json"))).get("coded_area_unknown"):
            print("note: this firmware's coded area uses a key fwtool does not know; build cannot fix its ROM check")


def cmd_build(args):
    import shutil
    import tempfile

    import fwrom

    work = args.work
    halves = json.load(open(os.path.join(work, "_unpacked", "halves.json")))
    for d in halves.values():
        if json.load(open(os.path.join(d, "manifest.json"))).get("coded_area_unknown"):
            raise FwError("this firmware's coded area uses a key fwtool does not know, so the ROM check cannot be fixed (V3.47, V4.03 and V4.33 work)")
    os.makedirs(args.out, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="fwtool-")
    try:
        mcu = shutil.copytree(halves["mcu"], os.path.join(tmp, "mcu"))
        ppm = shutil.copytree(halves["ppm"], os.path.join(tmp, "ppm"))
        try:
            changes = fwrom.apply_changes(mcu, ppm, os.path.join(work, "Z"), os.path.join(work, "_unpacked", fwrom.LIST))
        except fwrom.RomError as e:
            raise FwError(str(e))
        for c in changes:
            print(c)
        if not changes:
            print("Z: is unchanged")
        for d, other in ((mcu, ppm), (ppm, mcu)):
            src = json.load(open(os.path.join(d, "manifest.json")))["source"]
            cmd_pack(argparse.Namespace(dir=d, out=os.path.join(args.out, src), with_dirs=[other]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("flash both files together (ngflash.py flash --dir %s ...)" % args.out)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    i = sub.add_parser("info", help="show a firmware file's header and areas")
    i.add_argument("file")
    u = sub.add_parser("unpack", help="unpack a firmware file into a folder")
    u.add_argument("file")
    u.add_argument("dir")
    u.add_argument("--raw", action="store_true", help="leave the coded DSP area coded")
    k = sub.add_parser("pack", help="pack a folder back into a flashable firmware file")
    k.add_argument("dir")
    k.add_argument("out")
    k.add_argument("--with", dest="with_dirs", action="append", help="the other unpacked file (MCU or PPM), for the ROM check MD5s")
    x = sub.add_parser("extract", help="unpack an MCU file and a language pack and write drive Z: as a folder")
    x.add_argument("mcu")
    x.add_argument("ppm")
    x.add_argument("work")
    b = sub.add_parser("build", help="build flashable files from an extracted folder after editing its Z folder")
    b.add_argument("work")
    b.add_argument("out")
    args = p.parse_args()
    try:
        {"info": cmd_info, "unpack": cmd_unpack, "pack": cmd_pack, "extract": cmd_extract, "build": cmd_build}[args.cmd](args)
    except (FwError, OSError) as e:
        print("ERROR:", e)
        sys.exit(1)


if __name__ == "__main__":
    main()
