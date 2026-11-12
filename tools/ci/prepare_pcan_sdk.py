#!/usr/bin/env python3
"""Prepare pinned official SDK inputs for CI; no PCAN code or device is executed.

The three PEAK files remain build inputs. CI uploads only logs/hashes, not the SDK.
Use --archive for an existing local copy. A changed upstream ZIP is rejected;
updating the lock is a separate reviewed SDK change, never an automatic fallback.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import urllib.request
import zipfile


def prepare(archive, output):
    lock = json.loads(Path(__file__).with_name("pcan-sdk-lock.json").read_text())
    if archive:
        raw = archive.read_bytes()
    else:
        with urllib.request.urlopen(lock["url"], timeout=90) as response:
            raw = response.read()
    actual = hashlib.sha256(raw).hexdigest()
    if actual != lock["sha256"]:
        raise ValueError(f"SDK ZIP SHA-256 mismatch: expected {lock['sha256']}, got {actual}")
    files = {}
    with zipfile.ZipFile(io.BytesIO(raw)) as package:
        for name, expected in lock["files"].items():
            data = package.read(name)
            if hashlib.sha256(data).hexdigest() != expected:
                raise ValueError(f"SDK file SHA-256 mismatch: {name}")
            files[name] = data
    if f"PCAN-Basic V{lock['version']}".encode() not in files["ReadMe.txt"]:
        raise ValueError("SDK ReadMe version does not match lock")
    dll = files["x64/PCANBasic.dll"]
    if dll[:2] != b"MZ":
        raise ValueError("DLL DOS header missing")
    pe = struct.unpack_from("<I", dll, 0x3C)[0]
    if dll[pe:pe+4] != b"PE\0\0" or struct.unpack_from("<H", dll, pe+4)[0] != 0x8664:
        raise ValueError("DLL is not an AMD64 PE image")
    if output.exists() and any(output.iterdir()):
        raise ValueError(f"Refusing to overwrite nonempty SDK directory: {output}")
    # Write only after verifying every input. Archive paths are pinned constants,
    # rather than extracting arbitrary members of an untrusted or changed ZIP.
    for name, data in files.items():
        target = output / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    info = {"version": lock["version"], "url": lock["url"], "zip_sha256": actual,
            "files": lock["files"], "dll_machine": "AMD64 (0x8664)",
            "import_library": "not used: production adapter resolves SDK functions via QLibrary",
            "scope": "byte identity and PE machine only; not Windows ABI/runtime/device validation"}
    (output / "sdk-inputs.json").write_text(json.dumps(info, indent=2) + "\n")
    print(json.dumps(info, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        prepare(args.archive, args.output)
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as error:
        print(f"PCAN SDK preparation failed: {error}", file=sys.stderr)
        sys.exit(1)
