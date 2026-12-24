"""fwrom: the Symbian ROM file system (drive Z:) inside unpacked NEM-4 firmware.

Used by fwtool.py (extract / build). Works on the folders that "fwtool.py
unpack" writes for the MCU file and the language pack (PPM).

What the firmware holds [ROM, read from nem440.3c1 + nem440.303]:

  - The main ROM (MCU file) at 0x50000000, an EKA1 TRomHeader in flash
    sector 0: 0x94 iRomRootDirectoryList. Its directory tree lists the
    main ROM's own files only.
  - The language pack (PPM) at 0x51230000, an extension ROM header:
    0x00 version, 0x04 time, 0x0C base, 0x10 size, 0x14 root directory list,
    0x18 its checksum, then the kernel ROM's version, time (0x20) and
    iCheckSum (0x28), which must match the main ROM's. Its directory tree is
    a full one: every main ROM file plus the language and variant files
    (resources .r03/.r05, ini, ringing tones). That is the tree we edit.

  Root directory list: TInt count, then { u32 hardware variant, u32 TRomDir }.
  TRomDir: TInt size (bytes of entries), then TRomEntry entries, each 4-byte
  aligned: u32 size, u32 address, u8 attributes (0x10 directory), u8 name
  length, UTF-16 name. A directory entry's address is its TRomDir.

  Executables (exe, dll, app, ...) are XIP images: a TRomImageHeader (UID1
  0x1000007A or 0x10000079) followed by code linked to its ROM address, with
  imports bound to other ROM files. They can be extracted and deleted, but
  not replaced or added (that needs a ROM linker, not written yet).

ROM addresses to flash [ROM]: 0x50000000 + o is flash o for o < 7 MB, then
0x02000000 (4 MB), then 0x04000000 (to 0x047FFFFF, which is where the
language pack starts at 0x51230000), then 0x00700000 on (language pack tail).

Space for new and grown files: flash 0x04xxxxxx between the end of the MCU
file's last area (0x046B4FFF in V4.03) and the language pack (0x04730000) is
not used by any NEM-4 file, about 490 KB. It is ROM 0x511B5000-0x5122FFFF,
inside the range the phone maps (the language pack after it is read from
there). build extends the MCU file's last area to cover what it uses there.
[HYP] that the bootstrap maps that hole like the rest; tested in the
emulator only so far.
"""

import hashlib
import json
import os
import struct

ROM_BASE = 0x50000000
EXT_BASE = 0x51230000
LANG_TAIL = 0x51300000
ROM_END = 0x51360000
XIP_UIDS = (0x1000007A, 0x10000079)
ATT_DIR = 0x10


class RomError(Exception):
    pass


def rom2flash(a):
    o = a - ROM_BASE
    if 0 <= o < 0x700000:
        return o
    if o < 0xB00000:
        return 0x02000000 + o - 0x700000
    if o < 0x1300000:
        return 0x04000000 + o - 0xB00000
    if o < ROM_END - ROM_BASE:
        return 0x00700000 + o - 0x1300000
    raise RomError("ROM address 0x%08X is outside the flash" % a)


def flash2rom(f):
    if f < 0x700000:
        return ROM_BASE + f
    if 0x700000 <= f < 0x760000:
        return LANG_TAIL + f - 0x700000
    if 0x02000000 <= f < 0x02400000:
        return ROM_BASE + 0x700000 + f - 0x02000000
    if 0x04000000 <= f < 0x04800000:
        return ROM_BASE + 0xB00000 + f - 0x04000000
    raise RomError("flash 0x%08X is not ROM" % f)


class Flash:
    """The flash contents of the unpacked folders, writable. Bytes no folder
    holds read as FF (erased)."""

    def __init__(self, dirs):
        self.dirs = dirs
        self.areas = []  # [dir, start, end, bytearray]
        self.man = {}
        for d in dirs:
            man = json.load(open(os.path.join(d, "manifest.json")))
            self.man[d] = man
            for a, e in man["areas"]:
                data = bytearray(open(os.path.join(d, "area_%08X.bin" % a), "rb").read())
                self.areas.append([d, a, e, data])

    def read(self, addr, n):
        out = bytearray()
        while len(out) < n:
            a = addr + len(out)
            f = rom2flash(a)
            take = min(n - len(out), 0x1000 - (f & 0xFFF))
            chunk = None
            for d, s, e, data in reversed(self.areas):
                if s <= f and f + take - 1 <= e:
                    chunk = data[f - s : f - s + take]
                    break
            if chunk is None:
                # byte by byte across area edges, FF where nothing is
                chunk = bytearray()
                for i in range(take):
                    v = 0xFF
                    for d, s, e, data in reversed(self.areas):
                        if s <= f + i <= e:
                            v = data[f + i - s]
                            break
                    chunk.append(v)
            out += chunk
        return bytes(out)

    def u32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def write(self, addr, data):
        """Write ROM bytes into every folder's area that holds them."""
        for i in range(len(data)):
            f = rom2flash(addr + i)
            hit = False
            for d, s, e, buf in self.areas:
                if s <= f <= e:
                    buf[f - s] = data[i]
                    hit = True
            if not hit:
                raise RomError("flash 0x%08X (ROM 0x%08X) is in no area of the unpacked files" % (f, addr + i))

    def extend(self, d, area_start, new_end):
        for ar in self.areas:
            if ar[0] == d and ar[1] == area_start:
                if new_end > ar[2]:
                    ar[3] += b"\xff" * (new_end - ar[2])
                    ar[2] = new_end
                return
        raise RomError("no area 0x%08X in %s" % (area_start, d))

    def save(self):
        for d in self.dirs:
            man = self.man[d]
            new_areas = []
            for dd, s, e, data in self.areas:
                if dd != d:
                    continue
                open(os.path.join(d, "area_%08X.bin" % s), "wb").write(data)
                new_areas.append([s, e])
            old = {a: e for a, e in man["areas"]}
            if any(old.get(s) != e for s, e in new_areas):
                grow_manifest(man, new_areas)
                json.dump(man, open(os.path.join(d, "manifest.json"), "w"), indent=1)


def grow_manifest(man, new_areas):
    """An area grew: new C8 field and new 0x14 blocks (8 KB, as Nokia's) for
    the added range."""
    old = {a: e for a, e in man["areas"]}
    for s, e in new_areas:
        oe = old[s]
        if e > oe:
            # after the area's last block, so blocks stay in address order
            at = max(i for i, it in enumerate(man["layout"]) if it[0] == "14" and s <= it[1] <= oe) + 1
            a = oe + 1
            while a <= e:
                n = min(0x2000 - (a & 0x1FFF), e + 1 - a)
                man["layout"].insert(at, ["14", a, n])
                at += 1
                a += n
    man["areas"] = new_areas
    c8 = b"".join(s.to_bytes(4, "big") + e.to_bytes(4, "big") for s, e in new_areas)
    for f in man["fields"]:
        if f[0] == 0xC8:
            # C8 holds the areas as Nokia wrote them; some end one byte
            # before their last block, keep that where the area kept its end
            olds = bytes.fromhex(f[1])
            ends = {int.from_bytes(olds[i : i + 4], "big"): olds[i + 4 : i + 8] for i in range(0, len(olds), 8)}
            parts = []
            for s, e in new_areas:
                ee = ends.get(s) if e == old.get(s) else None
                parts.append(s.to_bytes(4, "big") + (ee or e.to_bytes(4, "big")))
            f[1] = b"".join(parts).hex()


# ------------------------------------------------------------ directories


class Entry:
    def __init__(self, name, att, size, addr, children=None):
        self.name, self.att, self.size, self.addr = name, att, size, addr
        self.children = children  # list for directories

    @property
    def is_dir(self):
        return bool(self.att & ATT_DIR)


def read_dir(fl, addr, depth=0):
    size = fl.u32(addr)
    raw = fl.read(addr + 4, size)
    out, p = [], 0
    while p < size:
        sz, a, att, nl = struct.unpack_from("<IIBB", raw, p)
        name = raw[p + 10 : p + 10 + 2 * nl].decode("utf-16le")
        e = Entry(name, att, sz, a)
        if e.is_dir:
            if depth > 16:
                raise RomError("directories nested too deep")
            e.children = read_dir(fl, a, depth + 1)
        out.append(e)
        p += (10 + 2 * nl + 3) & ~3
    return out


def dir_bytes_len(entries):
    return 4 + sum((10 + 2 * len(e.name) + 3) & ~3 for e in entries)


def all_dirs(entries):
    """Post-order (children first), as Nokia's ROM builder laid them out."""
    for e in entries:
        if e.is_dir:
            yield from all_dirs(e.children)
            yield e


def tree_size(root):
    return dir_bytes_len(root) + sum(dir_bytes_len(d.children) for d in all_dirs(root))


def write_tree(fl, root, base):
    """Lay out the tree at ROM address base. Returns the root's address."""
    a = base
    for d in all_dirs(root):
        d.addr = a
        a += dir_bytes_len(d.children)
    root_addr = a
    out = bytearray()
    for d in list(all_dirs(root)) + [None]:
        entries = d.children if d is not None else root
        body = bytearray()
        for e in entries:
            name = e.name.encode("utf-16le")
            rec = struct.pack("<IIBB", e.size, e.addr, e.att, len(e.name)) + name
            body += rec + b"\x00" * (((len(rec) + 3) & ~3) - len(rec))
        out += struct.pack("<I", len(body)) + body
    fl.write(base, out)
    return root_addr


def walk_files(entries, prefix=""):
    for e in entries:
        p = prefix + e.name
        if e.is_dir:
            yield p, e
            yield from walk_files(e.children, p + "\\")
        else:
            yield p, e


def is_xip(fl, e):
    if e.size < 0x60:
        return False
    uid1 = fl.u32(e.addr)
    code = fl.u32(e.addr + 20)
    return uid1 in XIP_UIDS and e.addr < code < e.addr + e.size


# ------------------------------------------------------------ the image


class Rom:
    def __init__(self, mcu_dir, ppm_dir):
        self.fl = Flash([mcu_dir, ppm_dir])
        self.mcu, self.ppm = mcu_dir, ppm_dir
        fl = self.fl
        if fl.read(EXT_BASE + 0x0C, 4) != struct.pack("<I", EXT_BASE):
            raise RomError("no language pack ROM header at 0x%08X: give the language pack (PPM) folder" % EXT_BASE)
        if fl.read(EXT_BASE + 0x28, 4) != fl.read(ROM_BASE + 0xA8, 4):
            raise RomError("the language pack was built for another MCU image (kernel checksum differs)")
        self.ext_list = fl.u32(EXT_BASE + 0x14)
        self.main_list = fl.u32(ROM_BASE + 0x94)
        if fl.u32(self.ext_list) != 1:
            raise RomError("expected one root directory in the language pack")
        self.root_addr = fl.u32(self.ext_list + 8)
        self.root = read_dir(fl, self.root_addr)

    def files(self):
        return list(walk_files(self.root))

    def find(self, path, create_dirs=False):
        """Returns (parent entries list, entry or None, name)."""
        parts = [p for p in path.replace("/", "\\").split("\\") if p]
        cur = self.root
        for i, p in enumerate(parts[:-1]):
            nxt = next((e for e in cur if e.name.lower() == p.lower()), None)
            if nxt is None:
                if not create_dirs:
                    raise RomError("no directory %s" % "\\".join(parts[: i + 1]))
                nxt = Entry(p, ATT_DIR, 0, 0, [])
                cur.append(nxt)
            elif not nxt.is_dir:
                raise RomError("%s is a file" % "\\".join(parts[: i + 1]))
            cur = nxt.children
        e = next((x for x in cur if x.name.lower() == parts[-1].lower()), None)
        return cur, e, parts[-1]


def tree_span(fl, root_addr, root):
    """The ROM range the old directory tree occupies, if it is one block."""
    addrs = [(d.addr, dir_bytes_len(d.children)) for d in all_dirs(root)] + [(root_addr, dir_bytes_len(root))]
    lo = min(a for a, n in addrs)
    hi = max(a + n for a, n in addrs)
    if sum(n for a, n in addrs) != hi - lo:
        return None
    return lo, hi


# ------------------------------------------------------------ extract / build

LIST = "files.json"


def host_path(base, rom_path):
    # A firmware file names its files itself: none may leave the folder.
    for part in rom_path.split("\\"):
        if part in ("", ".", "..") or any(c in '/:*?"<>|' or c < " " for c in part):
            raise RomError("a ROM file is named %r" % rom_path)
    return os.path.join(base, *rom_path.split("\\"))


def extract(mcu_dir, ppm_dir, zdir, list_path):
    """Write every Z: file to zdir and the listing that build compares with."""
    rom = Rom(mcu_dir, ppm_dir)
    listing = {}
    seen = {}
    for p, e in rom.files():
        key = p.lower()
        if key in seen:
            raise RomError("two ROM entries named %s" % p)
        seen[key] = p
        if e.is_dir:
            os.makedirs(host_path(zdir, p), exist_ok=True)
            listing[p] = {"dir": True}
            continue
        data = rom.fl.read(e.addr, e.size)
        open(host_path(zdir, p), "wb").write(data)
        listing[p] = {"size": e.size, "addr": e.addr, "md5": hashlib.md5(data).hexdigest(), "xip": is_xip(rom.fl, e)}
    json.dump(listing, open(list_path, "w"), indent=0)
    return rom, listing


# Files Explorer and other tools leave behind; never put into the ROM.
IGNORED = ("thumbs.db", "desktop.ini", ".ds_store")


def scan(zdir):
    files = {}
    for top, ds, fs in os.walk(zdir):
        rel = os.path.relpath(top, zdir)
        rel = "" if rel == "." else rel.replace(os.sep, "\\") + "\\"
        for d in ds:
            files[(rel + d).lower()] = (rel + d, None)
        for f in fs:
            if f.lower() in IGNORED:
                continue
            files[(rel + f).lower()] = (rel + f, os.path.join(top, f))
    return files


def looks_executable(data):
    return len(data) >= 16 and struct.unpack_from("<I", data)[0] in XIP_UIDS


def apply_changes(mcu_dir, ppm_dir, zdir, list_path, log=print):
    """Change the ROM in mcu_dir/ppm_dir (copies) to match zdir. Returns the
    list of changes."""
    listing = json.load(open(list_path))
    old = {k.lower(): (k, v) for k, v in listing.items()}
    now = scan(zdir)
    rom = Rom(mcu_dir, ppm_dir)
    fl = rom.fl
    changes = []
    new_data = []  # (entry, bytes) needing space

    # deletions (a deleted directory takes its contents along)
    for key in sorted(old, key=len):
        if key not in now:
            name, info = old[key]
            try:
                parent, e, _ = rom.find(name)
            except RomError:
                continue  # its directory went first
            if e is None:
                continue
            parent.remove(e)
            changes.append("deleted %s%s" % (name, "\\" if e.is_dir else ""))
    # replacements
    for key, (name, path) in sorted(now.items()):
        if key in old and path is not None and not old[key][1].get("dir"):
            info = old[key][1]
            data = open(path, "rb").read()
            if hashlib.md5(data).hexdigest() == info["md5"]:
                continue
            if info["xip"]:
                raise RomError("%s is an executable (XIP); changing executables is not supported yet" % name)
            _, e, _ = rom.find(name)
            if len(data) <= info["size"]:
                fl.write(e.addr, data + b"\xff" * (info["size"] - len(data)))
                e.size = len(data)
                changes.append("replaced %s in place (%d bytes)" % (name, len(data)))
            else:
                e.size = len(data)
                new_data.append((e, data))
                changes.append("replaced %s (%d bytes, moved)" % (name, len(data)))
    # additions, parents first
    for key, (name, path) in sorted(now.items(), key=lambda kv: kv[0].count("\\")):
        if key in old:
            continue
        parent, e, leaf = rom.find(name, create_dirs=True)
        if path is None:
            if e is None:
                parent.append(Entry(leaf, ATT_DIR, 0, 0, []))
                changes.append("added %s\\" % name)
            continue
        data = open(path, "rb").read()
        if looks_executable(data):
            raise RomError("%s is an executable; adding executables to ROM is not supported yet" % name)
        if e is not None:
            raise RomError("%s exists twice" % name)
        e = Entry(leaf, 0x01, len(data), 0)
        parent.append(e)
        new_data.append((e, data))
        changes.append("added %s (%d bytes)" % (name, len(data)))
    if not changes:
        return changes

    # space after the main ROM (flash, in the MCU file's last area)
    mcu_last = max((s, e) for d, s, e, b in fl.areas if d == mcu_dir and s >= 0x04000000)
    free = flash2rom(mcu_last[1] + 1)
    free = (free + 15) & ~15
    limit = EXT_BASE
    used_from = free

    def alloc(n):
        nonlocal free
        a = free
        free = (free + n + 15) & ~15
        if free > limit:
            raise RomError("not enough free ROM space (%d KB available after the main ROM)" % ((limit - used_from) // 1024))
        return a

    for e, data in new_data:
        e.addr = alloc(len(data))
    # directory tree: where it was if it still fits, else in the free space
    span = tree_span(fl, rom.root_addr, read_dir(fl, rom.root_addr))
    need = tree_size(rom.root)
    tree_at = span[0] if span and need <= span[1] - span[0] else None
    if tree_at is None:
        tree_at = alloc(need)
    if free > used_from:
        end = rom2flash(free - 1) | 0xFFF
        fl.extend(mcu_dir, mcu_last[0], end)
    for e, data in new_data:
        fl.write(e.addr, data)
    if span and tree_at == span[0]:
        fl.write(span[0], b"\xff" * (span[1] - span[0]))
    root_addr = write_tree(fl, rom.root, tree_at)
    fl.write(rom.ext_list + 8, struct.pack("<I", root_addr))
    if free > used_from:
        log("uses %d KB of the free ROM space after the main ROM (ROM 0x%08X-0x%08X)" % ((free - used_from + 1023) // 1024, used_from, free - 1))
    fl.save()
    return changes
