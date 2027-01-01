"""ngdump: read a NEM-4's flash (the PM and drive C:) into files,
through the UFS3 box, by running our own code on the phone.

How it works (docs/FLASHING.md section 12): the phone's flash loader has no
read command we know, so ngdump writes three flash sectors with ngflash:
sector 0 (ROM check MD5), the sector with the kernel's entry (now a branch
to our code) and the sector at 0x046B0000 (our code, dumper/ngdump.bin, at
0x046B5000). At power-on the phone runs the bootstrap, then our code,
which sends the flash out of the FBUS port about 156,800 bit/s. The box,
after its usual power-on sequence, passes the FBUS line straight through,
so ngdump only reads. The phone is switched off 36 s after power-on (UEM
watchdog), which gives about 260 KB per power-on, so ngdump flashes the
next start address and powers on again until every block is there. Each
round takes about 65 s; drive C: (4 MB) about 17 rounds.

At the end it writes the three sectors back as the MCU and PPM files have
them (the phone must have those files' firmware), so the phone is as
before. The other flash is never written.

    py ngdump.py run --ppm nem440.303 --out dump            (the PM)
    py ngdump.py run --ppm nem440.303 --out dump --area c   (drive C: too)
    py ngdump.py restore --ppm nem440.303                   (the 3 sectors)
    py ngdump.py parse --out dump capture.bin ...           (offline)
    py ngdump.py image --ppm nem440.303 --area pm out.3c1   (offline)

A run can be stopped and started again: blocks already in --out are kept,
and the captures are kept as files there too. The PM holds data of this
one phone (IMEI, calibration): keep it private and never write it to
another phone.
"""

import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import fwtool  # noqa: E402

ENTRY = 0x321054          # kernel entry, flash (ROM 0x50321054)
ENTRY_WORD = bytes.fromhex("70402de9")   # stmfd sp!, {r4-r6, lr}
DUMPER_AT = 0x046B5000    # free flash after the main ROM, ROM 0x511B5000
DUMPER_ROM = 0x511B5000
SECTORS = (0x00000000, 0x00320000, 0x046B0000)
DUMPER_MD5 = "853be2ac637d6d00627c815f3077d398"  # dumper/ngdump.bin as tested
TABLE = 0x390             # region table in ngdump.bin, 3 entries + zeros
BLOCK = 256
BAUD = 156800             # what the phone sends at (FTDI divisor 0xC013)

# name, first byte, length. The read address is the kernel's virtual view
# at the time our code runs (see virt()).
AREAS = {
    "pm": (0x007F0000, 0x10000),
    "770000": (0x00770000, 0x80000),
    "c": (0x02400000, 0x400000),  # Lffs, medint.pdd: to the chip's end
}
DEFAULT_AREAS = ("pm",)


class DumpError(Exception):
    pass


def virt(addr):
    """Virtual address our code reads flash addr at."""
    if 0x00700000 <= addr <= 0x007FFFFF:
        return 0x5B000000 + addr - 0x00700000   # mapped by the dumper itself
    if 0x02400000 <= addr <= 0x029FFFFF:
        return 0x59200000 + addr - 0x02400000   # the bootstrap's mapping
    raise DumpError("flash 0x%08X cannot be read by the dumper (only 0x00700000-0x007FFFFF and 0x02400000-0x029FFFFF)" % addr)


def area_list(names):
    out = []
    for n in names:
        if n in AREAS:
            out.append((n,) + AREAS[n])
            continue
        try:
            a, e = (int(x, 16) for x in n.split("-"))
        except ValueError:
            raise DumpError("unknown area %r: give pm, 770000, c or START-END in hex" % n)
        if a % BLOCK or (e + 1) % BLOCK or e < a:
            raise DumpError("area %s must start and end on 256-byte blocks" % n)
        virt(a), virt(e)
        out.append(("%08X" % a, a, e + 1 - a))
    return out


# ---------------------------------------------------------------- the image

def dumper_blob(entries, path=None):
    """ngdump.bin with its region table set to entries [(start, length)]."""
    blob = bytearray(open(path or os.path.join(HERE, "dumper", "ngdump.bin"), "rb").read())
    if hashlib.md5(blob).hexdigest() != DUMPER_MD5 and not path:
        raise DumpError("dumper/ngdump.bin is not the tested build (MD5 %s)" % DUMPER_MD5)
    if not 1 <= len(entries) <= 3:
        raise DumpError("the dumper's table holds 1 to 3 regions")
    tab = b""
    for start, length in entries:
        if length <= 0 or length % BLOCK or start % BLOCK:
            raise DumpError("regions are whole 256-byte blocks")
        virt(start), virt(start + length - 1)
        tab += struct.pack("<III", start, length, virt(start))
    tab += bytes(12)
    blob[TABLE:TABLE + len(tab)] = tab
    return bytes(blob)


class Images:
    """Builds the 3-sector images from the phone's MCU and PPM files: sector 0
    from the PPM (the one the phone keeps) with the ROM check MD5 for the
    hooked kernel entry, the kernel entry's sector and the sector at
    0x046B0000 from the MCU file."""

    def __init__(self, mcu, ppm, log=print):
        self.mcu, self.ppm, self.log = mcu, ppm, log
        self.tmp = tempfile.mkdtemp(prefix="ngdump-")
        self.fields, self.hooked, self.stock = None, None, None
        self._prepare()

    def close(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _fw(self, *a):
        r = subprocess.run([sys.executable, os.path.join(HERE, "fwtool.py")] + list(a), capture_output=True, text=True)
        if r.returncode:
            raise DumpError("fwtool %s failed:\n%s%s" % (a[0], r.stdout, r.stderr))

    def _sectors(self, kind):
        um, up = os.path.join(self.tmp, kind + "_mcu"), os.path.join(self.tmp, kind + "_ppm")
        self._fw("unpack", self.mcu, um)
        self._fw("unpack", self.ppm, up)
        if kind == "hook":
            p = os.path.join(um, fwtool.area_name(0x10000))
            a = bytearray(open(p, "rb").read())
            o = ENTRY - 0x10000
            if a[o:o + 4] != ENTRY_WORD:
                raise DumpError("%s: the kernel entry at flash 0x%X is not as in V4.03 (nem440)" % (self.mcu, ENTRY))
            a[o:o + 4] = ((0xEA << 24) | (((DUMPER_ROM - (0x50000000 + ENTRY) - 8) >> 2) & 0xFFFFFF)).to_bytes(4, "little")
            open(p, "wb").write(a)
        km, kp = os.path.join(self.tmp, kind + ".mcu"), os.path.join(self.tmp, kind + ".ppm")
        self._fw("pack", um, km)
        self._fw("pack", up, kp, "--with", um)
        _, mfields, mitems = fwtool.parse(open(km, "rb").read())
        _, _, pitems = fwtool.parse(open(kp, "rb").read())
        items = [("14", it[1], it[2]) for it in pitems if it[0] == "14" and it[1] < 0x10000]
        items += [("14", it[1], it[2]) for it in mitems if it[0] == "14" and SECTORS[1] <= it[1] < SECTORS[1] + 0x10000]
        tail = [("14", it[1], it[2]) for it in mitems if it[0] == "14" and SECTORS[2] <= it[1] < DUMPER_AT]
        if any(a + len(b) > DUMPER_AT for _, a, b in tail):
            raise DumpError("%s has data at 0x%08X, where the dumper goes" % (self.mcu, DUMPER_AT))
        if not tail or items[0][1] != 0:
            raise DumpError("%s / %s do not hold the expected sectors" % (self.mcu, self.ppm))
        items += tail
        self.fields = mfields
        return items

    def _prepare(self):
        self.stock = self._sectors("stock")
        self.hooked = self._sectors("hook")

    def _build(self, items):
        end = max(a + len(b) for _, a, b in items if a >= SECTORS[2]) - 1
        c8 = b"".join(v.to_bytes(4, "big") for v in (0, 0xFFFF, SECTORS[1], SECTORS[1] + 0xFFFF, SECTORS[2], end))
        fields = [(t, c8 if t == 0xC8 else v) for t, v in self.fields]
        return fwtool.build(0xA2, fields, items)

    def dump(self, entries):
        return self._build(self.hooked + [("14", DUMPER_AT, dumper_blob(entries))])

    def restore(self):
        return self._build(self.stock)


# -------------------------------------------------------------- the blocks

class Store:
    """Blocks received so far, per area: <out>/<name>.bin (FF where missing)
    and <name>.have (one byte per block, 1 = received with a good sum)."""

    def __init__(self, out, areas):
        self.out, self.areas = out, areas
        os.makedirs(out, exist_ok=True)
        self.data, self.have = {}, {}
        for name, a, n in areas:
            d = os.path.join(out, name + ".bin")
            h = os.path.join(out, name + ".have")
            if os.path.exists(d) and os.path.exists(h) and os.path.getsize(d) == n:
                self.data[name] = bytearray(open(d, "rb").read())
                self.have[name] = bytearray(open(h, "rb").read())
            else:
                self.data[name] = bytearray(b"\xff" * n)
                self.have[name] = bytearray(n // BLOCK)

    def put(self, addr, blk):
        for name, a, n in self.areas:
            if a <= addr < a + n:
                i = (addr - a) // BLOCK
                new = not self.have[name][i]
                self.data[name][addr - a:addr - a + BLOCK] = blk
                self.have[name][i] = 1
                return new
        return False

    def save(self):
        for name, _, _ in self.areas:
            open(os.path.join(self.out, name + ".bin"), "wb").write(self.data[name])
            open(os.path.join(self.out, name + ".have"), "wb").write(self.have[name])

    def missing(self, name):
        return self.have[name].count(0)

    def next_gap(self):
        """(name, first missing address, bytes to the area's end) or None."""
        for name, a, n in self.areas:
            h = self.have[name]
            if 0 in h:
                i = h.index(0)
                return name, a + i * BLOCK, n - i * BLOCK
        return None


def parse(data, store):
    """Feed one capture into store; returns (good, new, bad) records."""
    good = new = bad = 0
    i = 0
    while True:
        i = data.find(b"NGDB", i)
        if i < 0 or i + 266 > len(data):
            break
        addr = struct.unpack_from("<I", data, i + 4)[0]
        blk = data[i + 8:i + 8 + BLOCK]
        if (sum(data[i + 4:i + 8]) + sum(blk)) & 0xFFFF == struct.unpack_from("<H", data, i + 264)[0]:
            good += 1
            new += store.put(addr, blk)
            i += 266
        else:
            bad += 1
            i += 4
    return good, new, bad


# ------------------------------------------------------------- the phone

def flash(path, args, log):
    # --verbose: the detail lines below are what this function reads.
    cmd = [sys.executable, os.path.join(HERE, "ngflash.py"), "flash", "--mcu", path, "--yes-flash", "--verbose", "--backend", args.backend]
    if args.dll:
        cmd += ["--dll", args.dll]
    if args.dir:
        cmd += ["--dir", args.dir]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lines = [l for l in r.stdout.splitlines() if " MSID " in l or "erase 0x" in l or "programming done" in l or "P_Data: box" in l or "ERROR" in l or "FAIL:" in l or "log written" in l]
    for l in lines:
        log("  ngflash:" + l)
    if r.returncode or "ERROR" in r.stdout or "FAIL:" in r.stdout or "programming done" not in r.stdout:
        raise DumpError("flashing %s failed (see the ngflash log). If the box answered 0872, unplug and replug the box (or reset its USB port) and run again." % os.path.basename(path))


def set_divisor(f, div):
    """FTDI baud divisor, as the box's FT232BM wants it (3 MHz / (n + frac))."""
    if hasattr(f, "f") and hasattr(f.f, "usb_dev"):
        f.f.usb_dev.ctrl_transfer(0x40, 0x03, div & 0xFFFF, div >> 16, b"", 1000)
    else:
        f._ok(f.d.FT_SetDivisor(f.h, div & 0xFFFF), "FT_SetDivisor")


def divisor(baud):
    best = None
    for n in range(2, 0x3FFF):
        for code, fr in ((0, 0), (1, .5), (2, .25), (3, .125)):
            e = abs(3000000 / (n + fr) - baud)
            if best is None or e < best[0]:
                best = (e, n | (code << 14), 3000000 / (n + fr))
    return best[1], best[2]


def capture(args, seconds, out_path, log):
    """Power the phone on through the box and save what it sends."""
    import ngflash
    s = ngflash.Session(args, "dump")
    s.silent = not getattr(args, "verbose", False)
    total = 0
    try:
        s.open()
        s.f.reset()
        s.f.timeouts(1000, 1000)
        s.box.identify()
        s.box.repower_off()   # ends with the phone powered and FBUS passed through
        div, real = divisor(BAUD)
        set_divisor(s.f, div)
        s.log("FTDI at %.0f baud (divisor 0x%04X); reading %d s" % (real, div, seconds))
        end = time.time() + seconds
        with open(out_path, "wb") as fo:
            while time.time() < end:
                d = s.f.read(4096, 0.05)
                if d:
                    fo.write(d)
                    total += len(d)
        s.log("%d bytes" % total)
    finally:
        # The phone switches itself off (watchdog); the box's power-off
        # sequence would only send bytes into the line.
        s.box = None
        s.close()
    return total


# -------------------------------------------------------------- commands

def resolve(args):
    """ngflash's search for Nokia's files, for a NEM-4 only: the dumper and
    the addresses here are made for its firmware."""
    import ngflash
    ngflash.resolve_files(args)
    if ngflash.phone_of(args.mcu) is not ngflash.NEM4:
        raise DumpError("%s is not a NEM-4 firmware file; ngdump does not know other phones" % os.path.basename(args.mcu))


def find_files(args):
    import ngflash
    args.files = args.files if hasattr(args, "files") else None
    args.image = [args.ppm]
    resolve(args)
    if not args.image or not os.path.exists(args.image[0]):
        raise DumpError("PPM file %s not found" % args.ppm)
    return args.mcu, args.image[0]


def area_file(mcu, at, data):
    """An A2 file that writes data to flash at..at+len-1: the C8 field
    names that range, so ngflash erases all of it, and 0x14 blocks of 8 KB
    (as Nokia's files) carry the parts that are not all FF. The other
    fields (D3 and the rest) are the MCU file's, as ngflash expects."""
    if at % 0x10000 or len(data) % 0x10000 or not data:
        raise DumpError("an area to write must be whole 64 KB sectors")
    _, fields, _ = fwtool.parse(open(mcu, "rb").read())
    items = []
    for o in range(0, len(data), 0x2000):
        part = data[o:o + 0x2000]
        if part != b"\xff" * len(part):
            items.append(("14", at + o, bytes(part)))
    if not items:
        items.append(("14", at, bytes(data[:0x2000])))  # an erase-only file still needs one block
    c8 = at.to_bytes(4, "big") + (at + len(data) - 1).to_bytes(4, "big")
    return fwtool.build(0xA2, [(t, c8 if t == 0xC8 else v) for t, v in fields], items)


def cmd_areaimage(args):
    import ngflash
    args.files = None
    args.image = None
    resolve(args)
    at = int(args.at, 16)
    data = open(args.data, "rb").read()
    out = area_file(args.mcu, at, data)
    open(args.out, "wb").write(out)
    _, _, items = fwtool.parse(out)
    print("wrote %s: erases flash 0x%08X-0x%08X and programs %d blocks of 8 KB (md5 %s)" % (args.out, at, at + len(data) - 1, len(items), hashlib.md5(out).hexdigest()))
    print("flash it with: py ngflash.py flash --mcu %s" % args.out)


# The emulator keeps a phone's flash as FLASH.BIN (the install) plus
# FLASH-CHANGES.BIN: "NGFLCHG1", then for each changed 64 KB block its
# offset in the 24 MB image (u32 LE) and its 64 KB (src/frontend/main.c).
# C: is flash 0x02400000-0x027FFFFF, image offset 0xC00000-0xFFFFFF (chip 1
# at 0x800000 in the image, C: its upper half, src/core/machine.c).
CHANGES_MAGIC = b"NGFLCHG1"
CHANGES_BLOCK = 0x10000
CDRIVE_IMAGE = 0xC00000       # in the emulator's NEM-4 image
CDRIVE_IMAGE_QD = 0x1400000   # and in its RH-29 one; on the phone both have it at CDRIVE_FLASH
CDRIVE_FLASH = 0x02400000
CDRIVE_SIZE = 0x400000


def emulator_cdrive(data_dir, at=CDRIVE_IMAGE):
    """The C: drive of an emulator data folder, 4 MB, as the phone's flash
    has it, and the number of its 64 KB blocks the emulated phone wrote."""
    path = os.path.join(data_dir, "FLASH-CHANGES.BIN")
    if not os.path.isfile(path):
        raise DumpError("%s not found: run the emulator with NGAGE_EMU_DATA set to that folder first" % path)
    d = open(path, "rb").read()
    if not d.startswith(CHANGES_MAGIC) or (len(d) - len(CHANGES_MAGIC)) % (4 + CHANGES_BLOCK):
        raise DumpError("%s is not an emulator flash changes file" % path)
    img = bytearray(b"\xff" * CDRIVE_SIZE)
    n = 0
    for p in range(len(CHANGES_MAGIC), len(d), 4 + CHANGES_BLOCK):
        off = struct.unpack_from("<I", d, p)[0]
        if at <= off < at + CDRIVE_SIZE:
            img[off - at:off - at + CHANGES_BLOCK] = d[p + 4:p + 4 + CHANGES_BLOCK]
            n += 1
    return bytes(img), n


def cmd_cdrive(args):
    """A clean C: for a phone whose C: will not mount (white screen): the C:
    an emulated phone formatted on its first boot, as a file ngflash
    writes (docs/FLASHING.md 12.12)."""
    import ngflash
    args.files = None
    args.image = None
    ngflash.resolve_files(args)
    qd = ngflash.phone_of(args.mcu) is ngflash.RH29
    data, n = emulator_cdrive(args.data, CDRIVE_IMAGE_QD if qd else CDRIVE_IMAGE)
    if n != CDRIVE_SIZE // CHANGES_BLOCK:
        raise DumpError("the emulator wrote %d of C:'s %d blocks: C: is not formatted yet. Boot it to the idle "
                        "screen once with this data folder (tools/ngflash/README.md)" % (n, CDRIVE_SIZE // CHANGES_BLOCK))
    if args.raw:
        open(args.raw, "wb").write(data)
        print("wrote %s: the raw C:, %d bytes used (md5 %s)" % (args.raw, len(data) - data.count(0xFF), hashlib.md5(data).hexdigest()))
    out = area_file(args.mcu, CDRIVE_FLASH, data)
    open(args.out, "wb").write(out)
    _, _, items = fwtool.parse(out)
    print("wrote %s: erases flash 0x%08X-0x%08X and programs %d blocks of 8 KB (md5 %s)"
          % (args.out, CDRIVE_FLASH, CDRIVE_FLASH + CDRIVE_SIZE - 1, len(items), hashlib.md5(out).hexdigest()))
    print("flash it with: py ngflash.py flash --mcu %s" % args.out)


def cmd_image(args):
    mcu, ppm = find_files(args)
    areas = area_list(args.area or DEFAULT_AREAS)
    im = Images(mcu, ppm)
    try:
        data = im.restore() if args.restore else im.dump([(a, n) for _, a, n in areas[:3]])
    finally:
        im.close()
    open(args.out, "wb").write(data)
    print("wrote %s (%d bytes, md5 %s)" % (args.out, len(data), hashlib.md5(data).hexdigest()))


def cmd_parse(args):
    st = Store(args.out, area_list(args.area or list(AREAS)))
    for fn in args.captures:
        g, n, b = parse(open(fn, "rb").read(), st)
        print("%s: %d good blocks (%d new), %d bad sums" % (fn, g, n, b))
    st.save()
    for name, a, n in st.areas:
        print("%-8s 0x%08X-0x%08X: %d of %d blocks missing" % (name, a, a + n - 1, st.missing(name), n // BLOCK))


def cmd_restore(args):
    import ngflash
    mcu, ppm = find_files(args)
    if not ngflash.confirm(args.yes_flash, "This rewrites flash sectors 0x0, 0x320000 and 0x46B0000 from %s and %s." % (os.path.basename(mcu), os.path.basename(ppm))):
        return
    im = Images(mcu, ppm)
    try:
        p = os.path.join(im.tmp, "restore.3c1")
        open(p, "wb").write(im.restore())
        print("Writing the three sectors back (about 30 s) ...")
        flash(p, args, print if args.verbose else (lambda m: None))
    finally:
        im.close()
    print("OK: the three sectors are as in the files again")


def cmd_run(args):
    import ngflash
    mcu, ppm = find_files(args)
    areas = area_list(args.area or DEFAULT_AREAS)
    st = Store(args.out, areas)
    logf = open(os.path.join(args.out, "ngdump-%s.log" % time.strftime("%Y%m%d-%H%M%S")), "w")

    def log(m, show=False):
        """Into the log file; on screen with show or --verbose."""
        line = "%s %s" % (time.strftime("%H:%M:%S"), m)
        if args.verbose:
            print(line, flush=True)
        elif show:
            print(m, flush=True)
        logf.write(line + "\n")
        logf.flush()

    for name, a, n in areas:
        log("%-8s 0x%08X-0x%08X: %d of %d blocks still missing" % (name, a, a + n - 1, st.missing(name), n // BLOCK), True)
    if not st.next_gap():
        log("everything is there already", True)
        return
    if not ngflash.confirm(args.yes_flash, "This rewrites flash sectors 0x0, 0x320000 and 0x46B0000 again and again (about 65 s a round), and writes them back from %s and %s at the end. The phone must have that firmware." % (os.path.basename(mcu), os.path.basename(ppm))):
        return
    im = Images(mcu, ppm, log)
    empty = 0
    rnd = 0
    total = sum(n // BLOCK for _, _, n in areas)
    t_start = time.time()
    have0 = total - sum(st.missing(name) for name, _, _ in areas)
    try:
        while True:
            gap = st.next_gap()
            if not gap:
                break
            rnd += 1
            name, start, length = gap
            log("round %d: %s from 0x%08X (%d blocks missing)" % (rnd, name, start, st.missing(name)))
            img = os.path.join(im.tmp, "dump.3c1")
            open(img, "wb").write(im.dump([(start, length)]))
            t0 = time.time()
            flash(img, args, log)
            raw = os.path.join(args.out, "capture-%s.bin" % time.strftime("%Y%m%d-%H%M%S"))
            capture(args, args.seconds, raw, log)
            g, new, bad = parse(open(raw, "rb").read(), st)
            st.save()
            log("round %d: %d new blocks, %d good, %d bad sums, %.0f s" % (rnd, new, g, bad, time.time() - t0))
            have = total - sum(st.missing(nm) for nm, _, _ in areas)
            rate = (have - have0) / (time.time() - t_start)
            eta = " ETA %d:%02d" % divmod(int((total - have) / rate), 60) if rate > 0 and have < total else ""
            log("Round %d: %d/%d blocks (%d%%), %d new, %d bad sums, %.0f s%s" % (rnd, have, total, 100 * have // total, new, bad, time.time() - t0, eta), not args.verbose)
            empty = empty + 1 if new == 0 else 0
            if empty >= 2:
                raise DumpError("two rounds without a new block: stopping (the blocks so far are kept)")
        log("all blocks are there")
        log("OK: all %d blocks are there" % total, not args.verbose)
        for name, a, n in areas:
            log("%s.bin: md5 %s" % (name, hashlib.md5(st.data[name]).hexdigest()), True)
    finally:
        if rnd and not args.no_restore:
            log("writing the three sectors back from the MCU and PPM files")
            log("Writing the three sectors back ...", not args.verbose)
            p = os.path.join(im.tmp, "restore.3c1")
            open(p, "wb").write(im.restore())
            try:
                flash(p, args, log)
            except DumpError as e:
                log("RESTORE FAILED: %s; run `py ngdump.py restore --ppm %s` once the box answers again" % (e, os.path.basename(ppm)), True)
        im.close()
        logf.close()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    cmds = {
        "run": sub.add_parser("run", help="dump areas from the phone into --out (writes 3 flash sectors, puts them back at the end)"),
        "restore": sub.add_parser("restore", help="write the 3 sectors back as the MCU and PPM files have them"),
        "image": sub.add_parser("image", help="only build a dump (or --restore) image file (offline)"),
        "parse": sub.add_parser("parse", help="feed saved captures into --out (offline)"),
        "areaimage": sub.add_parser("areaimage", help="make a file ngflash can flash that writes a raw area, e.g. a C: image (offline)"),
        "cdrive": sub.add_parser("cdrive", help="make a clean C: file for ngflash from an emulator data folder (offline)"),
    }
    cmds["cdrive"].add_argument("--mcu", help="MCU file whose fields to use (default: nem440.3c1, found as ngflash finds it)")
    cmds["cdrive"].add_argument("--dir", help="folder to look in first for the Nokia files")
    cmds["cdrive"].add_argument("--raw", help="also write the raw 4 MB C: here")
    cmds["cdrive"].add_argument("data", help="the emulator data folder (NGAGE_EMU_DATA) after a boot to the idle screen")
    cmds["cdrive"].add_argument("out", help="the file for ngflash, e.g. c_clean.3c1")
    cmds["areaimage"].add_argument("--at", required=True, help="flash address in hex, a 64 KB boundary (C: is 02400000)")
    cmds["areaimage"].add_argument("--mcu", help="MCU file whose fields to use (default: nem440.3c1, found as ngflash finds it)")
    cmds["areaimage"].add_argument("--dir", help="folder to look in first for the Nokia files")
    cmds["areaimage"].add_argument("data", help="raw bytes to write, whole 64 KB sectors")
    cmds["areaimage"].add_argument("out")
    for name in ("run", "restore", "image"):
        c = cmds[name]
        c.add_argument("--ppm", required=True, help="the language pack the phone has, e.g. nem440.303 (name or path)")
        c.add_argument("--mcu", help="MCU file (default: nem440.3c1, found as ngflash finds it)")
        c.add_argument("--dir", help="folder to look in first for the Nokia files")
    for name in ("run", "restore"):
        c = cmds[name]
        c.add_argument("--yes-flash", action="store_true", help="do not ask before writing")
        c.add_argument("--backend", choices=("auto", "d2xx", "winusb"), default="auto")
        c.add_argument("--dll", help="D2XX DLL for --backend d2xx")
        c.add_argument("--log", help=argparse.SUPPRESS)
        c.add_argument("-v", "--verbose", action="store_true", help="show every step and the ngflash detail on screen, as in the log")
    for name in ("run", "image", "parse"):
        cmds[name].add_argument("--area", action="append", help="pm, 770000, c, or START-END in hex; repeat (default: pm)")
    cmds["run"].add_argument("--out", required=True, help="folder for the dump (kept between runs)")
    cmds["run"].add_argument("--seconds", type=int, default=40, help="capture time per power-on (default 40)")
    cmds["run"].add_argument("--no-restore", action="store_true", help="leave the dumper on the phone at the end")
    cmds["image"].add_argument("--restore", action="store_true", help="the restore image instead")
    cmds["image"].add_argument("out")
    cmds["parse"].add_argument("--out", required=True)
    cmds["parse"].add_argument("captures", nargs="+")
    args = p.parse_args()
    try:
        {"run": cmd_run, "restore": cmd_restore, "image": cmd_image, "parse": cmd_parse, "areaimage": cmd_areaimage,
         "cdrive": cmd_cdrive}[args.cmd](args)
    except DumpError as e:
        print("FAIL:", e)
        sys.exit(1)
    except Exception as e:
        if type(e).__name__ == "BoxError":
            print("FAIL:", e)
            sys.exit(1)
        raise


if __name__ == "__main__":
    main()
