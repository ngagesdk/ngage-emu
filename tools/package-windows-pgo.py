#!/usr/bin/env python3
"""Package the Windows PGO executable, the front-end and their corresponding source."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile

from package_notices import DOCUMENTS, GUI_NOTICES, LINUX_NOTICES, NOTICES


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--dependencies", type=Path, help="dependency source directory (default: BUILD/_deps)")
    parser.add_argument("--linux", type=Path, help="folder with nglinux.bin and its licenses, to go with the program")
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    build = args.build.resolve(strict=True)
    deps = (args.dependencies or build / "_deps").resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="ngage-emu-package-", dir=output) as temp:
        temp = Path(temp)
        binary = temp / "ngage-emu-windows-x64-pgo.zip"
        source = temp / "ngage-emu-windows-x64-pgo-source.zip"
        with zipfile.ZipFile(binary, "w", zipfile.ZIP_DEFLATED) as archive:
            for name in ("ngage-emu.exe", "ngage-emu-gui.exe"):
                archive.write(build / name, name)
            for name in DOCUMENTS:
                archive.write(root / name, name)
            for name, path in {**NOTICES, **GUI_NOTICES}.items():
                archive.write(deps / path, "licenses/" + name)
            if args.linux:
                archive.write(args.linux / "nglinux.bin", "nglinux.bin")
                for name, path in LINUX_NOTICES.items():
                    archive.write(args.linux / path, "licenses/" + name)

        subprocess.run(["git", "-C", str(root), "archive", "--format=zip", "--output=" + str(source), "HEAD"], check=True)
        aaru = deps / "aaruformat-src"
        if not (aaru / "CMakeLists.txt").is_file():
            raise FileNotFoundError("AaruFormat source not found: " + str(aaru))
        with zipfile.ZipFile(source, "a", zipfile.ZIP_DEFLATED, allowZip64=True) as archive:
            for directory, dirs, files in os.walk(aaru):
                dirs[:] = [name for name in dirs if name != ".git"]
                for name in files:
                    if name != ".git":
                        path = Path(directory) / name
                        archive.write(path, (Path("third-party/aaruformat") / path.relative_to(aaru)).as_posix())

        binary.replace(output / binary.name)
        source.replace(output / source.name)
    print("Created Windows PGO binary and source archives in", output)


if __name__ == "__main__":
    main()
