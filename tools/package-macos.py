#!/usr/bin/env python3
"""Join macOS builds, one per processor, into one application and package it.

Runs on macOS only: it needs lipo, codesign and ditto.
"""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from package_notices import DOCUMENTS, LINUX_NOTICES, NOTICES

APP = "ngage-emu.app"
PROGRAM = "Contents/MacOS/ngage-emu"


def run(*command):
    subprocess.run([str(part) for part in command], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True, nargs="+", help="build directories, one per processor")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--linux", type=Path, help="folder with phantomos.bin and its licenses, to go with the program")
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    builds = [build.resolve(strict=True) for build in args.build]
    deps = builds[0] / "_deps"
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="ngage-emu-package-", dir=output) as temp:
        stage = Path(temp) / "stage"
        package = Path(temp) / "ngage-emu-macos-universal.zip"
        app = stage / APP
        shutil.copytree(builds[0] / APP, app, symlinks=True)
        run("lipo", "-create", *[build / APP / PROGRAM for build in builds], "-output", app / PROGRAM)
        if args.linux: # SDL_GetBasePath gives an application's Resources
            (app / "Contents/Resources").mkdir(exist_ok=True)
            shutil.copy(args.linux / "phantomos.bin", app / "Contents/Resources/phantomos.bin")
        # An ad hoc signature: Apple silicon runs nothing unsigned. It names
        # no developer, so Gatekeeper still asks about a downloaded copy.
        run("codesign", "--force", "--sign", "-", app)
        run("codesign", "--verify", "--strict", app)

        for name in DOCUMENTS:
            shutil.copy(root / name, stage / name)
        (stage / "licenses").mkdir()
        for name, path in NOTICES.items():
            shutil.copy(deps / path, stage / "licenses" / name)
        if args.linux:
            for name, path in LINUX_NOTICES.items():
                shutil.copy(args.linux / path, stage / "licenses" / name)

        # ditto keeps the program executable, which zipfile does not.
        run("ditto", "-c", "-k", "--norsrc", "--noextattr", stage, package)
        package.replace(output / package.name)
    print("Created the macOS application archive in", output)


if __name__ == "__main__":
    main()
