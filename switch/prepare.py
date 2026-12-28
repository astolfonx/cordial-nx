#!/usr/bin/env python3
"""Put your own Roblox APK on the SD card in the layout witchbrew.nro reads.

    switch/prepare.py --sd /media/me/SWITCH base.apk split_config.arm64_v8a.apk
    switch/prepare.py --sd /media/me/SWITCH roblox.xapk --nro switch/build/witchbrew.nro

Nothing in this repository or in witchbrew.nro contains any part of Roblox, and
this script downloads no part of the client: only the public settings document,
which the engine will not start without. See docs/switch.md.
"""
import argparse
import io
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request
import zipfile

SETTINGS = "https://clientsettingscdn.roblox.com/v2/settings-compressed/application/GoogleAndroidApp.zst"
LIB = "lib/arm64-v8a/"


def fail(why):
    sys.exit(f"prepare.py: {why}")


def apks(paths):
    """The APKs named, and those inside an .xapk, .apkm or .apks bundle."""
    for path in paths:
        try:
            z = zipfile.ZipFile(path)
        except (OSError, zipfile.BadZipFile) as e:
            fail(f"{path}: {e}")
        inner = [n for n in z.namelist() if n.endswith(".apk")]
        if "AndroidManifest.xml" in z.namelist() or not inner:
            yield path, z
        else:
            for n in inner:
                yield f"{path}!{n}", zipfile.ZipFile(io.BytesIO(z.read(n)))


def write(path, src):
    """Whole or not at all: a card pulled out half way keeps the old file."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".new", "wb") as out:
        shutil.copyfileobj(src, out, 1 << 20)
    os.replace(path + ".new", path)


def engine_version(data):
    """The one four-part 2.x version in the library, as crates/witchbrew-update/src/engine.rs reads it."""
    found = {m.group().decode() for m in re.finditer(rb"(?<![0-9.])2(?:\.[0-9]+){3}(?![0-9.])", data) if 9 <= len(m.group()) <= 20}
    if len(found) != 1:
        fail(f"no unique engine version in libroblox.so (found {sorted(found) or 'none'}); name it with --engine-version")
    return found.pop()


def unzstd(data):
    try:
        from compression import zstd  # Python 3.14
        return zstd.decompress(data)
    except ImportError:
        pass
    try:
        import zstandard
        return zstandard.ZstdDecompressor().decompressobj().decompress(data)
    except ImportError:
        pass
    if not shutil.which("zstd"):
        fail("the settings are zstd: pip install zstandard, or install the zstd program")
    return subprocess.run(["zstd", "-dc"], input=data, stdout=subprocess.PIPE, check=True).stdout


def settings(path):
    if path:
        with open(path, "rb") as f:
            data = f.read()
    else:
        try:
            with urllib.request.urlopen(SETTINGS, timeout=60) as r:
                data = r.read()
        except OSError as e:
            fail(f"{SETTINGS}: {e}\nDownload it another way and pass it with --settings.")
    if data[:4] == b"\x28\xb5\x2f\xfd":
        data = unzstd(data)
    try:
        flags = json.loads(data)["applicationSettings"]
    except (ValueError, KeyError, TypeError):
        fail("that is not a settings document: it has no applicationSettings")
    return data, len(flags)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("apk", nargs="*", help="the APK with its splits, or one .xapk/.apkm/.apks")
    p.add_argument("--sd", required=True, help="the root of the SD card, or any folder to copy there later")
    p.add_argument("--nro", help="also copy this witchbrew.nro to the card")
    p.add_argument("--settings", help="a settings document already downloaded, .json or .zst")
    p.add_argument("--settings-only", action="store_true", help="only refresh the settings")
    p.add_argument("--engine-version", help="when the script cannot tell")
    a = p.parse_args()
    if not os.path.isdir(a.sd):
        fail(f"{a.sd} is not a folder")
    if not a.apk and not a.settings_only:
        fail("name your Roblox APK, or pass --settings-only")
    root = os.path.join(a.sd, "switch", "witchbrew")

    if not a.settings_only:
        library, assets, abis = None, {}, set()
        for name, z in apks(a.apk):
            for n in z.namelist():
                if n.startswith("lib/") and n.count("/") == 2:
                    abis.add(n.split("/")[1])
                if n == LIB + "libroblox.so":
                    library = z.read(n)
                if n.startswith("assets/") and not n.endswith("/"):
                    assets[n] = z
        if library is None:
            fail(f"no {LIB}libroblox.so in there (it has: {', '.join(sorted(abis)) or 'no libraries'}). The Switch needs the arm64-v8a build.")
        if library[:5] != b"\x7fELF\x02" or library[18:20] != b"\xb7\x00":
            fail("libroblox.so is not a 64-bit ARM library")
        for need in ("assets/content/", "assets/ssl/cacert.pem"):
            if not any(n.startswith(need) for n in assets):
                fail(f"no {need} in there: the base APK is missing")
        bad = [n for n in assets if ".." in n.split("/") or re.search(r'[<>:"|?*\\\x00-\x1f]', n)]
        if bad:
            fail(f"names an SD card cannot hold: {bad[:5]}")
        folded = {}
        for n in assets:
            if folded.setdefault(n.lower(), n) != n:
                fail(f"{n} and {folded[n.lower()]} are one file on an SD card")
        version = a.engine_version or engine_version(library)

        # Assets of another version must not stay among the new ones.
        shutil.rmtree(os.path.join(root, "assets"), ignore_errors=True)
        for i, (n, z) in enumerate(sorted(assets.items())):
            if i % 200 == 0:
                print(f"\rassets: {i}/{len(assets)}", end="", flush=True)
            with z.open(n) as src:
                write(os.path.join(root, *n.split("/")), src)
        print(f"\rassets: {len(assets)} files      ")
        write(os.path.join(root, "lib", "libroblox.so"), io.BytesIO(library))
        write(os.path.join(root, "engine-version"), io.BytesIO(version.encode() + b"\n"))
        print(f"engine: {version}, {len(library) >> 20} MB")

    data, flags = settings(a.settings)
    write(os.path.join(root, "client-settings.json"), io.BytesIO(data))
    print(f"settings: {flags} flags")
    if a.nro:
        with open(a.nro, "rb") as f:
            write(os.path.join(root, "witchbrew.nro"), f)
        print("witchbrew.nro copied")
    print(f"ready: {root}")


if __name__ == "__main__":
    main()
