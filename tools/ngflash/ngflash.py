"""ngflash: our own N-Gage (NEM-4) and N-Gage QD (RH-29) flasher for the
UFS3 / Twister box.

Commands (phone on the flash cable, UFS closed):
  probe  boot ROM hello, secondary loader, flash chip report. Writes nothing.
  msid   probe, then the flash algorithm (with a correct chip table), the
         image signature and the phone's MSID. Writes nothing.
  faid   compute the FAID for an MSID offline (no box needed).
  erase  msid, then the FAID and the erase of the image's flash areas.
         DESTROYS the phone's firmware. For already dead phones only.
  flash  msid, FAID, then erase and program the MCU file and any --ppm
         files, then the P_Data step (message 18) as UFS does. DESTROYS the
         phone's firmware. For dead phones only.
  finish msid, FAID, then only the P_Data step (message 18).
  format msid, FAID, then erase the C: drive (0x02400000-0x027EFFFF) so the
         phone formats it at the next start (white screen from a full C:).

The FAID is computed from the MSID the phone reports (faid.py, ported from
UFS), so --msid and --faid are optional. If given, they are checked against
the phone and the computed value before anything is written.

Nokia files and the box driver are found automatically (see README.md):
  py ngflash.py msid
  py ngflash.py flash --ppm nem440.303

An N-Gage QD needs its own files; --qd takes RH2946.0C1 as the MCU file:
  py ngflash.py msid --qd
Nothing is erased when the phone has a flash chip the algorithm does not know.

The phone is switched off at the end of every command.

On screen each command shows short steps, a progress bar for erasing and
programming and an OK/FAIL line at the end; the log file (ngflash-*.log)
keeps every box byte, frame and status. --verbose shows that detail on
screen too.
"""

import argparse
import os
import sys
import time

import ui
from faid import faid_from_msid, format_faid, self_test
from ufsbox import BoxError, Ftdi, PicoSerial, PyFtdiBox, UfsBox

ALGORITHM = "s2_amd_b.fia"  # what UFS 2.0.3 loads for these phones [LOG]


class Phone:
    """A model: the ASIC ID its boot ROM answers and Nokia's files for it."""

    def __init__(self, name, asic, loader, algorithm, mcu, folder):
        self.name, self.asic, self.loader, self.algorithm, self.mcu, self.folder = name, asic, loader, algorithm, mcu, folder


NEM4 = Phone("N-Gage (NEM-4)", 0x0082, "w2_2nd.fia", ALGORITHM, "nem440.3c1", "NEM-4")
# [DEV] w3_amd.fia runs on a QD and reads its MSID; its name is the one in
# the QD's MCU file (C3, "WD2 ALGORITHM").
RH29 = Phone("N-Gage QD (RH-29)", 0x1081, "w3_2nd.fia", "w3_amd.fia", "RH2946.0C1", "RH-29")


def nokia_header(data):
    """Parse the A0/A1/A2 header. Returns (fields dict, payload offset)."""
    hlen = int.from_bytes(data[1:5], "big")
    count = int.from_bytes(data[5:9], "big")
    o = 9
    fields = {}
    for _ in range(count):
        tag, ln = data[o], data[o + 1]
        fields.setdefault(tag, data[o + 2 : o + 2 + ln])
        o += 2 + ln
    if o != 5 + hlen:
        raise ValueError("header fields do not fill the header")
    return fields, 5 + hlen


def read_header(path):
    with open(path, "rb") as fh:
        return nokia_header(fh.read(65536))[0]


def phone_of(mcu_file):
    """The phone an MCU file is for, by the ASIC IDs in its D4 field. The
    QD's file names 0082 as well as 1080 and 1081 [FILE]."""
    ids = read_header(mcu_file).get(0xD4, b"")
    return RH29 if b"\x10\x81" in (ids[i : i + 2] for i in range(0, len(ids), 2)) else NEM4


def build_loader(files_dir, mcu_file, asic_id):
    phone = phone_of(mcu_file)
    if asic_id != phone.asic:
        other = {NEM4.asic: " It is an N-Gage: leave out --qd.", RH29.asic: " It is an N-Gage QD: use --qd."}.get(asic_id, "")
        raise BoxError("%s is for the %s, but this phone answers ASIC ID %04X.%s"
                       % (os.path.basename(mcu_file), phone.name, asic_id, other))
    name = phone.loader
    try:
        with open(os.path.join(files_dir, name), "rb") as fh:
            fia = fh.read()
    except FileNotFoundError:
        raise BoxError("the %s needs %s, which is not in %s" % (phone.name, name, files_dir))
    _, off = nokia_header(fia)
    payload = fia[off:]
    cb = read_header(mcu_file)[0xCB]
    if len(cb) != 32:
        raise ValueError("MCU file has no 32-byte CB field")
    body = cb + payload[32:]
    # Seen in the capture: FF FF FF, u16 BE length, loader. [FILE]
    return name, b"\xff\xff\xff" + len(body).to_bytes(2, "big") + body


def chip_records(rec):
    """The 0x35-byte flash report: 9-byte records <chip select> <8-byte ID>,
    ended by FF. Returns [(cs, id8)] for chips that answered 0001."""
    out = []
    for i in range(0, len(rec) - 8, 9):
        cs = rec[i]
        if cs == 0xFF:
            break
        ident = rec[i + 1 : i + 9]
        if ident[0:2] == b"\x01\x00":
            out.append((cs, ident))
    return out


PART_TABLE = 68  # in the algorithm's payload, plain: 16 bytes a part, ended by 1111/1111


def known_parts(fia):
    """The flash parts an algorithm file lists, as (maker, device)."""
    p = fia[nokia_header(fia)[1] :]
    parts = []
    for o in range(PART_TABLE, len(p) - 15, 16):
        part = (int.from_bytes(p[o : o + 2], "little"), int.from_bytes(p[o + 2 : o + 4], "little"))
        if part == (0x1111, 0x1111):
            return parts
        parts.append(part)
        if len(parts) > 64:
            break
    raise BoxError("the algorithm file has no list of flash parts where it is expected")


# A part no algorithm file lists: the QD's second chip, Spansion's S29NS064J
# (0001 277E 2702) [DS]. It goes into the row of another 8 MB part, 0001 267E,
# whose parameters 257E and 437E share. [DEV] With it w3_amd.fia erases and
# programs that chip; without it the erase answers 94 02 07.
ADDED_PARTS = {(0x0001, 0x277E): (0x0001, 0x267E)}


def add_part(payload, part, row):
    """Puts part into row's place in the algorithm's list."""
    for o in range(PART_TABLE, PART_TABLE + 16 * 64, 16):
        if payload[o : o + 4] == b"".join(x.to_bytes(2, "little") for x in row):
            payload[o : o + 4] = b"".join(x.to_bytes(2, "little") for x in part)
            return
    raise BoxError("the algorithm does not list %04X %04X, whose row %04X %04X needs" % (row + part))


def build_algorithm(files_dir, mcu_file, rec):
    """The 0x0C upload: u16 BE length, then the algorithm with the MCU file's
    CB block over its first 32 bytes and the chip table at 32.

    Chip table (from the capture and the template in the file): byte 32 =
    number of chips - 1, byte 33 = 0, then one 8-byte entry per chip, copied
    from the flash report. UFS 2.0.3 copied the third entry 4 bytes late
    (02 25 40 00 06 00 00 01); here every entry is the chip's own ID. After
    the entries the template has FF FF FF FF; UFS wrote 00 00 FF FF FF FF
    FF FF there [HYP: the algorithm reads only count + 1 entries, so this
    slot should not matter; we follow the template]."""
    fia = open(os.path.join(files_dir, phone_of(mcu_file).algorithm), "rb").read()
    _, off = nokia_header(fia)
    payload = bytearray(fia[off:])
    cb = read_header(mcu_file)[0xCB]
    chips = chip_records(rec)
    if not 1 <= len(chips) <= 3:
        raise BoxError("unexpected flash report: %d chips" % len(chips))
    table = bytes([len(chips) - 1, 0]) + b"".join(c[1] for c in chips) + b"\xff\xff\xff\xff"
    table = table.ljust(34, b"\x00")
    parts = known_parts(fia)
    for _, ident in chips:
        part = (int.from_bytes(ident[0:2], "little"), int.from_bytes(ident[2:4], "little"))
        if part not in parts and part in ADDED_PARTS:
            add_part(payload, part, ADDED_PARTS[part])
    payload[0:32] = cb
    payload[32:66] = table
    return bytes(len(payload).to_bytes(2, "big") + payload), chips


def check_chips(files_dir, mcu_file, rec, steps):
    """Raises unless the algorithm lists (or ADDED_PARTS adds) every flash chip
    that steps would erase. It cannot erase or program others; finding out halfway
    would leave the phone with half a firmware."""
    name = phone_of(mcu_file).algorithm
    with open(os.path.join(files_dir, name), "rb") as fh:
        parts = known_parts(fh.read())
    parts += [new for new, row in ADDED_PARTS.items() if row in parts]
    # A chip's select is the top byte of its address; a chip above 16 MB
    # does not occur, and the next one starts 32 MB on.
    chips = {cs: (int.from_bytes(i[0:2], "little"), int.from_bytes(i[2:4], "little")) for cs, i in chip_records(rec)}
    for cs in sorted({st >> 24 for st, _ in steps}):
        if cs not in chips:
            raise BoxError("no flash chip answers at 0x%08X: nothing erased" % (cs << 24))
        if chips[cs] not in parts:
            raise BoxError("%s does not list the flash chip at 0x%08X (%04X %04X), so it probably cannot erase or write it: nothing erased"
                           % ((name, cs << 24) + chips[cs]))


def erase_steps(areas):
    """UFS's erase steps for each C8 area (seen in the capture): ranges of up
    to 128 KB, the first one starting at the area start, the next ones at
    128 KB boundaries (0x10000-0x2FFFF, then 0x20000-0x3FFFF, ...)."""
    steps = []
    for start, end in areas:
        s = start
        while s <= end:
            e = min(s + 0x1FFFF, end)
            steps.append((s, e))
            s = (e + 1) & ~0x1FFFF
            if s <= steps[-1][0]:
                s = e + 1
    return steps


def image_areas(paths):
    areas = []
    for p in paths:
        c8 = read_header(p).get(0xC8)
        if not c8:
            raise BoxError("%s has no C8 (flash areas) field" % p)
        for i in range(0, len(c8) - 7, 8):
            a = (int.from_bytes(c8[i : i + 4], "big"), int.from_bytes(c8[i + 4 : i + 8], "big"))
            if a not in areas:
                areas.append(a)
    return areas


class Session:
    def __init__(self, args, kind):
        self.args = args
        log_path = args.log or "ngflash-%s-%s.log" % (kind, time.strftime("%Y%m%d-%H%M%S"))
        self.log_path = log_path
        self.logf = open(log_path, "w")
        self.t0 = time.time()
        self.f = None
        self.box = None
        self.ui = ui.Console(getattr(args, "verbose", False))

    def log(self, msg):
        """Into the log file; on screen only with --verbose."""
        line = "%9.3f %s" % (time.time() - self.t0, msg)
        self.ui.detail(line)
        self.logf.write(line + "\n")
        self.logf.flush()

    def step(self, msg):
        """A short step line on screen (and in the log)."""
        self.log(msg)
        self.ui.step(msg)

    def warn(self, msg):
        self.log("warning: " + msg)
        if not self.ui.verbose:
            self.ui.warn(msg)

    def open(self):
        self.f = open_box(self.args, self.log)
        self.box = UfsBox(self.f, self.log)

    def close(self):
        if self.box:
            self.log("switching the phone off")
            try:
                self.box.repower_off()
            except BoxError as e:
                self.log("power-off sequence: %s" % e)
        if self.f:
            self.f.close()
        self.logf.close()
        if self.ui.bar:
            self.ui.bar.abort()
        if not getattr(self, "silent", False):
            print("log written to", self.log_path)

    def ack(self, what):
        """After each algorithm step UFS reads register 0x22 (1 byte); it was
        always 00 in the capture."""
        v, st = self.box.read(0xFF, 0x22, 1)
        if v != b"\x00":
            raise BoxError("%s: phone answered %s (status %02x)" % (what, v.hex(), st))

    def probe(self):
        a = self.args
        box = self.box
        self.f.reset()
        self.f.timeouts(1000, 1000)
        self.step("Connecting to the box ...")
        self.log("identifying the box (as UFS does on connect)")
        box.identify()
        self.log("box idle mode")
        box.repower_off()
        box.idle_mode()
        self.log("session start")
        self.step("Starting the phone in flash mode ...")
        box.session_start()
        asic = box.boot_rom_hello()
        self.log("boot ROM answered, ASIC ID %04X" % asic)
        name, loader = build_loader(a.files, a.mcu, asic)
        self.log("sending %s (%d bytes)" % (name, len(loader)))
        box.send(0x80, loader)
        r = box._rx(2, 15.0)
        if len(r) != 2 or r[1] != 0x72:
            raise BoxError("no answer after loader upload: %s" % r.hex())
        box.wait_status((0xA3,), 15.0)
        self.log("loader running")
        box.read(0xFF, 0x82, 1)
        box.read(0xFF, 0x80, 1)
        box.wait_status((0xA3,), 5.0)
        box.read(0xFF, 0x82, 1)
        b1, _ = box.read(0x00, 0xFF, 1)
        b2, _ = box.read(0x00, 0xFF, 2)
        rec, _ = box.read(0x00, 0xFF, 0x35)
        self.log("loader reply %s %s" % (b1.hex(), b2.hex()))
        self.log("flash report %s" % rec.hex())
        for i in range(0, 36, 9):
            cs = rec[i]
            w = [int.from_bytes(rec[i + 1 + 2 * k : i + 3 + 2 * k], "little") for k in range(4)]
            self.log("  chip select %d at 0x%08X: %04X %04X %04X %04X" % (cs, cs * 0x01000000, *w))
        chips = [rec[i] for i in range(0, 36, 9) if rec[i + 1:i + 3] not in (b"\x00\x00", b"\xff\xff")]
        self.step("Phone answered: ASIC %04X, flash chips on chip selects %s" % (asic, ", ".join(str(c) for c in chips) or "none"))
        return rec

    def algorithm(self, rec):
        a = self.args
        box = self.box
        algo, chips = build_algorithm(a.files, a.mcu, rec)
        name = phone_of(a.mcu).algorithm
        self.log("chip table for %s: %s" % (name, " ".join(c[1].hex() for c in chips)))
        box.wait_status((0xC3,), 5.0)
        self.log("sending %s (%d bytes)" % (name, len(algo)))
        box.send(0x0C, algo)
        r = box._rx(2, 30.0)
        if len(r) != 2 or r[1] != 0x72:
            raise BoxError("no answer after algorithm upload: %s" % r.hex())
        # In the capture: C3 for about 6 s, then 83 when the algorithm runs.
        box.wait_status((0x83,), 30.0)
        self.ack("algorithm start")
        self.log("algorithm running")
        sig = read_header(a.mcu).get(0xD3)
        if not sig or len(sig) != 64:
            raise BoxError("MCU file has no 64-byte D3 signature")
        self.log("message 17 (image signature)")
        box.message(0x17, sig)
        self.ack("signature")
        self.step("Reading the phone's MSID ...")
        self.log("message 16 (read MSID)")
        box.message(0x16, bytes(7))
        reply = b""
        for _ in range(64):
            v, _ = box.read(0xFF, 0x80, 1)
            if not reply and v != b"\x96":
                continue  # UFS read a 00 before the 96 [CAPTURE]
            reply += v
            if len(reply) == 15:
                break
        if len(reply) != 15:
            raise BoxError("no MSID reply (got %s)" % reply.hex())
        msid = reply[1:14]
        if (0xFF - sum(msid)) & 0xFF != reply[14]:
            raise BoxError("MSID reply checksum wrong: %s" % reply.hex())
        self.log("MSID %s" % msid.hex().upper())
        try:
            dec, f = faid_from_msid(msid)
            self.log("decoded MSID %s, FAID %s" % (dec.hex().upper(), format_faid(f)))
            self.ui.step("MSID %s, FAID %s" % (msid.hex().upper(), format_faid(f)))
        except ValueError as e:
            self.log("cannot compute the FAID: %s" % e)
            self.ui.step("MSID %s" % msid.hex().upper())
            self.warn("cannot compute the FAID: %s" % e)
        return msid


def _erase_step(self, st, en):
    box = self.box
    t = time.time()
    box.message(0x12, st.to_bytes(4, "big") + en.to_bytes(4, "big"))
    box.read(0xFF, 0x0A, 1)
    box.wait_status((0xE3,), 30.0, poll_s=0.002)
    box.message(0x04)
    self.ack("erase end")
    res, _ = box.read(0xFF, 0xB4, 3)
    self.log("erase 0x%08X-0x%08X: %s in %.2f s" % (st, en, res.hex(), time.time() - t))
    if res != b"\x94\x00\xff":
        raise BoxError("erase failed at 0x%08X: %s" % (st, res.hex()))


Session.erase_step = _erase_step


def _program_block(self, block, ready, mode_byte=0x7D, quiet=False):
    """Send one block as UFS does. ready: what the previous answer said
    (status bit 0x40). Returns the new ready flag."""
    box = self.box
    if not ready:
        box.wait_status_mask(0x40, 0x40, 3000)
    pkt = program_packet(block, mode_byte)
    if quiet:
        box.f.write(pkt)
        r = box.f.read(2, 8.0)
    else:
        box.f.write(pkt)
        r = box.f.read(2, 8.0)
        self.log("block 0x%08X (%d bytes): answer %s" % (int.from_bytes(block[1:5], "big"), len(block) - 10, r.hex()))
    if len(r) != 2 or r[1] != 0x72 or not (r[0] & 0x80):
        raise BoxError("write error at 0x%08X: box answered %s" % (int.from_bytes(block[1:5], "big"), r.hex()))
    return bool(r[0] & 0x40)


Session.program_block = _program_block


def _p_data(self):
    """What UFS does after the last block when its P_Data options are off
    (the default; routine 0x4A28A8, called from 0x4A6636): wait until the
    status has bit 0x40, send algorithm message 18 with no parameters
    (74 22 00 00 02 18 FF), wait until bit 0x40 clears (at most 1000 polls,
    else UFS reports "Per 2"), then read one byte of register 0x2A (the
    message flags 0x22 + 8). UFS only checks that the read is answered."""
    box = self.box
    self.step("Finishing (P_Data) ...")
    for attempt in (1, 2):
        box.wait_status_mask(0x40, 0x40, 1000)
        self.log("message 18 (P_Data)")
        box.send(0x22, bytes([0x18, 0xFF]))
        r = box._rx(2, 10.0)
        if len(r) != 2 or r[1] != 0x72:
            raise BoxError("P_Data: no answer to message 18 (%s), UFS: Per 1" % r.hex())
        self.log("P_Data: box answered %s" % r.hex())
        try:
            st = box.wait_status_mask(0x40, 0x00, 1000)
            self.log("P_Data: status %02x" % st)
            break
        except BoxError as e:
            # Seen once right after programming (2026-12-21): the box answered
            # E3 and the status never left E3, so the phone did not take the
            # message; sent alone later (finish) it worked. UFS would stop
            # here with "Per 2"; ngflash waits and sends it once more.
            if attempt == 2:
                raise BoxError("P_Data: %s (UFS: Per 2). Run: py ngflash.py finish" % e)
            self.warn("P_Data: %s; phone did not take message 18, sending it again in 1 s (not UFS)" % e)
            time.sleep(1.0)
    v, st = box.read(0xFF, 0x2A, 1)
    self.log("P_Data: register 2A = %s (status %02x)" % (v.hex(), st))
    # Not part of UFS: show how the phone finishes, for the log.
    try:
        box.wait_status((0xE3,), 30.0, poll_s=0.01)
    except BoxError as e:
        self.log("P_Data: %s" % e)
    for reg, n in ((0x22, 1), (0xB4, 3)):
        v, st = box.read(0xFF, reg, n)
        self.log("after P_Data: register %02X = %s (status %02x)" % (reg, v.hex(), st))


Session.p_data = _p_data


def image_blocks(path):
    """All 0x14 flash blocks of an image file, verbatim, in file order.
    The 0x25 Bluetooth firmware block and its 0x20 chunks are skipped: they
    go to the Bluetooth module's own flash, which the main flash erase does
    not touch (UFS also has a "BT MCM Image Found & Skipped" path). The QD's
    file has a 0x21 block instead, its chunks between the 0x14 blocks."""
    d = open(path, "rb").read()
    o = 5 + int.from_bytes(d[1:5], "big")
    while o < len(d):
        t = d[o]
        if t == 0x14:
            ln = int.from_bytes(d[o + 6 : o + 9], "big")
            blk = d[o : o + 10 + ln]
            if (0xFF - sum(blk[1:9])) & 0xFF != blk[9] or (-sum(blk[10:])) & 0xFF != blk[5]:
                raise BoxError("%s: checksum error in block at file offset 0x%x" % (path, o))
            yield blk
            o += 10 + ln
        elif t == 0x25:
            o += 15
        elif t == 0x21:
            o += 6
        elif t == 0x20:
            o += 6 + int.from_bytes(d[o + 1 : o + 5], "big")
        else:
            raise BoxError("%s: unknown block type %02x at 0x%x" % (path, t, o))


def program_packet(block, mode_byte=0x7D):
    """The box packet UFS 2.0.3 builds for one 0x14 block (read from its
    unpacked code, routine at 0x4A5BC6; see UFS-FLASHING-FINDINGS.md):
      7D M 00 0A 00            box command, M = speed byte (0x7D for the
                               speed setting that gives 74 22 messages)
      14 aaaa dck lll hck      the block header from the file, unchanged
      01 L2 M L1 L0 C2         L = data length + 1, M again between L2 and L1
      data                     the block data
      5A                       end mark
    The box answers <status> 72; status bit 0x80 must be set, and bit 0x40
    says whether the box can take the next block at once (else UFS polls
    77 FF 40 until bit 0x40 is set)."""
    n = len(block) - 10 + 1
    head = bytes([0x7D, mode_byte, 0x00, 0x0A, 0x00]) + block[:10]
    mid = bytes([0x01, (n >> 16) & 0xFF, mode_byte, (n >> 8) & 0xFF, n & 0xFF, 0xC2])
    return head + mid + block[10:] + b"\x5a"


def open_box(args, log):
    """Open the box. auto tries the FTDI driver (d2xx) first, then WinUSB, so
    it works whichever driver is installed for the box."""
    tries = ("d2xx", "winusb") if args.backend == "auto" else (args.backend,)
    errors = []
    for kind in tries:
        try:
            if kind == "pico":
                f = PicoSerial(getattr(args, "port", None))
            else:
                f = Ftdi(args.dll or "ftd2xx.dll") if kind == "d2xx" else PyFtdiBox()
        except (OSError, ImportError, AttributeError) as e:
            errors.append("%s: not available (%s)" % (kind, e))
            continue
        try:
            f.open(0)
        except BoxError as e:
            errors.append("%s: %s" % (kind, e))
            continue
        log("box opened with %s" % kind)
        return f
    raise BoxError("cannot open the box. Is it plugged in, powered, and UFS closed?\n  " + "\n  ".join(errors))


SEARCH_DIR = None  # --dir


def search_dirs():
    """Folders searched for Nokia files when no path is given, in order:
    --dir if given, NEM-4 and RH-29 next to ngflash.py, then the Phoenix
    folders."""
    here = os.path.dirname(os.path.abspath(__file__))
    phoenix = [os.path.join(os.path.expanduser("~"), "Downloads", "SarasSoft", "UFS", "Phoenix"),
               r"C:\Phoenix", r"C:\Program Files\Nokia\Phoenix", r"C:\Program Files (x86)\Nokia\Phoenix"]
    dirs = ([SEARCH_DIR] if SEARCH_DIR else []) + [os.path.join(here, p.folder) for p in (NEM4, RH29)]
    for ph in phoenix:
        dirs += [os.path.join(ph, "FLASH")] + [os.path.join(ph, "Products", p.folder) for p in (NEM4, RH29)]
    seen, out = set(), []
    for d in dirs:
        k = os.path.normcase(os.path.abspath(d))
        if k not in seen and os.path.isdir(d):
            seen.add(k)
            out.append(d)
    return out


def find_file(name, what):
    """name as given if it exists, else the first match in search_dirs()."""
    if os.path.isfile(name):
        return name
    if os.path.dirname(name) == "":
        for d in search_dirs():
            p = os.path.join(d, name)
            if os.path.isfile(p):
                return p
    raise BoxError("%s %s not found. Looked in:\n  %s\nGive the full path, set the folder with --dir, or copy the file into NEM-4 (a QD's: RH-29) next to ngflash.py."
                   % (what, name, "\n  ".join(search_dirs()) or "(no folders)"))


def resolve_files(args):
    """Fill in --files, --mcu and --image so the commands work without paths."""
    global SEARCH_DIR
    if args.dir:
        if not os.path.isdir(args.dir):
            raise BoxError("--dir %s is not a folder" % args.dir)
        SEARCH_DIR = args.dir
    phone = RH29 if getattr(args, "qd", False) else NEM4
    if args.mcu:
        args.mcu = find_file(args.mcu, "MCU file")
        if phone is RH29 and phone_of(args.mcu) is not RH29:
            raise BoxError("--qd: %s is not for the %s" % (os.path.basename(args.mcu), RH29.name))
        phone = phone_of(args.mcu)
    loaders = (phone.loader, phone.algorithm)
    if args.files:
        for n in loaders:
            if not os.path.isfile(os.path.join(args.files, n)):
                raise BoxError("%s not found in --files folder %s" % (n, args.files))
    else:
        for d in search_dirs():
            if all(os.path.isfile(os.path.join(d, n)) for n in loaders):
                args.files = d
                break
        else:
            here = os.path.join(os.path.dirname(os.path.abspath(__file__)), phone.folder)
            raise BoxError("Nokia's files are missing, and may not come with this tool:\n"
                           "  %s (in UFS: Phoenix\\FLASH)\n"
                           "  %s and the PPM file (in Phoenix: Products\\%s)\n"
                           "Copy them to %s, or name their folder with --dir.\nLooked in:\n  %s"
                           % (", ".join(loaders), phone.mcu, phone.folder, here, "\n  ".join(search_dirs()) or "(none of the usual folders exist)"))
    if not args.mcu:
        args.mcu = find_file(phone.mcu, "MCU file")
    if getattr(args, "image", None):
        args.image = [find_file(p, "image file") for p in args.image]
    if getattr(args, "verbose", False):
        print("files: loaders from %s, MCU %s%s" % (args.files, args.mcu, "".join(", " + p for p in (getattr(args, "image", None) or []))))


def confirm(flag, question):
    """True if the --yes flag was given or the user answers y or yes. Asks
    even when stdin is not a console (Git Bash and some IDE terminals run
    Python without one)."""
    if flag:
        return True
    try:
        answer = input("%s Go on? [y/N] " % question)
    except EOFError:
        return False
    return answer.strip().lower() in ("y", "yes", "j", "ja")


def check_files(args, extra=()):
    base = (os.path.join(args.files, phone_of(args.mcu).loader), args.mcu)
    for need in base + tuple(extra):
        if not os.path.isfile(need):
            raise BoxError("file not found: %s" % need)


def parse_ids(args):
    """Check the optional --msid/--faid arguments; returns (msid, faid), each None if not given."""
    want_msid = bytes.fromhex(args.msid) if args.msid else None
    faid = bytes.fromhex(args.faid.replace("-", "")) if args.faid else None
    if want_msid is not None and len(want_msid) != 13:
        raise BoxError("--msid must be 13 bytes (26 hex digits)")
    if faid is not None and len(faid) != 12:
        raise BoxError("--faid must be 12 bytes (24 hex digits)")
    if want_msid is not None and faid is not None and faid_from_msid(want_msid)[1] != faid:
        raise BoxError("--faid %s does not belong to --msid %s (computed %s)" % (format_faid(faid), args.msid.upper(), format_faid(faid_from_msid(want_msid)[1])))
    return want_msid, faid


def unlock(s, args, rec):
    """Algorithm, MSID check and FAID (message 1B). Raises before anything is
    written if the phone does not match --msid/--faid."""
    want_msid, faid = parse_ids(args)
    msid = s.algorithm(rec)
    if want_msid is not None and msid != want_msid:
        raise BoxError("this phone's MSID is %s, not %s: stopping" % (msid.hex().upper(), args.msid.upper()))
    try:
        computed = faid_from_msid(msid)[1]
    except ValueError as e:
        raise BoxError("cannot compute the FAID for this phone (%s); stopping" % e)
    if faid is not None and faid != computed:
        raise BoxError("--faid %s is not this phone's FAID %s: stopping" % (format_faid(faid), format_faid(computed)))
    s.step("Unlocking the flash (FAID) ...")
    s.log("message 1B (FAID %s)" % format_faid(computed))
    s.box.message(0x1B, computed)
    s.ack("FAID")
    return s.box


def cmd_faid(args):
    for m in args.msids:
        try:
            dec, f = faid_from_msid(bytes.fromhex(m))
        except ValueError as e:
            raise BoxError("MSID %s: %s" % (m, e))
        print("MSID %s  decoded %s  FAID %s" % (m.upper(), dec.hex().upper(), format_faid(f)))


def cmd_probe(args):
    check_files(args)
    s = Session(args, "probe")
    try:
        s.open()
        s.probe()
        s.ui.step("OK")
    finally:
        s.close()


# FBUS on the phone's own software, through the box. [TESTED] After the
# box's power-on sequence (UfsBox.repower_off) the FTDI is a plain UART on
# the phone's FBUS line at 115200, and the phone runs from its flash. The
# phone's frames reach the PC at once, but the PC's reach the phone only
# after the FTDI's 115200 divisor is set again (why is [OPEN]). Frames are
# UFS's own (its templates at 0x55BBC8, docs/FLASHING.md 12.8): 1E, to,
# from, type, u16 length, payload, frames left 01, sequence, padding to an
# even length, then the XOR of the even and of the odd bytes.
FBUS_PHONE, FBUS_PC = 0x00, 0x10
PHONE_MODES = {1: "normal", 4: "test", 5: "local (service: no user interface)"}


def fbus_frame(msg_type, payload, seq):
    body = bytes(payload) + bytes((0x01, seq & 0xFF))
    f = bytes((0x1E, FBUS_PHONE, FBUS_PC, msg_type, len(body) >> 8, len(body) & 0xFF)) + body
    if len(f) % 2:
        f += b"\x00"
    a = b = 0
    for i in range(0, len(f), 2):
        a ^= f[i]
        b ^= f[i + 1]
    return f + bytes((a, b))


def fbus_frames(data):
    """Split received bytes into (type, payload) of the phone's frames."""
    out = []
    i = 0
    while True:
        i = data.find(b"\x1e", i)
        if i < 0 or i + 6 > len(data):
            return out
        n = data[i + 4] << 8 | data[i + 5]
        end = i + 6 + n + (n & 1) + 2
        f = data[i:end]
        if len(f) == end - i and data[i + 1] in (FBUS_PC, 0xFF):
            a = b = 0
            for k in range(0, len(f) - 2, 2):
                a ^= f[k]
                b ^= f[k + 1]
            if (a, b) == (f[-2], f[-1]):
                out.append((f[3], f[6:6 + n - 2]))
                i = end
                continue
        i += 1


class Fbus:
    def __init__(self, s):
        self.s = s
        self.seq = 0x40

    def rx(self, seconds):
        end = time.time() + seconds
        got = b""
        while time.time() < end:
            d = self.s.f.read(4096, 0.05)
            if d:
                got += d
        return got

    def send(self, msg_type, payload):
        self.seq = 0x40 | ((self.seq + 1) & 7)
        # UFS sends 128 x 0x55 first so that the phone's UART finds the rate.
        self.s.f.write(b"\x55" * 128 + fbus_frame(msg_type, payload, self.seq))

    def frames(self, seconds, until=None):
        """Frames from the phone for up to `seconds` (or until one of type
        `until` came), each ACKed as FBUS wants (type 0x7F, payload: its
        type and sequence & 7); unACKed, the phone sends every frame three
        times and falls behind [TESTED]. Returns (type, payload)."""
        got = []
        buf = b""
        end = time.time() + seconds
        while time.time() < end:
            d = self.s.f.read(4096, 0.03)
            if not d:
                continue
            buf += d
            while True:
                i = buf.find(b"\x1e")
                if i < 0:
                    buf = b""
                    break
                buf = buf[i:]
                if len(buf) < 6:
                    break
                n = buf[4] << 8 | buf[5]
                size = 6 + n + (n & 1) + 2
                if len(buf) < size:
                    break
                f = buf[:size]
                a = b = 0
                for k in range(0, size - 2, 2):
                    a ^= f[k]
                    b ^= f[k + 1]
                if (a, b) != (f[-2], f[-1]) or f[1] not in (FBUS_PC, 0xFF) or n < 2:
                    buf = buf[1:]
                    continue
                buf = buf[size:]
                if f[3] == 0x7F:
                    continue
                got.append((f[3], f[6:6 + n - 2]))
                ack = bytes((0x1E, FBUS_PHONE, FBUS_PC, 0x7F, 0x00, 0x02, f[3], f[6 + n - 1] & 7))
                a = b = 0
                for k in range(0, 8, 2):
                    a ^= ack[k]
                    b ^= ack[k + 1]
                self.s.f.write(ack + bytes((a, b)))
            if until is not None and any(t == until for t, _ in got):
                break
        return got

    def ask(self, msg_type, payload, seconds=2.0):
        """Send one ISI request and return the payloads of the answers of
        the same type."""
        self.send(msg_type, payload)
        return [p for t, p in self.frames(seconds, until=msg_type) if t == msg_type]

    def mode(self, tries=3):
        """Mode read (type 0x15, 00 06 00 02 00 00): the answer's payload is
        06 27 00 65 m m; None if the phone does not answer."""
        for _ in range(tries):
            for p in self.ask(0x15, (0x00, 0x06, 0x00, 0x02, 0x00, 0x00), 3.0):
                if len(p) >= 5 and p[1:4] == b"\x27\x00\x65":
                    return p[4]
        return None


# The PhoNet resources a NEM-4 answers over FBUS (phone C, 2026-12-22,
# docs/FLASHING.md 12.10): all ENOS servers. Normal mode starts the
# cellular ones on top and drops 0x59.
RESOURCES_LOCAL = (0x08, 0x09, 0x0B, 0x14, 0x15, 0x17, 0x19, 0x1B, 0x1C, 0x1F, 0x23,
                   0x35, 0x38, 0x3A, 0x3E, 0x43, 0x53, 0x54, 0x59)
RESOURCES_NORMAL = tuple(sorted(set(RESOURCES_LOCAL) - {0x59} | {
    0x01, 0x02, 0x03, 0x06, 0x07, 0x0A, 0x16, 0x31, 0x32, 0x3C, 0x60}))


def diag_resources(s, fb, expected, full):
    """Ask each resource for its ISI version (common message F0 12, read
    only). Returns the set that answered. Resources 0xE0 and up are never
    asked: requests there made a phone restart (FLASHING.md 12.10)."""
    there = set()
    for r in (range(0xE0) if full else expected):
        if r == 0x7F:
            continue
        ans = fb.ask(r, (0x00, 0x06, 0x00, 0xF0, 0x12, 0x00), 0.6)
        if any(len(p) >= 5 and p[3] == 0xF0 for p in ans):
            there.add(r)
    missing = sorted(set(expected) - there)
    extra = sorted(there - set(expected))
    s.ui.step("  %d servers answer%s" % (len(there), "; missing: " + " ".join("%02X" % r for r in missing) if missing else ""))
    s.log("  %d resources answer; missing against phone C's list: %s; extra: %s" % (
        len(there), " ".join("%02X" % r for r in missing) or "none",
        " ".join("%02X" % r for r in extra) or "none"))
    return there


def diag_readings(s, fb):
    """Read-only requests from gnokii's DCT4 driver ([HYP] for the N-Gage;
    the answers' meaning is not decoded beyond the raw bytes)."""
    for name, t, p in (("battery (0x17, 0A 02 00)", 0x17, (0, 6, 0, 0x0A, 0x02, 0x00)),
                       ("RF level (0x0A, 0B 00 02 00 00 00)", 0x0A, (0, 6, 0, 0x0B, 0, 2, 0, 0, 0))):
        ans = fb.ask(t, p)
        s.log("  %s: %s" % (name, ans[0][3:].hex(" ") if ans else "no answer"))


# ENOS's energy management server (resource 0x17) [ROM: its dispatcher at
# flash 0x515937E0 keys on resource << 8 | message]: 0x0F reads a logical
# ADC channel `count` times and answers 0x10 with the average of the raw
# 10-bit readings (handler 0x515945E4), 0x11 answers 0x12 with the value
# converted (0x51594648). Both: payload  utid 0F/11 channel count, answer
# utid 10/12 status (1 ok, 2 error) 00 value (s32, big-endian). Before
# reading, both reset the EM's measurement mode to 0 (0x515C69F4). The
# logical channels go to UEM channels through 0x515B7F40: 0, 1 > 12;
# 2 > 9; 3 > 10; 4 > 6; 5 > 1; 6 > 5; 7 > 13; 8 > 4; 9 > 2; 10 > 3;
# 11 > 7; 12 > 8 (14 and 15 are not ADC channels and are never asked).
# Names: [ROM] 0/1 VBAT (ENOS's battery check), 4 BSI, 3 read by the
# charger code (Em_chr_info.c), 10 by the radio code (Radio_func.c), 6 by
# the accessory code (Acc_local.c); [HYP] the units, from a NEM-4 on the
# Twister (docs/HARDWARE.md).
ADC_CHANNELS = (
    # logical, name, unit of the 0x11 value, check(raw, converted) or None
    (0, "VBAT", "mV", lambda r, c: 3000 <= c <= 5000),
    (1, "VBAT (second channel)", "mV", lambda r, c: 3000 <= c <= 5000),
    (2, "charger voltage [HYP]", "mV", None),
    (3, "charger current [HYP]", "mA", None),
    (4, "BSI", "", None),
    (5, "battery temperature [HYP]", "K", lambda r, c: 253 <= c <= 333),
    (6, "accessory line [HYP]", "", None),
    (7, "channel 7", "", None),
    (8, "channel 8", "", None),
    (9, "channel 9", "", None),
    (10, "radio temperature? [HYP]", "", None),
    (11, "channel 11", "", None),
    (12, "channel 12", "", None),
)


def bsi_meaning(raw):
    """ENOS's BSI bands (src/core/asic.c)."""
    if 5 <= raw <= 49:
        return "local mode (service jig)"
    if 50 <= raw <= 93:
        return "test mode"
    if 380 <= raw <= 590:
        return "Nokia battery"
    return "other"


def diag_adc(s, fb):
    """ADC readings through the EM server, logical channels 0-12. Returns
    (name, ok) checks for the channels with a range."""
    checks = []
    s.step("Reading the UEM ADC (energy management server) ...")
    for ch, name, unit, check in ADC_CHANNELS:
        vals = []
        for mid in (0x0F, 0x11):
            ans = [p for p in fb.ask(0x17, (0x00, 0x06, 0x00, mid, ch, 4), 1.5)
                   if len(p) >= 10 and p[3] == mid + 1 and p[4] == 1]
            vals.append(int.from_bytes(ans[0][6:10], "big", signed=True) if ans else None)
        raw, conv = vals
        if raw is None or conv is None:
            s.step("  %-28s no answer" % name)
            continue
        extra = ""
        if ch == 4:
            extra = "  (%s)" % bsi_meaning(raw)
        verdict = ""
        if check:
            ok = check(raw, conv)
            checks.append(("ADC %s in range" % name.split(" [")[0], ok))
            verdict = "  OK" if ok else "  OUT OF RANGE"
        s.step("  %-28s raw %4d  value %6d %s%s%s" % (name, raw, conv, unit, extra, verdict))
    return checks


def cmd_diag(args):
    """Writes no flash and presses no key. Powers the phone on through the
    box and checks, over FBUS, how far its firmware starts: whether it
    sends its start-up frames, answers the mode read, which ENOS servers
    answer in local mode, and, after a switch to normal mode, whether it
    restarts into it and starts its cellular servers. What it cannot see:
    the screen and whether Symbian's user interface runs (no FBUS answer
    depends on it). --flash adds the boot ROM, loader and flash chip
    checks of `probe` first."""
    import ngdump
    if args.flash:
        check_files(args)
        s = Session(args, "diag-flash")
        chips = []
        try:
            s.open()
            rec = s.probe()
            # [TESTED] a NEM-4 reports 0001 257E 2502 0040 (AMD-command-set
            # flash) on chip selects 0, 2 and 4; chip select 6 is empty.
            chips = [rec[i] for i in range(0, 36, 9) if rec[i + 1:i + 3] == b"\x01\x00"]
        finally:
            s.close()
    s = Session(args, "diag")
    verdicts = []
    if args.flash:
        verdicts.append(("boot ROM, loader, 3 flash chips (%s)" % " ".join(str(c) for c in chips), len(chips) == 3))
    try:
        s.open()
        s.f.reset()
        s.f.timeouts(1000, 1000)
        s.box.identify()
        s.step("Powering the phone on (FBUS pass-through) ...")
        s.box.repower_off()
        fb = Fbus(s)
        boot = fb.frames(8)
        types = sorted({t for t, _ in boot})
        s.log("start-up frames: %s" % (" ".join("%02X" % t for t in types) or "none"))
        verdicts.append(("start-up frames (D0 power-up, 15 MTC state)", 0xD0 in types and 0x15 in types))
        ngdump.set_divisor(s.f, ngdump.divisor(115200)[0])
        m = fb.mode()
        s.step("Phone mode: %s" % ("no answer" if m is None else "%d, %s" % (m, PHONE_MODES.get(m, "unknown"))))
        verdicts.append(("answers the mode read", m is not None))
        if m is None:
            raise BoxError("the phone does not answer over FBUS; its firmware does not get to ENOS's servers")
        s.step("Checking ENOS servers in mode %d ..." % m)
        there = diag_resources(s, fb, RESOURCES_NORMAL if m == 1 else RESOURCES_LOCAL, args.full)
        verdicts.append(("ENOS servers (mode %d)" % m, set(RESOURCES_NORMAL if m == 1 else RESOURCES_LOCAL) <= there))
        diag_readings(s, fb)
        if not args.no_adc:
            verdicts += diag_adc(s, fb)
        if m != 1:
            s.step("Restarting in normal mode (up to %d s) ..." % args.wait)
            fb.send(0x15, (0x00, 0x06, 0x00, 0x01, 0x01, 0x00))
            got = fb.frames(args.wait)
            restarted = any(t == 0xD0 for t, _ in got)
            m = fb.mode()
            s.log("after %d s: %s, mode %s" % (args.wait, "restarted" if restarted else "no restart seen", m))
            verdicts.append(("restarts into normal mode", m == 1))
            if m == 1:
                s.step("Checking ENOS servers in normal mode ...")
                there = diag_resources(s, fb, RESOURCES_NORMAL, args.full)
                verdicts.append(("cellular servers start", set(RESOURCES_NORMAL) <= there))
                diag_readings(s, fb)
        s.log("watching %d s for a restart or switch-off" % args.watch)
        s.ui.step("Watching for a restart or switch-off ...")
        t0 = time.time()
        lost = restarts = 0
        bar = s.ui.progress("Watching", args.watch, "s")
        while time.time() < t0 + args.watch:
            restarts += sum(1 for t, _ in fb.frames(min(15, t0 + args.watch - time.time())) if t == 0xD0)
            if fb.mode(tries=2) is None:
                lost += 1
            bar.update(done=min(args.watch, int(time.time() - t0)))
        bar.close()
        verdicts.append(("stays up (no restart, answers)", restarts == 0 and lost == 0))
        s.log("  restarts %d, unanswered mode reads %d" % (restarts, lost))
        s.log("leaving the phone on")
        s.box = None
    finally:
        for name, ok in verdicts:
            s.log("%-46s %s" % (name, "OK" if ok else "FAIL"))
        if verdicts and not s.ui.verbose:
            s.ui.step("Result:")
            s.ui.result(verdicts)
        s.close()


def cmd_normal(args):
    """Writes no flash. Power the phone on through the box, read its mode
    over FBUS and, if it is not normal, set normal mode (type 0x15,
    00 06 00 01 01 00), as UFS's "Reboot in Normal Mode" does; the phone
    restarts and is left running. On the box a phone starts in local
    (service) mode, which never starts the user interface."""
    import ngdump
    s = Session(args, "normal")
    try:
        s.open()
        s.f.reset()
        s.f.timeouts(1000, 1000)
        s.step("Connecting to the box ...")
        s.log("identifying the box (as UFS does on connect)")
        s.box.identify()
        s.step("Powering the phone on (FBUS pass-through) ...")
        s.box.repower_off()
        fb = Fbus(s)
        boot = fbus_frames(fb.rx(8))
        s.log("phone sent: %s" % (", ".join("type %02X %s" % (t, p.hex()) for t, p in boot) or "nothing"))
        ngdump.set_divisor(s.f, ngdump.divisor(115200)[0])
        m = fb.mode()
        if m is None:
            raise BoxError("the phone does not answer the mode read")
        s.step("Phone mode %d: %s" % (m, PHONE_MODES.get(m, "unknown")))
        if m == 1 and not args.force:
            s.step("OK: already in normal mode")
        else:
            s.step("Restarting in normal mode (up to %d s) ..." % args.wait)
            fb.send(0x15, (0x00, 0x06, 0x00, 0x01, 0x01, 0x00))
            ok = [p for t, p in fbus_frames(fb.rx(3)) if t == 0x15 and p[:4] == b"\x06\x27\x00\x64"]
            if not ok:
                raise BoxError("the phone did not accept the mode change")
            s.log("accepted (%s); waiting %d s for the restart" % (ok[0].hex(), args.wait))
            frames = fbus_frames(fb.rx(args.wait))
            s.log("phone sent: %s" % (", ".join("type %02X %s" % (t, p.hex()) for t, p in frames) or "nothing"))
            m = fb.mode()
            if m is None:
                raise BoxError("no answer to the mode read after the restart")
            s.log("phone mode %d: %s" % (m, PHONE_MODES.get(m, "unknown")))
            if m != 1:
                raise BoxError("the phone did not come back in normal mode")
            s.ui.step("OK: phone runs in normal mode")
        s.log("leaving the phone on")
        s.box = None
    finally:
        s.close()


def cmd_msid(args):
    check_files(args, (os.path.join(args.files, phone_of(args.mcu).algorithm),))
    s = Session(args, "msid")
    try:
        s.open()
        rec = s.probe()
        s.algorithm(rec)
        s.ui.step("OK")
    finally:
        s.close()


def erase_with_bar(s, steps, label="Erasing"):
    """Erase steps with one progress bar, in KB."""
    bar = s.ui.progress(label, sum(en - st + 1 for st, en in steps), "KB", 1024)
    for st, en in steps:
        s.erase_step(st, en)
        bar.update(add=en - st + 1)
    bar.close()


def cmd_erase(args):
    images = [args.mcu] + (args.image or [])
    check_files(args, [os.path.join(args.files, phone_of(args.mcu).algorithm)] + images)
    parse_ids(args)
    steps = erase_steps(image_areas(images))
    print("%d erase steps over %s" % (len(steps), ", ".join(os.path.basename(p) for p in images)))
    if not confirm(args.yes_erase, "This ERASES the phone's firmware (dead phones only)."):
        for st, en in steps:
            print("would erase 0x%08X-0x%08X" % (st, en))
        raise BoxError("nothing erased (answer y at the question)")
    s = Session(args, "erase")
    try:
        s.open()
        rec = s.probe()
        check_chips(args.files, args.mcu, rec, steps)
        box = unlock(s, args, rec)
        t_all = time.time()
        s.step("Erasing the firmware areas ...")
        erase_with_bar(s, steps)
        s.log("erase done: %d steps in %.1f s" % (len(steps), time.time() - t_all))
        s.ui.step("OK: erased")
    finally:
        s.close()


# The C: drive: [ROM] Lffs (medint.pdd) on the upper half of the chip at
# 0x02000000, flash 0x02400000-0x027FFFFF (src/core/machine.c); the block
# at 0x027F0000 is C:'s last Lffs block, not ENOS's settings (a dump of a
# phone showed its Lffs header, docs/FLASHING.md 12.6). The PM is on the
# other chip (0x007F0000). [ROM] EStart formats a C: it cannot mount only
# when ENOS's AUX start-up reason (PM item 0xD4/3) is 105; a phone whose
# PM lacks it gets 100, a RAM drive on C: and a white screen. So an erase
# alone does not make every phone format C:; UFS's "Format User Area"
# instead asks the running phone to format it over FBUS (FLASHING.md 12.8).
USER_AREA = (0x02400000, 0x027FFFFF)


def cmd_format(args):
    """Erase the C: drive so that the phone formats it at the next start, if
    its PM holds start-up reason 105 (see USER_AREA); otherwise the phone
    stops at a white screen until a formatted C: is written (ngdump.py
    areaimage). Leaves the firmware and the PM alone."""
    check_files(args, (os.path.join(args.files, phone_of(args.mcu).algorithm),))
    parse_ids(args)
    steps = erase_steps([USER_AREA])
    print("format: erases the C: drive, flash 0x%08X-0x%08X, in %d steps; all files on C: are lost" % (USER_AREA[0], USER_AREA[1], len(steps)))
    print("WARNING: an erased C: is formatted at the next start only if the phone's PM asks for it\n"
          "(start-up reason 105). A phone whose PM does not starts to a white screen.\n"
          "To get a phone with a broken C: going again, write a clean C: instead of erasing it:\n"
          "  py ngdump.py cdrive <emulator data folder> c_clean.3c1\n"
          "  py ngflash.py flash --mcu c_clean.3c1\n"
          "(tools/ngflash/README.md, \"A phone with a white screen\").")
    if not confirm(args.yes, "This ERASES everything stored on the phone's C: drive."):
        raise BoxError("nothing erased (answer y at the question)")
    s = Session(args, "format")
    try:
        s.open()
        rec = s.probe()
        check_chips(args.files, args.mcu, rec, steps)
        unlock(s, args, rec)
        t0 = time.time()
        s.step("Erasing C: ...")
        erase_with_bar(s, steps)
        s.log("C: erased: %d steps in %.1f s" % (len(steps), time.time() - t0))
        s.ui.step("OK: C: erased")
    finally:
        s.close()


def cmd_flash(args):
    """Erase the flash areas of all given images, then program their 0x14
    blocks, the way UFS does it. For dead phones (or a known good setup)."""
    images = [args.mcu] + (args.image or [])
    check_files(args, [os.path.join(args.files, phone_of(args.mcu).algorithm)] + images)
    parse_ids(args)
    steps = [x for p in images for x in erase_steps(image_areas([p]))]
    nblocks = sum(1 for p in images for _ in image_blocks(p))
    print("%d erase steps, %d blocks from %s" % (len(steps), nblocks, ", ".join(os.path.basename(p) for p in images)))
    if not confirm(args.yes_flash, "This ERASES and rewrites the phone's firmware (dead phones only)."):
        raise BoxError("nothing written (answer y at the question)")
    s = Session(args, "flash")
    try:
        s.open()
        rec = s.probe()
        check_chips(args.files, args.mcu, rec, steps)
        box = unlock(s, args, rec)
        # File by file: erase the file's C8 areas, then program its blocks.
        # MCU and PPM files both carry the first 64 KB sector (0x0-0xFFFF)
        # with a few different bytes, so it must be erased again before the
        # next file; the last file's version stays [HYP: what UFS does].
        t1 = time.time()
        ready = True
        done = 0
        for p in images:
            if not args.skip_erase:
                if not ready:
                    box.wait_status_mask(0x40, 0x40, 3000)
                    ready = True
                t0 = time.time()
                fsteps = erase_steps(image_areas([p]))
                s.log("erasing for %s: %d steps" % (os.path.basename(p), len(fsteps)))
                s.ui.step("Erasing for %s ..." % os.path.basename(p))
                erase_with_bar(s, fsteps)
                s.log("erase done in %.1f s" % (time.time() - t0))
            s.log("programming %s" % os.path.basename(p))
            s.ui.step("Programming %s ..." % os.path.basename(p))
            blocks = list(image_blocks(p))
            bar = s.ui.progress("Programming", sum(len(b) - 10 for b in blocks), "KB", 1024)
            for blk in blocks:
                quiet = done % 64 != 0
                ready = s.program_block(blk, ready, args.mode_byte, quiet=quiet)
                done += 1
                bar.update(add=len(blk) - 10)
                if not quiet:
                    s.log("  %d of %d blocks, %.0f s" % (done, nblocks, time.time() - t1))
            bar.close()
        if not ready:
            box.wait_status_mask(0x40, 0x40, 3000)
        s.log("programming done: %d blocks in %.1f s" % (done, time.time() - t1))
        # UFS reads nothing here: it goes straight on to P_Data.
        if args.no_p_data:
            s.step("P_Data step skipped (--no-p-data)")
        else:
            s.p_data()
        s.ui.step("OK: %d blocks written" % done)
    finally:
        s.close()


def cmd_finish(args):
    """Only the step UFS runs after programming (message 18, P_Data), for a
    phone that was already flashed by an ngflash version without it."""
    check_files(args, (os.path.join(args.files, phone_of(args.mcu).algorithm),))
    parse_ids(args)
    if not confirm(args.yes, "This sends the after-flash step (message 18) to the phone."):
        raise BoxError("nothing sent (answer y at the question)")
    s = Session(args, "finish")
    try:
        s.open()
        rec = s.probe()
        unlock(s, args, rec)
        s.p_data()
    finally:
        s.close()


def main():
    # Git Bash (mintty) runs Python with a pipe as stdout, which Python
    # buffers in blocks: nothing would show until the end.
    try:
        sys.stdout.reconfigure(line_buffering=True)
    except AttributeError:
        pass
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    cmds = {
        "probe": sub.add_parser("probe", help="boot ROM, loader and flash IDs; writes nothing"),
        "msid": sub.add_parser("msid", help="probe + algorithm + MSID; writes nothing"),
        "erase": sub.add_parser("erase", help="ERASES the image areas (dead phones only)"),
        "flash": sub.add_parser("flash", help="ERASES and programs the images (dead phones only)"),
        "finish": sub.add_parser("finish", help="only the after-flash step (message 18, P_Data)"),
        "format": sub.add_parser("format", help="ERASES the C: drive (user area), for a white screen from a full C:"),
        "normal": sub.add_parser("normal", help="restart the phone in normal mode over FBUS (no flash writes)"),
        "diag": sub.add_parser("diag", help="check over FBUS how far the firmware starts (no writes, no key presses)"),
    }
    d = cmds["diag"]
    d.add_argument("--flash", action="store_true", help="first the boot ROM, loader and flash chip checks of probe")
    d.add_argument("--no-adc", action="store_true", help="leave out the ADC readings")
    d.add_argument("--full", action="store_true", help="ask every resource 00-DF, not only phone C's list")
    d.add_argument("--wait", type=int, default=40, help="seconds to wait for the restart into normal mode (default 40)")
    d.add_argument("--watch", type=int, default=60, help="seconds to watch for a restart at the end (default 60)")
    cmds["normal"].add_argument("--wait", type=int, default=40, help="seconds to wait for the restart (default 40)")
    cmds["normal"].add_argument("--force", action="store_true", help="set normal mode even if the phone reports it already")
    fa = sub.add_parser("faid", help="compute the FAID for one or more MSIDs (offline)")
    fa.add_argument("msids", nargs="+", help="MSID, 26 hex digits")
    for pr in cmds.values():
        pr.add_argument("--dir", help="folder to look in first for all Nokia files (loaders, MCU, PPM)")
        pr.add_argument("--files", help="folder with the loader and the algorithm (w2_2nd.fia and s2_amd_b.fia; for a QD w3_2nd.fia and w3_amd.fia; found automatically if left out)")
        pr.add_argument("--mcu", help="MCU file (default nem440.3c1, or RH2946.0C1 with --qd; found automatically). It decides which phone is expected")
        pr.add_argument("--qd", action="store_true", help="the phone is an N-Gage QD (RH-29)")
        pr.add_argument("--backend", choices=("auto", "d2xx", "winusb", "pico"), default="auto", help="USB transport (default auto: d2xx, then WinUSB; pico: ngbox on a Raspberry Pi Pico, unverified, docs/PICO-BOX.md)")
        pr.add_argument("--port", help="serial port of the ngbox for --backend pico (default: found by its USB IDs)")
        pr.add_argument("--dll", help="D2XX DLL for --backend d2xx (default ftd2xx.dll)")
        pr.add_argument("--log", help="log file name")
        pr.add_argument("-v", "--verbose", action="store_true", help="show every box byte and status on screen, as in the log")
    for name in ("erase", "flash", "finish", "format"):
        e = cmds[name]
        e.add_argument("--msid", help="optional: expected MSID, checked before anything is written")
        e.add_argument("--faid", help="optional: expected FAID (computed from the MSID if left out), checked before writing")
    cmds["flash"].add_argument("--mode-byte", type=lambda v: int(v, 0), default=0x7D, help="speed byte in the 7D packet (default 0x7D)")
    f = cmds["flash"]
    f.add_argument("--ppm", "--image", dest="image", action="append", help="PPM or other image file to flash after the MCU file, e.g. nem440.303 (name or path; repeat for more)")
    f.add_argument("--yes-flash", action="store_true", help="really erase and program")
    f.add_argument("--no-p-data", action="store_true", help="leave out the after-flash step (message 18) that UFS sends")
    f.add_argument("--skip-erase", action="store_true", help="program without erasing first (flash already erased)")
    cmds["finish"].add_argument("--yes", action="store_true", help="do not ask")
    cmds["format"].add_argument("--yes", action="store_true", help="do not ask")
    e = cmds["erase"]
    e.add_argument("--ppm", "--image", dest="image", action="append", help="PPM or other image file whose areas to erase too (name or path)")
    e.add_argument("--yes-erase", action="store_true", help="really erase (without it, only lists the steps)")
    args = p.parse_args()
    self_test()
    try:
        if args.cmd != "faid":
            resolve_files(args)
        {"faid": cmd_faid, "probe": cmd_probe, "msid": cmd_msid, "erase": cmd_erase, "flash": cmd_flash, "finish": cmd_finish, "format": cmd_format, "normal": cmd_normal, "diag": cmd_diag}[args.cmd](args)
    except BoxError as err:
        print("FAIL:", err)
        sys.exit(1)


if __name__ == "__main__":
    main()
