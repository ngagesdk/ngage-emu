#!/usr/bin/env python3
"""Brings Linux on an N-Gage up to date over Bluetooth, without a card reader.

    python update.py                 the newest build from GitHub
    python update.py nglinux.zip     a downloaded one
    python update.py image.bin       only a system that you have built
    python update.py --publish DIR   for phones that update themselves: puts the
                                     newest build into DIR, the folder "nglinux" in
                                     the www_root of a PhantomLink server

Only files that changed are sent, and the new system last: of that only what is
different, if the phone has one of the last builds and can do that. It takes the place of
the old one when it is there completely and its checksum is right, so a lost
connection harms nothing: start again. Games, saves, settings, notes and contacts
stay as they are.

On Windows a double click on update.bat does the first one.

The phone runs Linux, or Symbian with ngage-link's program, and is paired with this
computer: "Pair" in Linux's Bluetooth menu. It is found among the paired devices; if
there is more than one, this asks. --device takes a certain one.
"""
import argparse
import io
import os
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.request
import zipfile
import zlib

NEWEST = "https://github.com/ngagesdk/ngage-emu/releases/download/continuous-integration/nglinux.zip"
IMAGE = "ngboot/image.bin"
QD = "ngboot/qd.bin"  # the system of an N-Gage QD
PATCH = "ngboot/update.pat"
FOLDERS = ("System/", "ngboot/", "nglinux/")  # all that nglinux.zip has
CONTROL, FILES, PROGRAMS = 0, 1, 2
HELLO, BYE = 1, 3
STAT, PUT, DATA, END, MKDIR, GET = 1, 2, 3, 4, 6, 8
START = 1
CHUNK, WINDOW = 8192, 4
PIECE = 65536  # the most that PhantomLink's server takes for one file
NOT_FOUND = (-1, -12)
ERRORS = {-1: "not found", -5: "not supported", -12: "not found", -14: "in use", -20: "damaged on the way", -21: "the card is read-only", -26: "the card is full"}


class Link:
    """One connection to ngage-link's program on the phone (its PROTOCOL.md)."""

    def __init__(self, connect):
        self.number = 0
        self.socket = connect()
        self.socket.settimeout(60)
        self.ask(CONTROL, HELLO, struct.pack("<H", 1))

    def read(self, n):
        data = b""
        while len(data) < n:
            part = self.socket.recv(n - len(data))
            if not part:
                raise OSError("the phone closed the connection")
            data += part
        return data

    def send(self, channel, what, data=b""):
        self.number = self.number % 0xFFFF + 1
        self.socket.sendall(b"NL" + struct.pack("<BBHI", channel, what, self.number, len(data)) + data)

    def answer(self):
        while True:
            head = self.read(10)
            number, length = struct.unpack("<HI", head[4:])
            if head[:2] != b"NL" or length > 0x10000:
                raise OSError("that is not ngage-link")
            data = self.read(length)
            if number:  # the others are events, of programs that end
                return struct.unpack("<i", data[:4])[0], data[4:]

    def end_of(self, program):
        """Waits until a program has ended."""
        while True:
            head = self.read(10)
            data = self.read(struct.unpack("<I", head[6:])[0])
            if head[2:6] == b"\2\x81\0\0" and struct.unpack("<I", data[:4])[0] == program:
                return

    def ask(self, channel, what, data=b""):
        self.send(channel, what, data)
        return self.answer()

    def close(self):
        try:
            self.ask(CONTROL, BYE)
        except OSError:
            pass
        self.socket.close()


def text(s):
    return struct.pack("<H", len(s)) + s.encode("utf-16-le")


def phone_path(name):
    return "E:\\" + name.replace("/", "\\")


def check(error, name):
    if error:
        sys.exit("%s: %s" % (name, ERRORS.get(error, "error %d" % error)))


def is_there(link, name, data):
    error, answer = link.ask(FILES, STAT, text(phone_path(name)))
    if error in NOT_FOUND:
        return False
    check(error, name)
    return struct.unpack("<II", answer[:8]) == (len(data), zlib.crc32(data))


def system_of(link):
    """The name of this model's system; None if the phone does not say, as in Symbian."""
    ask = text("C:\\sys\\firmware\\devicetree\\base\\compatible") + struct.pack("<II", 0, 64)
    error, answer = link.ask(FILES, GET, ask)
    if error or b"nokia,ngage" not in answer:
        return None
    return QD if b"nokia,ngage-rh29" in answer else IMAGE


def patched(link, name, data, patches):
    """Only what is different; True if the phone has the new system then."""
    error, answer = link.ask(FILES, STAT, text(phone_path(name)))
    if error or link.ask(FILES, STAT, text("C:\\bin\\patch"))[0]:
        return False  # no system there, or one that cannot do this yet
    patch = patches.pop((struct.unpack("<I", answer[4:8])[0], zlib.crc32(data)), None)  # it is tried once
    if not patch:
        return False
    put(link, PATCH, patch)
    print("  The phone makes the new system of it, that takes a minute or two ...")
    error, answer = link.ask(PROGRAMS, START, text("C:\\bin\\patch") + text(""))
    if error:
        return False
    link.socket.settimeout(600)
    link.end_of(struct.unpack("<I", answer[:4])[0])
    link.socket.settimeout(60)
    if is_there(link, name, data):
        return True
    print("  That did not work: all of it, then.")
    return False


def folders(link, name):
    parts = name.split("/")[:-1]
    for i in range(1, len(parts) + 1):
        link.ask(FILES, MKDIR, text(phone_path("/".join(parts[:i]))))  # most are there


def put(link, name, data):
    begin = text(phone_path(name)) + struct.pack("<II", len(data), zlib.crc32(data))
    error = link.ask(FILES, PUT, begin)[0]
    if error in NOT_FOUND:
        folders(link, name)
        error = link.ask(FILES, PUT, begin)[0]
    check(error, name)
    at = waiting = 0
    while at < len(data) or waiting:
        if at < len(data) and waiting < WINDOW:
            link.send(FILES, DATA, data[at:at + CHUNK])
            at += CHUNK
            waiting += 1
            continue
        check(link.answer()[0], name)
        waiting -= 1
        done = min(at, len(data)) * 100 // max(len(data), 1)
        print("\r  %s  %d %%  " % (name, done), end="", flush=True)
    check(link.ask(FILES, END)[0], name)
    print("\r  %s  %d KB   " % (name, (len(data) + 1023) // 1024))


def files_of(source):
    """What belongs on the card: [(name, contents)], the system last."""
    if source and not zipfile.is_zipfile(source):
        with open(source, "rb") as f:
            data = f.read()
        # a compressed ARM kernel has this at +0x24
        if data[0x24:0x28] != b"\x18\x28\x6f\x01":
            sys.exit("%s is neither nglinux.zip nor a system" % source)
        return [(IMAGE, data)]
    if source:
        print("From %s" % source)
        with open(source, "rb") as f:
            data = f.read()
    else:
        print("Getting the newest build ...")
        with urllib.request.urlopen(NEWEST, timeout=60) as answer:
            data = answer.read()
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        names = [n for n in z.namelist() if not n.endswith("/")]
        wrong = [n for n in names if not n.startswith(FOLDERS) or ".." in n or "\\" in n]
        if wrong or IMAGE not in names:
            sys.exit("This is not nglinux.zip%s" % (": " + wrong[0] if wrong else ""))
        for name in names:
            if name.endswith("BUILD-INFO.txt"):
                print("  " + "\n  ".join(z.read(name).decode("utf-8", "replace").strip().splitlines()[:4]))
        return [(n, z.read(n)) for n in sorted(names, key=lambda n: (n == IMAGE, n))]


def patches_of(source):
    """{(checksum of the old system, of the new one): patch}, from beside nglinux.zip"""
    try:
        if source:
            with open(os.path.join(os.path.dirname(source), "nglinux-patches.zip"), "rb") as f:
                data = f.read()
        else:
            with urllib.request.urlopen(NEWEST.replace(".zip", "-patches.zip"), timeout=60) as answer:
                data = answer.read()
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            return {tuple(int(x, 16) for x in n.split("-")): z.read(n) for n in z.namelist() if re.fullmatch("[0-9a-f]{1,8}-[0-9a-f]{1,8}", n)}
    except (OSError, zipfile.BadZipFile):
        return {}  # then all of the system is sent


def set_up_device():
    """The address that "ngage-link setup" keeps."""
    if os.environ.get("NGAGE_DEVICE"):
        return os.environ["NGAGE_DEVICE"]
    folder = os.environ.get("APPDATA") if os.name == "nt" else os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
    try:
        with open(os.path.join(folder or ".", "ngage-link", "device"), encoding="utf-8", errors="replace") as f:
            return re.search(r"^address=(\S+)", f.read(), re.M).group(1)
    except (OSError, AttributeError):
        return None


def paired_windows():
    """[(address, name, is it a phone)] of what is paired with this computer."""
    import ctypes
    from ctypes import wintypes as w

    class Info(ctypes.Structure):
        _fields_ = [("size", w.DWORD), ("address", ctypes.c_ulonglong), ("kind", w.ULONG), ("flags", w.BOOL * 3),
                    ("times", w.WORD * 16), ("name", w.WCHAR * 248)]

    class Search(ctypes.Structure):
        _fields_ = [("size", w.DWORD), ("authenticated", w.BOOL), ("remembered", w.BOOL), ("unknown", w.BOOL),
                    ("connected", w.BOOL), ("inquiry", w.BOOL), ("timeout", ctypes.c_ubyte), ("radio", w.HANDLE)]

    lib = ctypes.WinDLL("bthprops.cpl")
    lib.BluetoothFindFirstDevice.restype = w.HANDLE
    lib.BluetoothFindFirstDevice.argtypes = [ctypes.POINTER(Search), ctypes.POINTER(Info)]
    lib.BluetoothFindNextDevice.argtypes = [w.HANDLE, ctypes.POINTER(Info)]
    lib.BluetoothFindDeviceClose.argtypes = [w.HANDLE]
    found, info = [], Info(size=ctypes.sizeof(Info))
    handle = lib.BluetoothFindFirstDevice(Search(ctypes.sizeof(Search), 1, 0, 0, 0, 0, 0, None), info)
    more = bool(handle)
    while more:
        address = ":".join("%02X" % (info.address >> n & 255) for n in range(40, -8, -8))
        found.append((address, info.name, info.kind >> 8 & 31 == 2))
        more = lib.BluetoothFindNextDevice(handle, info)
    if handle:
        lib.BluetoothFindDeviceClose(handle)
    return found


def paired_linux():
    out = ""
    for ask in ("devices", "Paired"), ("paired-devices",):  # new and old versions
        out = subprocess.run(["bluetoothctl", *ask], capture_output=True, text=True, timeout=20).stdout
        if "Device " in out:
            break
    return [(m[1], m[2], True) for m in re.finditer(r"Device ((?:[0-9A-F]{2}:){5}[0-9A-F]{2}) (.*)", out)]


def find_device():
    """The N-Gage among the paired devices, or None."""
    try:
        paired = paired_windows() if os.name == "nt" else paired_linux()
    except (OSError, AttributeError, subprocess.SubprocessError):
        return None
    phones = [d for d in paired if re.search("n-?gage", d[1], re.I)] or [d for d in paired if d[2]]
    if len(phones) < 2 or not sys.stdin.isatty():
        if len(phones) == 1:
            print("Phone: %s" % phones[0][1])
            return phones[0][0]
        return None
    print("Which phone?")
    for i, d in enumerate(phones):
        print("  %d  %s  %s" % (i + 1, d[1], d[0]))
    try:
        n = input("Its number: ").strip()
    except EOFError:
        return None
    return phones[int(n) - 1][0] if n.isdecimal() and 0 < int(n) <= len(phones) else None


def connector(a):
    if a.emulator:
        return lambda: socket.create_connection(("127.0.0.1", 20044), 20)
    address = a.device or set_up_device() or find_device()
    if not address:
        sys.exit("No N-Gage is paired with this computer. On the phone choose Bluetooth, then Pair, and\n"
                 "add it in the computer's Bluetooth settings. Then start this again. Or give its\n"
                 "address with --device; the phone's Bluetooth page shows it.")
    if not re.fullmatch(r"([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}", address):
        sys.exit("%s is no Bluetooth address" % address)
    if not hasattr(socket, "AF_BLUETOOTH"):
        sys.exit("This Python has no Bluetooth. Windows needs Python 3.9 or newer.")

    def connect():
        s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
        s.settimeout(30)
        try:
            s.connect((address, 1))
        except OSError:
            s.close()
            raise
        return s
    return connect


def publish(files, patches, folder, build):
    """What a phone reads (ui/update.h): an index, a list of the patches, and all in pieces."""
    os.makedirs(folder, exist_ok=True)
    index, listed, now = "nglinux 1 %s\n" % build, "", {"index.txt"}
    for name, data in files + list(patches.items()):
        crc = zlib.crc32(data)
        if isinstance(name, str):
            index += "%x %d %s\n" % (crc, len(data), name)
        else:
            listed += "%x %x %x %d\n" % (*name, crc, len(data))
        for i in range(0, len(data), PIECE):
            piece = "%x-%d" % (crc, i // PIECE)
            now.add(piece)
            with open(os.path.join(folder, piece), "wb") as f:
                f.write(data[i:i + PIECE])
    with open(os.path.join(folder, "patches.txt"), "w", newline="\n") as f:
        f.write(listed)
    with open(os.path.join(folder, "index.new"), "w", newline="\n") as f:
        f.write(index)
    os.replace(os.path.join(folder, "index.new"), os.path.join(folder, "index.txt"))  # a phone sees all of it or nothing
    for name in os.listdir(folder):
        if re.fullmatch(r"[0-9a-f]{1,8}-\d+", name) and name not in now:
            os.remove(os.path.join(folder, name))
    print("%d files in %s" % (len(files), folder))


def update(connect, files, patches, only_look):
    """Sends what changed; the names of that. A lost connection is made again."""
    sent, checked, tries = [], set(), 0
    link = None
    while True:
        try:
            if not link:
                link = Link(connect)
                system = system_of(link)
            for name, data in sorted(files, key=lambda f: f[0] == system):
                if name in checked or (system and name in (IMAGE, QD) and name != system):
                    continue
                if not is_there(link, name, data):
                    if only_look:
                        print("  %s  %d KB" % (name, (len(data) + 1023) // 1024))
                    elif name != system or not patched(link, name, data, patches):
                        put(link, name, data)
                    sent.append(name)
                checked.add(name)
                tries = 0
            return link, sent
        except OSError as e:
            if link:
                link.socket.close()
            link = None
            tries += 1
            if tries == 6:
                sys.exit("\nNo connection: %s\nIs the phone on, near, and paired with this computer? Start again: what is there already stays." % e)
            print("\n  no connection (%s), again ..." % e)
            time.sleep(4)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("source", nargs="?", help="nglinux.zip or image.bin; without it the newest build")
    p.add_argument("--device", metavar="ADDR", help="the phone's Bluetooth address")
    p.add_argument("--emulator", action="store_true", help="ngage-emu on this computer instead of a phone")
    p.add_argument("--check", action="store_true", help="only say what would be sent")
    p.add_argument("--publish", metavar="DIR", help="put the files where phones get them from PhantomLink's server")
    p.add_argument("--restart", action="store_true", help="restart the phone afterwards without asking")
    a = p.parse_args()

    connect = None if a.publish else connector(a)
    try:
        files = files_of(a.source)
    except OSError as e:  # no such file, or no internet
        sys.exit("No update: %s" % e)
    patches = patches_of(a.source)
    if a.publish:
        publish(files, patches, a.publish, "Build of " + time.strftime("%Y-%m-%d"))
        return
    print("Comparing with the phone ...")
    link, sent = update(connect, files, patches, a.check)
    if a.check or not sent:
        print("Nothing has changed." if not sent else "%d of %d files differ." % (len(sent), len(files)))
        link.close()
        return
    print("Done: %d of %d files were new." % (len(sent), len(files)))
    if not {IMAGE, QD} & set(sent) and not a.restart:
        link.close()
        return
    if not a.restart and sys.stdin.isatty():
        try:
            a.restart = input("Restart the phone now? A program that runs there ends. [y/N] ").strip().lower() in ("y", "yes")
        except EOFError:  # nobody is there
            print()
    if not a.restart:
        print("The new system starts with the next restart.")
        link.close()
        return
    try:
        error = link.ask(PROGRAMS, START, text("C:\\reboot") + text(""))[0]
    except OSError:
        error = 0  # it may be gone before the answer
    print("The phone restarts." if not error else "Restart the phone yourself: Symbian does not do it for ngage-link.")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("\nStopped. What the phone has already stays, start again for the rest.")
