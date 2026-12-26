#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build the private, local-only Dino-DD.zip separately from the APK."""
import argparse
import hashlib
import shutil
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parents[1]
FIGHTERS = "abobo amon billy burnov cheng_fu duke dulton eddie jimmy marian rebecca shuko".split()


def build(manifest, archive):
    names = ["assets/dd_select.pack"] + [
        f"assets/fighters/{name}{suffix}.pack"
        for name in FIGHTERS for suffix in ("", "_voice")
    ]
    checks = []
    for name in names:
        data = (ROOT / name).read_bytes()
        magic = b"DDS1" if name == names[0] else b"JVX1" if "_voice." in name else b"DDF2"
        if data[:4] != magic:
            raise ValueError(f"Wrong pack type: {name}")
        checks.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
    if manifest:
        manifest.parent.mkdir(parents=True, exist_ok=True)
        manifest.write_bytes("".join(checks).encode("ascii"))
    if archive:
        archive.parent.mkdir(parents=True, exist_ok=True)
        temp = archive.with_suffix(".zip.part")
        with zipfile.ZipFile(temp, "w", zipfile.ZIP_DEFLATED, compresslevel=3) as out:
            for name in names:
                out.write(ROOT / name, name)
        temp.replace(archive)
        print(f"Private local import only: {archive}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--archive", action="store_true")
    parser.add_argument("--bundle", type=Path, help="APK staging assets directory for the local private build only")
    args = parser.parse_args()
    if args.bundle:
        dest = args.bundle / "private"
        dest.mkdir(parents=True, exist_ok=True)
        build(args.bundle / "dino-dd.sha256", dest / "Dino-DD.zip")
        rom = ROOT / "rom/dino_zipdir/dino.zip"
        shutil.copyfile(rom, dest / "dino.zip")
        (dest / "dino.sha256").write_bytes(hashlib.sha256(rom.read_bytes()).hexdigest().encode("ascii"))
    else:
        build(args.manifest, ROOT / "build/android-private/Dino-DD.zip" if args.archive or not args.manifest else None)
