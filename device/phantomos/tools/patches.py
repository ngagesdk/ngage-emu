#!/usr/bin/env python3
"""Patches from the systems of the last builds to a new one, for the release:

    patches.py TOOL NEW-FOLDER BEFORE-FOLDER OUT-FOLDER

TOOL is tools/patch.c, built. NEW-FOLDER has image.bin and qd.bin. BEFORE-FOLDER has the
last release's nglinux.zip and nglinux-before.zip, or nothing. OUT-FOLDER gets
nglinux-patches.zip, for phones: a patch is called after the checksums of the system that
it is for and of the one that it makes. And nglinux-before.zip, the systems themselves,
for the next build.
"""
import os
import subprocess
import sys
import tempfile
import zipfile
import zlib

BUILDS = 10  # as many go back
SYSTEMS = ("image.bin", "qd.bin")


def before(folder):
    """The systems of the last builds: {name: [newest, ...]}"""
    found = {name: [] for name in SYSTEMS}
    try:
        with zipfile.ZipFile(os.path.join(folder, "nglinux.zip")) as z:
            for name in SYSTEMS:
                found[name].append(z.read("ngboot/" + name))
        with zipfile.ZipFile(os.path.join(folder, "nglinux-before.zip")) as z:
            for name in z.namelist():  # "3/image.bin", the newest first
                if name.split("/")[-1] in SYSTEMS:
                    found[name.split("/")[-1]].append(z.read(name))
    except (OSError, KeyError, zipfile.BadZipFile) as e:
        print("not all of the builds before: %s" % e)
    return found


def main():
    tool, new, old, out = sys.argv[1:]
    systems = before(old)
    with zipfile.ZipFile(os.path.join(out, "nglinux-patches.zip"), "w") as patches, \
            zipfile.ZipFile(os.path.join(out, "nglinux-before.zip"), "w") as kept, tempfile.TemporaryDirectory() as t:
        a, b = os.path.join(t, "old"), os.path.join(t, "patch")
        for name in SYSTEMS:
            path = os.path.join(new, name)
            with open(path, "rb") as f:
                now = zlib.crc32(f.read())
            seen = {now}
            for data in systems[name]:
                crc = zlib.crc32(data)
                if crc in seen or len(seen) > BUILDS:
                    continue
                kept.writestr("%d/%s" % (len(seen), name), data)
                seen.add(crc)
                with open(a, "wb") as f:
                    f.write(data)
                r = subprocess.run([tool, "make", a, path, b], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                print("%s %x-%x: %s" % (name, crc, now, r.stdout.strip()))
                if not r.returncode:  # it was tried; without it phones get all of the system
                    patches.write(b, "%x-%x" % (crc, now))


if __name__ == "__main__":
    main()
