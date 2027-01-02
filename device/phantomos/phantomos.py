#!/usr/bin/env python3
"""Creates the N-Gage's Linux system on a memory card, or updates it.

    python phantomos.py E:/              the card in a reader
    python phantomos.py out/card         a folder, as the card of ngage-emu
    python phantomos.py --app my.c --run      only one program, and starts ngage-emu
    python phantomos.py --app my.c --send     the same to a phone with ngage-link
    python phantomos.py --app my.c --icon timer --name "My app" --run
                                         with an icon of https://lucide.dev/icons

Fetches the kernel's source on the first run and checks it, builds what is new
or changed, and puts ngboot and the system on the card. Nothing else on the
card is touched, and the system it had stays as ngboot/image.old. Then start
ngboot on the phone.

On Windows the building happens in WSL.
"""
import argparse
import glob
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unicodedata
import urllib.error
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
NGBOOT = os.path.join(HERE, "..", "ngboot")
KERNEL = "6.18.71"
SHA256 = "d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536"
SITE = "https://cdn.kernel.org/pub/linux/kernel/v%s.x/"
BUSYBOX = ("busybox-1.37.0.tar.bz2", "https://busybox.net/downloads/",
           "3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4")
MUSL = ("musl-1.2.5.tar.gz", "https://musl.libc.org/releases/",
        "a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4")
GNUBOY_COMMIT = "4c2f6c441eb3b364e3c8e211ec39241718d5e189"
GNUBOY = ("gnuboy-%s.tar.gz" % GNUBOY_COMMIT[:7], "https://github.com/rofl0r/gnuboy/archive/", "a247796bea528aae86f1a2c7b0c833e4ce2baca32b5d89ff876e15b3fbe0dd64", GNUBOY_COMMIT + ".tar.gz")
NANOJAVA_COMMIT = "12e4f9bcd8dd898ae84a9d9bc16680d40b0a2784"
NANOJAVA = ("nanojava-%s.tar.gz" % NANOJAVA_COMMIT[:7], "https://github.com/mostazaniikkkk/Nano-Java/archive/", "af319148ef21b0dbb419049cdc58296b0d0c42bb65c9d68a674e2f4f2af42094", NANOJAVA_COMMIT + ".tar.gz")
MAX_IMAGE = 720 * 4096  # ngboot_shared.h
TELEPHONE = "CONFIG_VMSPLIT_1G=y\nCONFIG_NGAGE_ENOS=y\nCONFIG_NGAGE_ADSP=y"
ICONS = "https://unpkg.com/lucide-static@1.96.0/icons/%s.svg"
LABEL = (("name", 32), ("version", 16), ("author", 32), ("about", 136))  # AppLabel of ui/apps.h
TOOLS = {  # command: Debian package
    "clang": "clang", "ld.lld": "lld", "llvm-ar": "llvm", "make": "make", "flex": "flex",
    "bison": "bison", "gcc": "gcc", "perl": "perl", "xz": "xz-utils", "cmp": "diffutils",
}


def say(text):
    print(text, flush=True)


def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


# --- the part that runs on Linux ---


def unpacked(work, name, site, want, tree, size="", there=None):
    """The source as an unpacked tree of our own, checked."""
    tar = os.path.join(work, "dl", name)
    os.makedirs(os.path.dirname(tar), exist_ok=True)
    if not os.path.exists(tar):
        say("Fetching %s%s ..." % (name, size))
        with urllib.request.urlopen(site + (there or name)) as r, open(tar + ".part", "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
        os.replace(tar + ".part", tar)
    if digest(tar) != want:
        sys.exit("%s is damaged: its checksum is wrong. Delete it and start again." % tar)
    if os.path.isdir(tree):
        return tree
    say("Unpacking ...")
    part = tree + ".part"
    shutil.rmtree(part, ignore_errors=True)
    os.makedirs(part)
    subprocess.run(["tar", "-xf", tar, "-C", part, "--strip-components=1"], check=True)
    os.rename(part, tree)
    return tree


def source(work, version):
    """The kernel's"""
    tree = os.path.join(work, "tree-" + version)
    if os.path.isdir(tree):
        return tree
    name = "linux-%s.tar.xz" % version
    site = SITE % version.split(".")[0]
    want = SHA256
    if version != KERNEL:
        with urllib.request.urlopen(site + "sha256sums.asc") as r:
            m = re.search(r"^([0-9a-f]{64})  %s$" % re.escape(name), r.read().decode(), re.M)
        if not m:
            sys.exit("kernel.org has no " + name)
        want = m.group(1)
    return unpacked(work, name, site, want, tree, " (about 150 MB)")


def build_busybox(a, result):
    """A folder with the programs that are on the card: BusyBox for the terminal with what its
    shell reads, GNUBoy, and Nano-Java if there is a Java Development Kit 8"""
    work = os.path.expanduser(a.work)
    out = out_folder(a)
    headers = os.path.join(out, "k", "usr", "include")
    if not os.path.isdir(headers):
        build(a)
    if not shutil.which("bzip2"):
        sys.exit("Missing program. Install it with:\n  sudo apt install bzip2")
    trees = [unpacked(work, n, site, want, os.path.join(work, n.split(".tar")[0])) for n, site, want in (BUSYBOX, MUSL)]
    with open(os.path.join(HERE, "busybox", "build.sh"), newline="") as f:
        script = f.read().replace("\r", "")
    os.makedirs(result, exist_ok=True)
    say("Building BusyBox ...")
    r = subprocess.run(["bash", "-c", script, "build.sh"] + trees + [headers, os.path.join(work, "out-busybox"), os.path.join(result, "busybox")],
                       env=dict(os.environ, PHANTOMOS_BUSYBOX=os.path.join(HERE, "busybox")))
    if r.returncode:
        sys.exit("BusyBox does not build; see above.")
    with open(os.path.join(HERE, "busybox", "profile"), newline="") as f, open(os.path.join(result, "profile"), "w", newline="") as g:
        g.write(f.read().replace("\r", ""))

    name, site, want, there = GNUBOY
    tree = unpacked(work, name, site, want, os.path.join(work, name.split(".tar")[0]), there=there)
    with open(os.path.join(HERE, "gnuboy", "build.sh"), newline="") as f:
        script = f.read().replace("\r", "")
    say("Building GNUBoy ...")
    r = subprocess.run(["bash", "-c", script, "build.sh", tree, os.path.join(work, "out-busybox", "cc"), out,
                        os.path.join(work, "out-gnuboy"), os.path.abspath(os.path.join(result, "gnuboy"))],
                       env=dict(os.environ, PHANTOMOS_GNUBOY=os.path.join(HERE, "gnuboy")))
    if r.returncode:
        sys.exit("GNUBoy does not build; see above.")

    jdk = java_8(work)
    if not jdk:
        say("Without Nano-Java, for games in Java: that needs a Java Development Kit 8, in JAVA_HOME_8_X64\n"
            "or unpacked in %s." % os.path.join(work, "jdk8"))
        return
    name, site, want, there = NANOJAVA
    tree = unpacked(work, name, site, want, os.path.join(work, name.split(".tar")[0]), there=there)
    with open(os.path.join(HERE, "nanojava", "build.sh"), newline="") as f:
        script = f.read().replace("\r", "")
    say("Building Nano-Java ...")
    r = subprocess.run(["bash", "-c", script, "build.sh", tree, os.path.join(work, "out-busybox", "cc"), out,
                        os.path.join(work, "out-nanojava"), os.path.abspath(os.path.join(result, "nanojava")), jdk],
                       env=dict(os.environ, PHANTOMOS_NANOJAVA=os.path.join(HERE, "nanojava")))
    if r.returncode:
        sys.exit("Nano-Java does not build; see above.")


def java_8(work):
    """Where there is one: later ones do not write classes as old as those of a phone"""
    for d in [os.environ.get("JAVA_HOME_8_X64"), os.environ.get("JAVA_HOME_8_ARM64")] + glob.glob(os.path.join(work, "jdk8*")) + glob.glob("/usr/lib/jvm/*-8-*"):
        if d and os.path.exists(os.path.join(d, "bin", "javac")):
            return d
    return None


def out_folder(a):
    return os.path.join(os.path.expanduser(a.work), "out-" + a.kernel + ("-telephone" if a.telephone else ""))


def build(a):
    missing = sorted(p for c, p in TOOLS.items() if not shutil.which(c))
    if missing:
        sys.exit("Missing programs. Install them with:\n  sudo apt install " + " ".join(missing))
    work = os.path.expanduser(a.work)
    tree = source(work, a.kernel)
    out = out_folder(a)
    os.makedirs(out, exist_ok=True)
    # Git on Windows gives the scripts line ends that bash does not take.
    with open(os.path.join(HERE, "build.sh"), newline="") as f:
        script = f.read().replace("\r", "")
    script = script.replace('here=$(cd "$(dirname "$0")" && pwd)', "here=$PHANTOMOS")
    say("Building (the first time takes 5 to 10 minutes) ...")
    r = subprocess.run(["bash", "-c", script, "build.sh", tree, out] + ([a.files] if a.files else []),
                       env=dict(os.environ, PHANTOMOS=HERE, **({"PHANTOMOS_CONFIG": TELEPHONE} if a.telephone else {})))
    if r.returncode:
        sys.exit("The build failed; see above.")
    return os.path.join(out, "qd.bin" if a.qd else "image.bin")


def icon(name):
    """288 bytes of an icon: an SVG file, one in ui/icons, or Lucide's with that name."""
    sys.path.insert(0, os.path.join(HERE, "tools"))
    import icons
    kept = os.path.join(HERE, "out", "icons", name + ".svg")
    for file in (name, os.path.join(HERE, "ui", "icons", name + ".svg"), kept):
        if os.path.isfile(file):
            return icons.pixels(file)
    if not re.fullmatch("[a-z0-9-]+", name):
        sys.exit("There is no icon %s. Names are those of https://lucide.dev/icons, such as calendar-clock." % name)
    say("Fetching the icon %s ..." % name)
    try:
        with urllib.request.urlopen(ICONS % name, timeout=30) as r:
            svg = r.read()
    except urllib.error.HTTPError as e:
        sys.exit("Lucide has no icon %s (%s): see https://lucide.dev/icons" % (name, e))
    except OSError as e:
        sys.exit("The icon %s cannot be fetched: %s" % (name, e))
    os.makedirs(os.path.dirname(kept), exist_ok=True)
    with open(kept, "wb") as f:
        f.write(svg)
    return icons.pixels(kept)


def label(a, file):
    """Puts name, icon and so on behind the program, from the options or lines like "@icon timer" in its source."""
    with open(a.app, encoding="utf-8", errors="replace") as f:
        said = dict(re.findall(r"^[\s/*]*@(icon|name|version|author|about)[ \t]+(.+?)[ \t]*(?:\*/)?[ \t]*$", f.read(8192), re.M)[::-1])
    said.update({k: getattr(a, k) for k in ("icon", "name", "version", "author", "about") if getattr(a, k)})
    said.setdefault("name", os.path.splitext(os.path.basename(a.app))[0][:31])
    out = struct.pack("8s", b"NGAPP1")
    for key, size in LABEL:
        b = unicodedata.normalize("NFC", said.get(key, "")).encode("utf-8")
        if len(b) >= size:
            sys.exit("The %s is too long: %d bytes, %d at most." % (key, len(b), size - 1))
        out += struct.pack("%ds" % size, b)
    out += icon(said["icon"]) if "icon" in said else bytes(288)
    with open(file, "ab") as f:
        f.write(out)


def app_sources(main):
    """The files that an app is made of, by name: what it includes from its own folder, and ARM code beside it. What
    PhantomOS brings itself is not part of it."""
    base = os.path.dirname(os.path.abspath(main))
    found, todo = {}, [os.path.abspath(main)] + sorted(glob.glob(os.path.join(glob.escape(base), "*.S")))
    while todo:
        path = todo.pop(0)
        name = os.path.relpath(path, base).replace(os.sep, "/")
        if name in found:
            continue
        if len(name) >= 100 or not re.fullmatch(r"[\w+-][\w.+ -]*(/[\w+-][\w.+ -]*)*", name, re.A):
            sys.exit("%s has a name that an .nga file cannot have: use letters without accents, digits, . _ + and -." % name)
        with open(path, "rb") as f:
            found[name] = f.read()
        text = found[name].decode("utf-8", "replace")
        for one in re.findall(r'^[ \t]*(?:#[ \t]*(?:include|embed)|\.(?:include|incbin))[ \t]*"([^"\n]+)"', text, re.M):
            for folder in (os.path.dirname(path), base):
                file = os.path.normpath(os.path.join(folder, one))
                if os.path.isfile(file):
                    if os.path.relpath(file, base).startswith(".."):
                        sys.exit("%s includes %s, which is outside of its folder. An app's source code goes with it: put the file beside it." % (name, one))
                    todo.append(file)
                    break
    return found


def nga_pack(program, sources):
    """An .nga file without its label: ui/nga.h has the format"""
    whole = b"".join(name.encode() + b"\n%d\n" % len(data) + data for name, data in sources.items())
    if len(whole) > 2 << 20:
        sys.exit("The source code has %d KB, 2048 at most." % (len(whole) >> 10))
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    packed = z.compress(whole) + z.flush()
    return program + packed + struct.pack("<8s4I8x", b"NGASRC1", len(program), len(packed), len(whole), zlib.crc32(whole))


def nga_open(path):
    """The program in it, and its sources by name"""
    with open(path, "rb") as f:
        d = f.read()
    end = len(d) - 512 - 32
    if end > 0 and d[end:end + 8] == b"NGASRC1\0":
        program, packed, size, crc = struct.unpack_from("<4I", d, end + 8)
        if program + packed == end and size <= 2 << 20:
            try:
                whole = zlib.decompressobj(-15).decompress(d[program:end], size)
            except zlib.error:
                whole = b""
            files, at = {}, 0
            while len(whole) == size and zlib.crc32(whole) == crc and at < size:
                m = re.compile(rb"([\w+-][\w.+ -]*(?:/[\w+-][\w.+ -]*)*)\n(\d{1,8})\n").match(whole, at)
                if not m or m.end() + int(m[2]) > size:
                    break
                at = m.end() + int(m[2])
                files[m[1].decode()] = whole[m.end():at]
            if files and at == size:
                return d[:program], files
    sys.exit("%s is no .nga file, or it is damaged." % path)


def unpack(files, folder):
    for name, data in files.items():
        file = os.path.join(folder, *name.split("/"))
        os.makedirs(os.path.dirname(file), exist_ok=True)
        with open(file, "wb") as f:
            f.write(data)


def compile_app(a, files, result):
    """From these files and nothing else, so none is missing in what an app brings with it. The first one is the program."""
    work = os.path.expanduser(a.work)
    tree, out = os.path.join(work, "tree-" + a.kernel), out_folder(a)
    if not os.path.exists(os.path.join(out, "image.bin")):
        build(a)
    with open(os.path.join(HERE, "prog.sh"), newline="") as f:
        script = f.read().replace("\r", "")
    main = next(iter(files))
    with tempfile.TemporaryDirectory() as t:
        unpack(files, t)
        r = subprocess.run(["bash", "-c", script, "prog.sh", tree, out, os.path.join(t, main), result], env=dict(os.environ, PHANTOMOS=HERE))
    if r.returncode:
        sys.exit("%s does not build; see above." % main)
    with open(result, "rb") as f:
        return f.read()


def verify(a):
    """Builds the program in an .nga file again from the source code there"""
    program, files = nga_open(a.verify)
    say("%s has %d files:" % (os.path.basename(a.verify), len(files)))
    for name, data in files.items():
        say("  %7d  %s" % (len(data), name))
    with tempfile.TemporaryDirectory() as t:
        same = compile_app(a, files, os.path.join(t, "program")) == program
    if not same:
        sys.exit("The program is NOT what this source code gives here. Either it was made\n"
                 "of something else, or with another version of PhantomOS or clang.")
    say("The program is what this source code gives.")


def build_app(a, result):
    """One program, with the kernel's headers from the last build, and its source code: an .nga file"""
    sources = app_sources(a.app)
    made = nga_pack(compile_app(a, sources, result), sources)
    with open(result, "wb") as f:
        f.write(made)
    label(a, result)


# --- the part that runs anywhere ---


def wsl_path(path):
    r = subprocess.run(["wsl.exe", "-e", "wslpath", "-a", os.path.abspath(path).replace("\\", "/")],
                       capture_output=True, text=True)
    if r.returncode:
        sys.exit("WSL does not answer. Install it with: wsl --install -d Debian")
    return r.stdout.strip()


def build_in_wsl(a, image, what="--build"):
    args = ["wsl.exe", "-e", "python3", wsl_path(__file__), what, wsl_path(image),
            "--kernel", a.kernel, "--work", a.work]
    if a.telephone:
        args += ["--telephone"]
    if a.qd:
        args += ["--qd"]
    if a.files:
        args += ["--files", wsl_path(a.files)]
    if a.app and what == "--build":
        args += ["--app", wsl_path(a.app)]
        for key in ("icon", "name", "version", "author", "about"):
            v = getattr(a, key)
            if v:
                args += ["--" + key, wsl_path(v) if key == "icon" and os.path.isfile(v) else v]
    if subprocess.run(args).returncode:
        sys.exit(1)


def ngboot():
    out = os.path.join(NGBOOT, "out", "build", "ngage-release")
    files = [os.path.join(out, n) for n in ("ngboot.exe", "SharedDataServer.exe", "repair.exe")]
    if os.environ.get("NGAGESDK") and shutil.which("cmake"):
        for args in (["--preset", "ngage-release"], ["--build", "--preset", "ngage-release"]):
            r = subprocess.run(["cmake"] + args, cwd=NGBOOT, capture_output=True, text=True)
            if r.returncode:
                sys.exit("ngboot does not build:\n" + r.stdout + r.stderr)
    if not all(os.path.exists(f) for f in files):
        sys.exit("ngboot.exe is not built, and the N-Gage toolchain (NGAGESDK) is not set up;\n"
                 "see device/ngboot/README.md.")
    return files


def put(src, dst, old=None):
    """Copies if different; the card never has half a file under the name."""
    if os.path.exists(dst) and digest(src) == digest(dst):
        say("  %s: up to date" % dst)
        return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    new = dst + ".new"
    with open(src, "rb") as f, open(new, "wb") as g:
        shutil.copyfileobj(f, g)
        g.flush()
        os.fsync(g.fileno())
    if digest(new) != digest(src):
        sys.exit("The card did not keep %s as written." % new)
    was = os.path.exists(dst)
    if was and old:
        os.replace(dst, old)
    os.replace(new, dst)
    say("  %s: %s" % (dst, "updated" if was else "created"))


def tool(name):
    """ngage-emu or ngage-link: a build of this repository, the toolchain's, or in PATH."""
    file = name + (".exe" if sys.platform == "win32" else "")
    found = glob.glob(os.path.join(HERE, "..", "..", "out", "build", "*", file))
    if found:
        return max(found, key=os.path.getmtime)
    sdk = os.path.join(os.environ.get("NGAGESDK", ""), "bin", file)
    path = sdk if os.path.exists(sdk) else shutil.which(name)
    if not path:
        sys.exit("%s is not in PATH." % name)
    return path


def app(a):
    """Builds a program, puts it on the card and starts it if asked."""
    name = os.path.splitext(os.path.basename(a.app))[0] + ".nga"
    card = a.card or os.path.join(HERE, "out", "card")
    built = os.path.join(HERE, "out", name)
    os.makedirs(os.path.dirname(built), exist_ok=True)
    if sys.platform == "win32":
        build_in_wsl(a, built)
    else:
        build_app(a, built)
    if a.send:
        sys.exit(subprocess.run([tool("ngage-link"), "put", built, "E:\\nglinux\\apps\\" + name]).returncode)
    put(built, os.path.join(card, "nglinux", "apps", name))
    old = os.path.join(card, "nglinux", "apps", name[:-4])
    if os.path.isfile(old):
        say("  %s is there, too: from before apps had their source code with them. Delete it if it is the same one." % old)
    if a.run:
        image = os.path.join(HERE, "out", "image.bin")
        args = [tool("ngage-emu"), "run"] + (["--linux", image] if os.path.exists(image) else ["--linux"])
        sys.exit(subprocess.run(args + ["--mmc-writable", card]).returncode)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("card", nargs="?", help="the card's drive or a folder; created if it is a folder")
    p.add_argument("--files", metavar="DIR", help="put what is in DIR into the system too; programs go in DIR/apps")
    p.add_argument("--kernel", default=KERNEL, metavar="VERSION", help="another 6.18 release (default %(default)s)")
    p.add_argument("--work", default="~/ngage-linux", metavar="DIR",
                   help="where source and build are kept, on Linux (default %(default)s, 2 GB)")
    p.add_argument("--telephone", action="store_true", help="with calls, messages and sound: Nokia's phone software in the phone's flash runs beside Linux (NEM-4 with V4.03 only)")
    p.add_argument("--qd", action="store_true", help="for an N-Gage QD; a card can have both systems (not tried on a phone yet)")
    p.add_argument("--autostart", action="store_true", help="the phone starts Linux by itself with this card")
    p.add_argument("--build", metavar="IMAGE", help="only build, to this file")
    p.add_argument("--busybox", metavar="DIR", help="only build the programs that are on the card, BusyBox, GNUBoy and Nano-Java, to this folder")
    p.add_argument("--app", metavar="FILE.c", help="build only this program, into nglinux/apps on the card")
    p.add_argument("--verify", metavar="APP.nga", help="build the program in it again from the source code there, and compare")
    p.add_argument("--source", metavar="APP.nga", help="unpack its source code into the folder that is given instead of a card")
    p.add_argument("--icon", metavar="NAME", help="with --app: its icon in Apps, a name from https://lucide.dev/icons or an SVG file like those")
    p.add_argument("--name", help="with --app: its name in Apps")
    p.add_argument("--version", help="with --app: shown in the app manager, as --author and --about")
    p.add_argument("--author", help=argparse.SUPPRESS)
    p.add_argument("--about", help=argparse.SUPPRESS)
    p.add_argument("--run", action="store_true", help="with --app: start ngage-emu with the card, device/phantomos/out/card if none is given")
    p.add_argument("--send", action="store_true", help="with --app: copy it to the phone's card with ngage-link instead")
    a = p.parse_args()
    if (a.run or a.send) and not a.app:
        p.error("--run and --send go with --app")
    if a.qd and a.telephone:
        p.error("--telephone is for the first N-Gage only")
    if a.app and not os.path.isfile(a.app):
        p.error("there is no " + a.app)
    if a.source:
        if not a.card or os.path.exists(a.card) and (not os.path.isdir(a.card) or os.listdir(a.card)):
            p.error("--source needs a new or empty folder")
        files = nga_open(a.source)[1]
        unpack(files, a.card)
        return say("Unpacked to %s: %s" % (a.card, ", ".join(files)))
    if a.verify:
        if not os.path.isfile(a.verify):
            p.error("there is no " + a.verify)
        return verify(a) if sys.platform != "win32" else build_in_wsl(a, a.verify, "--verify")
    if not a.card and not a.build and not a.app and not a.busybox:
        p.error("which card? A drive or a folder")
    if not re.fullmatch(r"6\.18(\.\d+)?", a.kernel):
        p.error("the N-Gage's part is for Linux 6.18")
    if a.files and not os.path.isdir(a.files):
        p.error("%s is not a folder" % a.files)
    windows = sys.platform == "win32"
    if a.card and windows and os.path.splitdrive(os.path.abspath(a.card))[1] in ("\\", "/"):
        root = os.path.abspath(a.card)
        if root[:2].upper() == os.environ.get("SystemDrive", "C:").upper():
            p.error("%s is the computer's own drive" % root)
        if not os.path.isdir(root):
            p.error("there is no card in " + root)

    if a.app:
        return build_app(a, a.build) if a.build else app(a)
    if a.busybox:
        os.makedirs(a.busybox, exist_ok=True)
        return build_in_wsl(a, a.busybox, "--busybox") if windows else build_busybox(a, a.busybox)
    name = "qd" if a.qd else "image"
    image = a.build or os.path.join(HERE, "out", name + ".bin")
    os.makedirs(os.path.dirname(os.path.abspath(image)), exist_ok=True)
    if windows:
        build_in_wsl(a, image)
    else:
        shutil.copyfile(build(a), image)
    size = os.path.getsize(image)
    if size > MAX_IMAGE:
        sys.exit("The system has %d bytes, ngboot takes %d at most." % (size, MAX_IMAGE))
    if a.build:
        return
    tools = os.path.join(HERE, "out", "bin")
    os.makedirs(tools, exist_ok=True)
    if windows:
        build_in_wsl(a, tools, "--busybox")
    else:
        build_busybox(a, tools)
    exe, start, repair = ngboot()
    say("The system has %d KB of %d KB. To the card:" % (size // 1024, MAX_IMAGE // 1024))
    put(image, os.path.join(a.card, "ngboot", name + ".bin"), os.path.join(a.card, "ngboot", name + ".old"))
    put(exe, os.path.join(a.card, "ngboot", "ngboot.exe"))
    put(os.path.join(tools, "busybox"), os.path.join(a.card, "nglinux", "bin", "busybox"))
    put(os.path.join(tools, "gnuboy"), os.path.join(a.card, "nglinux", "bin", "gnuboy"))
    if os.path.exists(os.path.join(tools, "nanojava")):
        put(os.path.join(tools, "nanojava"), os.path.join(a.card, "nglinux", "bin", "nanojava"))
    if not os.path.exists(os.path.join(a.card, "nglinux", "bin", "profile")):  # it can be the user's own
        put(os.path.join(tools, "profile"), os.path.join(a.card, "nglinux", "bin", "profile"))
    if a.autostart:
        put(start, os.path.join(a.card, "System", "Programs", "SharedDataServer.exe"))
        put(repair, os.path.join(a.card, "ngboot", "repair.exe"))
        say("Done. The phone starts Linux by itself with this card. Hold C while it starts, or\n"
            "take out the card, to get Symbian.")
        return
    say("Done. Start ngboot.exe in the card's ngboot folder on the phone. It ends Symbian;\n"
        "restarting the phone brings it back.")


if __name__ == "__main__":
    main()
