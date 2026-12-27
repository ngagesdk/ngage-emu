#!/usr/bin/env python3
"""Creates the N-Gage's Linux system on a memory card, or updates it.

    python nglinux.py E:/              the card in a reader
    python nglinux.py out/card         a folder, as the card of ngage-emu

Fetches the kernel's source on the first run and checks it, builds what is new
or changed, and puts ngboot and the system on the card. Nothing else on the
card is touched, and the system it had stays as ngboot/image.old. Then start
ngboot on the phone.

On Windows the building happens in WSL.
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
NGBOOT = os.path.join(HERE, "..", "ngboot")
KERNEL = "6.18.71"
SHA256 = "d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536"
SITE = "https://cdn.kernel.org/pub/linux/kernel/v%s.x/"
MAX_IMAGE = 720 * 4096  # ngboot_shared.h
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


def source(work, version):
    """An unpacked kernel tree of our own."""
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
    tar = os.path.join(work, "dl", name)
    os.makedirs(os.path.dirname(tar), exist_ok=True)
    if not os.path.exists(tar):
        say("Fetching %s (about 150 MB) ..." % name)
        with urllib.request.urlopen(site + name) as r, open(tar + ".part", "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
        os.replace(tar + ".part", tar)
    if digest(tar) != want:
        sys.exit("%s is damaged: its checksum is wrong. Delete it and start again." % tar)
    say("Unpacking ...")
    part = tree + ".part"
    shutil.rmtree(part, ignore_errors=True)
    os.makedirs(part)
    subprocess.run(["tar", "-xJf", tar, "-C", part, "--strip-components=1"], check=True)
    os.rename(part, tree)
    return tree


def build(a):
    missing = sorted(p for c, p in TOOLS.items() if not shutil.which(c))
    if missing:
        sys.exit("Missing programs. Install them with:\n  sudo apt install " + " ".join(missing))
    work = os.path.expanduser(a.work)
    tree = source(work, a.kernel)
    out = os.path.join(work, "out-" + a.kernel)
    os.makedirs(out, exist_ok=True)
    # Git on Windows gives the scripts line ends that bash does not take.
    with open(os.path.join(HERE, "build.sh"), newline="") as f:
        script = f.read().replace("\r", "")
    script = script.replace('here=$(cd "$(dirname "$0")" && pwd)', "here=$NGLINUX")
    say("Building (the first time takes 5 to 10 minutes) ...")
    r = subprocess.run(["bash", "-c", script, "build.sh", tree, out] + ([a.files] if a.files else []),
                       env=dict(os.environ, NGLINUX=HERE))
    if r.returncode:
        sys.exit("The build failed; see above.")
    return os.path.join(out, "image.bin")


# --- the part that runs anywhere ---


def wsl_path(path):
    r = subprocess.run(["wsl.exe", "-e", "wslpath", "-a", os.path.abspath(path).replace("\\", "/")],
                       capture_output=True, text=True)
    if r.returncode:
        sys.exit("WSL does not answer. Install it with: wsl --install -d Debian")
    return r.stdout.strip()


def build_in_wsl(a, image):
    args = ["wsl.exe", "-e", "python3", wsl_path(__file__), "--build", wsl_path(image),
            "--kernel", a.kernel, "--work", a.work]
    if a.files:
        args += ["--files", wsl_path(a.files)]
    if subprocess.run(args).returncode:
        sys.exit(1)


def ngboot():
    out = os.path.join(NGBOOT, "out", "build", "ngage-release")
    exe, start = os.path.join(out, "ngboot.exe"), os.path.join(out, "SharedDataServer.exe")
    if os.environ.get("NGAGESDK") and shutil.which("cmake"):
        for args in (["--preset", "ngage-release"], ["--build", "--preset", "ngage-release"]):
            r = subprocess.run(["cmake"] + args, cwd=NGBOOT, capture_output=True, text=True)
            if r.returncode:
                sys.exit("ngboot does not build:\n" + r.stdout + r.stderr)
    if not os.path.exists(exe) or not os.path.exists(start):
        sys.exit("ngboot.exe is not built, and the N-Gage toolchain (NGAGESDK) is not set up;\n"
                 "see device/ngboot/README.md.")
    return exe, start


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


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("card", nargs="?", help="the card's drive or a folder; created if it is a folder")
    p.add_argument("--files", metavar="DIR", help="put what is in DIR into the system too; programs go in DIR/apps")
    p.add_argument("--kernel", default=KERNEL, metavar="VERSION", help="another 6.18 release (default %(default)s)")
    p.add_argument("--work", default="~/ngage-linux", metavar="DIR",
                   help="where source and build are kept, on Linux (default %(default)s, 2 GB)")
    p.add_argument("--autostart", action="store_true", help="the phone starts Linux by itself with this card")
    p.add_argument("--build", metavar="IMAGE", help="only build, to this file")
    a = p.parse_args()
    if not a.card and not a.build:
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

    image = a.build or os.path.join(HERE, "out", "image.bin")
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
    exe, start = ngboot()
    say("The system has %d KB of %d KB. To the card:" % (size // 1024, MAX_IMAGE // 1024))
    put(image, os.path.join(a.card, "ngboot", "image.bin"), os.path.join(a.card, "ngboot", "image.old"))
    put(exe, os.path.join(a.card, "ngboot", "ngboot.exe"))
    if a.autostart:
        put(start, os.path.join(a.card, "System", "Programs", "SharedDataServer.exe"))
        say("Done. The phone starts Linux by itself with this card. Hold C while it starts, or\n"
            "take out the card, to get Symbian.")
        return
    say("Done. Start ngboot.exe in the card's ngboot folder on the phone. It ends Symbian;\n"
        "restarting the phone brings it back.")


if __name__ == "__main__":
    main()
