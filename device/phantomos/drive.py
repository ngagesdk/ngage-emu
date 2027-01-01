#!/usr/bin/env python3
"""The memory card of an N-Gage with PhantomOS as a drive of this computer, over Bluetooth.

    python drive.py

On Windows a double click on drive.bat does it. The drive is there as long as this runs,
and opens in the file manager. Closing the window or Ctrl+C takes it away.

The phone is paired with this computer: "Pair" in its Bluetooth menu. It is found among the
paired devices; --device takes a certain one. It need not be in reach all the time: the
connection is made when something is wanted, and ends when nothing has been for a while, so
that update.py and ngage-link still get through.

How: this is a WebDAV server that only this computer reaches. Windows, GNOME and KDE can
open one as a drive without other software.
"""
import argparse
import http.server
import os
import re
import shutil
import string
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import xml.etree.ElementTree as ET
import zlib
from xml.sax.saxutils import escape

from update import CHUNK, CONTROL, DATA, END, ERRORS, FILES, GET, HELLO, MKDIR, NOT_FOUND, PUT, WINDOW, Link, connector, text

DELETE, LIST, RENAME = 5, 7, 9
NOT_SUPPORTED, FULL = -5, -26
NAME = "N-Gage"  # what the drive is called
PORT = 20045
IDLE = 60  # seconds until the phone is left alone
TRIES = 120  # for so long it is called again and again when something was wanted
FRESH = 5  # for so long the contents of a folder are not asked for again
AWAY = 8  # for so long a phone that did not answer is not asked again
LONGEST = 200  # of a path: ui/link.c has 240 for it


class Wrong(Exception):
    """What the computer is told instead: a status of HTTP"""

    def __init__(self, status, why=""):
        super().__init__(why)
        self.status = status


class Gone(Exception):
    """The computer stopped sending in the middle of a file"""


def say(what):
    print(time.strftime("%H:%M:%S ") + what, flush=True)


def path_of(parts):
    """A path on the phone, whose Linux knows the letters of Latin-1 only"""
    path = "E:\\" + "\\".join(parts)
    if len(path) > LONGEST:
        raise Wrong(414, "the name is too long")
    if any(ord(c) > 255 for c in path):
        raise Wrong(403, "the phone cannot write a letter in this name")
    return text(path)


class Body:
    """What the computer sends, kept so that it can be sent to the phone again"""

    def __init__(self, blocks):
        self.blocks = blocks
        self.kept = tempfile.SpooledTemporaryFile(1 << 20)
        self.size = self.sum = 0
        self.whole = False

    def more(self):
        block = next(self.blocks, b"")
        if block:
            self.kept.seek(0, os.SEEK_END)
            self.kept.write(block)
            self.size += len(block)
            self.sum = zlib.crc32(block, self.sum)
        else:
            self.whole = True

    def piece(self, at):
        while not self.whole and self.size < at + CHUNK:
            self.more()
        self.kept.seek(at)
        return self.kept.read(CHUNK)


class Phone:
    """One connection for all that the computer asks at the same time"""

    def __init__(self, connect):
        self.connect = connect
        self.link = None
        self.lock = threading.RLock()  # who talks to the phone
        self.put_lock = threading.Lock()  # it takes one file at a time
        self.used = self.failed = self.wanted = -1000.0
        self.writing = False
        self.can_rename = False
        self.folders = {}  # {path in small letters: (when, {name in small letters: (name, is a folder, size)})}
        self.room = None  # free, used
        threading.Thread(target=self.watch, daemon=True).start()

    def watch(self):
        while True:
            time.sleep(1)
            with self.lock:
                now = time.monotonic()
                if self.link and not self.writing and now - self.used > IDLE:
                    self.drop(True)
                elif not self.link and now - self.wanted < TRIES:  # with Arena on it hears only now and then
                    try:
                        self.dial()
                        say("The phone is there.")
                    except OSError:
                        self.failed = time.monotonic()

    def drop(self, politely=False):
        with self.lock:
            if self.link:
                try:
                    self.link.close() if politely else self.link.socket.close()
                except OSError:
                    pass
            self.link = None

    def connected(self):
        """The lock is held."""
        if self.link:
            return self.link
        first = time.monotonic() - self.wanted >= TRIES
        self.wanted = time.monotonic()
        if time.monotonic() - self.failed < AWAY:
            raise Wrong(503)
        try:
            self.dial()
        except OSError as e:
            self.failed = time.monotonic()
            if first:
                say("The phone does not answer yet (%s). Is it on and near? With Arena on it can take a minute or two." % e)
            raise Wrong(503) from None
        return self.link

    def dial(self):
        try:
            self.link = Link(self.connect)
            self.link.socket.settimeout(20)
            self.can_rename = self.link.ask(FILES, RENAME)[0] != NOT_SUPPORTED
            self.look_at_room()
            self.used = time.monotonic()
            self.wanted = -1000.0
        except OSError:
            self.drop()
            raise

    def look_at_room(self):
        error, answer = self.link.ask(CONTROL, HELLO, struct.pack("<H", 1))
        for i in range(answer[4] if not error else 0):
            letter, free, size = struct.unpack("<BII", answer[5 + i * 9:14 + i * 9])
            if letter == ord("E"):
                self.room = free * 1024, max(size - free, 0) * 1024

    def talk(self, what, again=True):
        """what(link), once more over a new connection if this one is lost"""
        with self.lock:
            had = self.link
            link = self.connected()
            try:
                return what(link)
            except OSError:
                self.drop()
                if not again or not had:
                    self.failed = time.monotonic() if not had else self.failed
                    raise
            finally:
                self.used = time.monotonic()
            link = self.connected()
            try:
                return what(link)
            except OSError:
                self.drop()
                raise

    def ask(self, what, data):
        return self.talk(lambda link: link.ask(FILES, what, data))

    @staticmethod
    def check(error):
        if error:
            why = ERRORS.get(error, "error %d" % error)
            raise Wrong(404 if error in NOT_FOUND else 507 if error == FULL else 501 if error == NOT_SUPPORTED else 403, why)

    def list(self, parts, fresh=FRESH):
        """{name in small letters: (name, is a folder, size)}"""
        key = "/".join(parts).lower()
        had = self.folders.get(key)
        if had and time.monotonic() - had[0] < fresh:
            return had[1]
        try:
            error, answer = self.ask(LIST, path_of(parts))
        except (Wrong, OSError):
            if had and fresh:  # what was there is better than nothing until the phone is back
                return had[1]
            raise
        self.check(error)
        files, at = {}, 4
        for _ in range(struct.unpack("<I", answer[:4])[0]):
            folder, size, n = struct.unpack("<BIH", answer[at:at + 7])
            name = answer[at + 7:at + 7 + n * 2].decode("utf-16-le", "replace")
            at += 7 + n * 2
            # With ? it has letters that the phone does not know, and cannot be opened. ngl.tmp is what it gets just now.
            if "?" not in name and name != "ngl.tmp":
                files[name.lower()] = name, bool(folder), 0 if folder else size
        self.folders[key] = time.monotonic(), files
        return files

    def find(self, parts):
        """(name, is a folder, size), or None"""
        if not parts:
            return NAME, True, 0
        try:
            return self.list(parts[:-1]).get(parts[-1].lower())
        except Wrong as e:
            if e.status in (403, 404):  # the folder is not there, or is a file
                return None
            raise

    def changed(self, parts):
        """The folder that this is in, and all that is in this, have to be asked for again."""
        key = "/".join(parts).lower()
        for k in list(self.folders):
            if k == "/".join(parts[:-1]).lower() or k == key or k.startswith(key + "/"):
                self.folders.pop(k, None)

    def read(self, parts, at, end):
        """The bytes of a file, piece by piece"""
        name = path_of(parts)

        def some(link):
            asked, data, short = 0, b"", False
            while asked < WINDOW and at + asked * CHUNK < end:
                link.send(FILES, GET, name + struct.pack("<II", at + asked * CHUNK, min(CHUNK, end - at - asked * CHUNK)))
                asked += 1
            for i in range(asked):  # all answers have to be taken
                error, answer = link.answer()
                if error or short:
                    short = True
                    continue
                data += answer[4:]
                short = len(answer) - 4 < min(CHUNK, end - at - i * CHUNK)
            return data

        while at < end:
            data = self.talk(some)
            if not data:
                raise OSError("the file has become shorter")
            at += len(data)
            yield data

    def write(self, parts, blocks):
        body = Body(blocks)
        with self.put_lock:
            self.writing = True
            try:
                for tries in range(3):
                    try:
                        self.write_once(parts, body)
                        break
                    except OSError as e:
                        self.drop()
                        if tries == 2:
                            raise Wrong(503, str(e)) from None
                        say("The connection was lost, again ...")
                        time.sleep(2)
                    except (Wrong, Gone):
                        self.drop()  # the phone forgets what it has of it
                        raise
            finally:
                self.writing = False
                self.changed(parts)

    def write_once(self, parts, body):
        with self.lock:
            self.connected()
        if not self.can_rename:  # an older version, or Symbian: it wants to know all of this first
            while not body.whole:
                body.more()
        begin = path_of(parts) + struct.pack("<II", body.size, body.sum)
        self.check(self.talk(lambda link: link.ask(FILES, PUT, begin), False)[0])
        first, at = self.link, 0

        def some(link):
            if link is not first:
                raise OSError("the connection was lost")
            for p in pieces:
                link.send(FILES, DATA, p)
            return [link.answer()[0] for p in pieces]

        while True:
            pieces = []
            while len(pieces) < WINDOW:
                p = body.piece(at)
                if not p:
                    break
                pieces.append(p)
                at += len(p)
            if not pieces:
                break
            for error in self.talk(some, False):
                self.check(error)

        def end(link):
            if link is not first:
                raise OSError("the connection was lost")
            return link.ask(FILES, END, struct.pack("<II", body.size, body.sum))[0]

        self.check(self.talk(end, False))

    def delete(self, parts):
        folder = self.find(parts)[1]
        try:
            for _ in range(50 if folder else 0):  # a very full one does not come in one answer
                files = self.list(parts, 0)
                if not files:
                    break
                for name, _, _ in files.values():
                    self.delete(parts + [name])
            self.check(self.ask(DELETE, path_of(parts))[0])
        finally:
            self.changed(parts)

    def mkdir(self, parts):
        try:
            self.check(self.ask(MKDIR, path_of(parts))[0])
        finally:
            self.changed(parts)

    def rename(self, parts, to):
        with self.lock:
            self.connected()
            if not self.can_rename:
                raise Wrong(501, "renaming needs a newer PhantomOS on the phone")
        try:
            if parts != to and "/".join(parts).lower() == "/".join(to).lower():  # the card sees no difference
                between = to[:-1] + ["ngage~.tmp"]
                self.check(self.ask(RENAME, path_of(parts) + path_of(between))[0])
                parts = between
            self.check(self.ask(RENAME, path_of(parts) + path_of(to))[0])
        finally:
            self.changed(parts)
            self.changed(to)


LOCKS = ("<D:lockentry><D:lockscope><D:exclusive/></D:lockscope><D:locktype><D:write/></D:locktype></D:lockentry>"
         "<D:lockentry><D:lockscope><D:shared/></D:lockscope><D:locktype><D:write/></D:locktype></D:lockentry>")


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = os.name != "nt"  # there it would let two of these run

    def __init__(self, phone, port=PORT):
        super().__init__(("127.0.0.1", port), Handler)
        self.phone = phone


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "PhantomOS"
    timeout = 120

    def log_message(self, *a):
        pass

    def setup(self):
        super().setup()
        self.taken = True

    # --- what comes ---

    def blocks(self):
        """The body of the request"""
        if "chunked" in self.headers.get("Transfer-Encoding", "").lower():
            while True:
                line = self.rfile.readline(100)
                if not re.match(rb"[0-9A-Fa-f]{1,8}\s*(;|$)", line):
                    raise Gone
                n = int(line.split(b";")[0], 16)
                if not n:
                    while self.rfile.readline(1000).strip():
                        pass
                    self.taken = True
                    return
                yield from self.exactly(n)
                self.rfile.readline(10)
        yield from self.exactly(int(self.headers.get("Content-Length") or 0))
        self.taken = True

    def exactly(self, n):
        while n:
            try:
                data = self.rfile.read(min(n, CHUNK))
            except OSError:
                raise Gone from None
            if not data:
                raise Gone
            n -= len(data)
            yield data

    def xml(self):
        data = b""
        for block in self.blocks():
            data += block
            if len(data) > 1 << 16 or b"<!DOCTYPE" in data:
                raise Wrong(413)
        return data

    def parts(self, url=None):
        """The names of a path below the drive; None for what is above it"""
        path = urllib.parse.unquote(urllib.parse.urlsplit(url or self.path).path)
        names = [n for n in path.split("/") if n]
        if any(n in (".", "..") or re.search(r'[\\:*?"<>|\x00-\x1f]', n) for n in names):
            raise Wrong(403, "the card cannot have such a name")
        if not names:
            return None
        if names[0].lower() != NAME.lower():
            raise Wrong(404)
        return names[1:]

    def there(self):
        parts = self.parts()
        found = (NAME, True, 0) if parts is None else self.server.phone.find(parts)
        if not found:
            raise Wrong(404)
        return parts, found

    def target(self):
        """For what changes something: not the drive itself"""
        parts = self.parts()
        if not parts:
            raise Wrong(403)
        return parts

    # --- what goes ---

    def reply(self, status, data=b"", kind='text/xml; charset="utf-8"', **more):
        if not self.taken:  # what is left of the request would be read as the next one
            self.close_connection = True
        self.send_response(status)
        if data:
            self.send_header("Content-Type", kind)
        if status >= 200 and status != 204:
            self.send_header("Content-Length", str(len(data)))
        if self.close_connection:
            self.send_header("Connection", "close")
        for k, v in more.items():
            self.send_header(k.replace("_", "-"), v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    def handle_any(self):
        self.taken = not ("Transfer-Encoding" in self.headers or int(self.headers.get("Content-Length") or 0))
        try:
            # Only programs of this computer, and no page in a browser
            host = self.headers.get("Host", "").rpartition(":")[0]
            if host not in ("127.0.0.1", "localhost") or "Origin" in self.headers or self.headers.get("Sec-Fetch-Site", "none") != "none":
                raise Wrong(403)
            getattr(self, "on_" + self.command.lower())()
        except Wrong as e:
            if str(e):
                say("%s %s: %s" % (self.command, urllib.parse.unquote(self.path), e))
            self.reply(e.status)
        except Gone:
            self.close_connection = True
        except (ConnectionError, TimeoutError, OSError) as e:
            self.close_connection = True
            try:
                self.reply(503)
            except OSError:
                pass
            say("%s %s: %s" % (self.command, urllib.parse.unquote(self.path), e))

    do_OPTIONS = do_PROPFIND = do_PROPPATCH = do_GET = do_HEAD = do_PUT = handle_any
    do_DELETE = do_MKCOL = do_MOVE = do_COPY = do_LOCK = do_UNLOCK = handle_any

    def on_options(self):
        self.reply(200, DAV="1, 2", MS_Author_Via="DAV",
                   Allow="OPTIONS, PROPFIND, PROPPATCH, GET, HEAD, PUT, DELETE, MKCOL, MOVE, COPY, LOCK, UNLOCK")

    def entry(self, parts, found):
        name, folder, size = found
        path = "/" if parts is None else "/" + "/".join(urllib.parse.quote(n) for n in [NAME] + parts) + ("/" if folder else "")
        props = "<D:displayname>%s</D:displayname>" % escape(name)
        if folder:
            props += "<D:resourcetype><D:collection/></D:resourcetype>"
        else:
            props += ("<D:resourcetype/><D:getcontentlength>%d</D:getcontentlength>"
                      "<D:getcontenttype>application/octet-stream</D:getcontenttype>" % size)
        if parts == [] and self.server.phone.room:
            props += ("<D:quota-available-bytes>%d</D:quota-available-bytes>"
                      "<D:quota-used-bytes>%d</D:quota-used-bytes>" % self.server.phone.room)
        props += "<D:supportedlock>%s</D:supportedlock>" % LOCKS
        return ("<D:response><D:href>%s</D:href><D:propstat><D:prop>%s</D:prop>"
                "<D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>" % (escape(path), props))

    def on_propfind(self):
        self.xml()
        parts, found = self.there()
        answer = self.entry(parts, found)
        if self.headers.get("Depth", "1") != "0" and found[1]:
            if parts is None:
                answer += self.entry([], (NAME, True, 0))
            else:
                for f in self.server.phone.list(parts).values():
                    answer += self.entry(parts + [f[0]], f)
        self.reply(207, ('<?xml version="1.0" encoding="utf-8"?><D:multistatus xmlns:D="DAV:">%s</D:multistatus>' % answer).encode())

    def on_proppatch(self):
        """Times and the like, which the card does not get: that is no reason to complain."""
        self.there()
        names = []
        try:
            for p in ET.fromstring(self.xml()).iter("{DAV:}prop"):
                names += [e.tag for e in p]
        except ET.ParseError:
            raise Wrong(400) from None
        props = ""
        for n in names:
            space, _, tag = n[1:].rpartition("}") if n[0] == "{" else ("", "", n)
            props += '<P:%s xmlns:P="%s"/>' % (tag, escape(space, {'"': "&quot;"})) if space else "<%s/>" % tag
        self.reply(207, ('<?xml version="1.0" encoding="utf-8"?><D:multistatus xmlns:D="DAV:"><D:response><D:href>%s</D:href>'
                         "<D:propstat><D:prop>%s</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
                         "</D:multistatus>" % (escape(self.path), props)).encode())

    def on_get(self):
        parts, (name, folder, size) = self.there()
        if folder:
            self.reply(200, b"The memory card of the N-Gage\n", "text/plain")
            return
        first, last, status = 0, size - 1, 200
        m = re.fullmatch(r"bytes=(\d*)-(\d*)", self.headers.get("Range", ""))
        if m and size and (m[1] or m[2]):
            first = int(m[1]) if m[1] else max(size - int(m[2]), 0)
            last = min(int(m[2]), size - 1) if m[1] and m[2] else size - 1
            if first > last:
                self.reply(416, Content_Range="bytes */%d" % size)
                return
            status = 206
        pieces = self.server.phone.read(parts, first, last + 1) if self.command == "GET" else iter(())
        begun = next(pieces, b"")  # an error can still be told
        self.send_response(status)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(last + 1 - first))
        self.send_header("Accept-Ranges", "bytes")
        if status == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (first, last, size))
        self.end_headers()
        if self.command == "GET":
            self.wfile.write(begun)
            for data in pieces:
                self.wfile.write(data)
            if size > 1 << 16:
                say("Fetched %s" % "/".join(parts))

    on_head = on_get

    def on_put(self):
        parts, phone = self.target(), self.server.phone
        had = phone.find(parts)
        if had and had[1]:
            raise Wrong(405)
        above = phone.find(parts[:-1])
        if not above or not above[1]:
            raise Wrong(409)
        if had:
            parts = parts[:-1] + [had[0]]
        phone.write(parts, self.blocks())
        found = phone.find(parts)
        if found and found[2] > 1 << 16:
            say("Sent %s" % "/".join(parts))
        self.reply(204 if had else 201)

    def on_delete(self):
        self.target()
        self.server.phone.delete(self.there()[0])
        self.reply(204)

    def on_mkcol(self):
        parts = self.target()
        if self.server.phone.find(parts):
            raise Wrong(405)
        if not self.server.phone.find(parts[:-1]):
            raise Wrong(409)
        self.server.phone.mkdir(parts)
        self.reply(201)

    def other(self):
        """Where it should go, and if something is there"""
        self.target()
        parts, found = self.there()
        to = self.parts(self.headers.get("Destination") or "/")
        if not to or not self.server.phone.find(to[:-1]):
            raise Wrong(409)
        there = self.server.phone.find(to)
        if [n.lower() for n in to] == [n.lower() for n in parts]:
            there = None  # other capitals at most
        elif found[1] and [n.lower() for n in to[:len(parts)]] == [n.lower() for n in parts]:
            raise Wrong(403)  # into itself
        if there and (self.headers.get("Overwrite", "T").upper() == "F" or there[1] or found[1]):
            raise Wrong(412)
        return parts, found, to, there

    def on_move(self):
        parts, _, to, there = self.other()
        self.server.phone.rename(parts, to)
        self.reply(204 if there else 201)

    def on_copy(self):
        parts, found, to, there = self.other()
        if found[1] or to == parts:
            raise Wrong(403)
        self.server.phone.write(to, self.server.phone.read(parts, 0, found[2]))
        self.reply(204 if there else 201)

    def on_lock(self):
        """One computer has the drive, so that nobody has to be kept out."""
        self.xml()
        self.parts()
        token = re.search(r"<([^>]+)>", self.headers.get("If", ""))
        token = token[1] if token else "opaquelocktoken:%s" % os.urandom(16).hex()
        self.reply(200, ('<?xml version="1.0" encoding="utf-8"?><D:prop xmlns:D="DAV:"><D:lockdiscovery><D:activelock>'
                         "<D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope><D:depth>0</D:depth>"
                         "<D:timeout>Second-3600</D:timeout><D:locktoken><D:href>%s</D:href></D:locktoken></D:activelock>"
                         "</D:lockdiscovery></D:prop>" % escape(token)).encode(), Lock_Token="<%s>" % token)

    def on_unlock(self):
        self.reply(204)


# --- the computer's side ---


def windows_open(url, port):
    """The letter of the drive"""
    used = {line[0] for line in run(["net", "use"]).stdout.splitlines() for line in re.findall(r"\b[A-Z]:", line)}
    letters = ["N"] + [c for c in reversed(string.ascii_uppercase[3:]) if c != "N"]
    why = ""
    for c in letters:
        if c in used or os.path.exists(c + ":\\"):
            continue
        r = run(["net", "use", c + ":", url, "/persistent:no"])
        if r.returncode == 0:
            os.startfile(c + ":\\")
            return c + ":"
        why = (r.stderr or r.stdout).strip()
        break
    say("Windows did not make a drive of it: %s" % why)
    say("Its service \"WebClient\" may be switched off. The card is at %s for other programs." % url)
    return None


def run(what):
    try:
        return subprocess.run(what, capture_output=True, text=True, errors="replace", stdin=subprocess.DEVNULL, timeout=90)
    except (OSError, subprocess.TimeoutExpired) as e:
        return subprocess.CompletedProcess(what, 1, "", str(e))


def linux_open(url):
    dav = url.replace("http:", "dav:")
    if shutil.which("gio") and run(["gio", "mount", dav]).returncode == 0:
        run(["gio", "open", dav])
        return dav
    if shutil.which("dolphin") and (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        subprocess.Popen(["dolphin", url.replace("http:", "webdav:")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return None
    say("Open %s in your file manager (in KDE webdav: instead of dav:)." % dav)
    return None


def close(drive):
    if drive:
        run(["net", "use", drive, "/delete", "/y"] if os.name == "nt" else ["gio", "mount", "-u", drive])


def when_closed(what):
    """Also if the window is closed, which Windows does not tell Python"""
    import ctypes

    @ctypes.WINFUNCTYPE(ctypes.c_int, ctypes.c_uint)
    def handler(event):
        if event < 2:  # Ctrl+C, which Python has
            return 0
        what()
        return 1

    ctypes.windll.kernel32.SetConsoleCtrlHandler(handler, 1)
    return handler


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--device", metavar="ADDR", help="the phone's Bluetooth address")
    p.add_argument("--emulator", action="store_true", help="ngage-emu on this computer instead of a phone")
    p.add_argument("--port", type=int, default=PORT, help="of the server, %d" % PORT)
    p.add_argument("--no-drive", action="store_true", help="only the server")
    a = p.parse_args()

    phone = Phone(connector(a))
    try:
        server = Server(phone, a.port)
    except OSError:
        sys.exit("The drive is there already, or another program has port %d: --port takes another one." % a.port)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/%s" % (a.port, NAME)
    drive, once = None, threading.Lock()

    def end():
        if once.acquire(blocking=False):
            close(drive)
            phone.drop(True)

    say("Looking for the phone ...")
    try:
        phone.list([])
        say("The phone is there.")
    except (Wrong, OSError):
        say("The drive comes anyway, and has the card as soon as the phone is there.")
    if not a.no_drive:
        drive = windows_open(url, a.port) if os.name == "nt" else linux_open(url)
    keep = when_closed(end) if os.name == "nt" else None
    say("%s is the N-Gage's memory card%s." % (drive or url, " now" if drive else ""))
    print("Leave this open as long as you want to use it. Ctrl+C takes the drive away.", flush=True)
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        print("Wait until the drive is gone ...")
    end()
    del keep


if __name__ == "__main__":
    main()
