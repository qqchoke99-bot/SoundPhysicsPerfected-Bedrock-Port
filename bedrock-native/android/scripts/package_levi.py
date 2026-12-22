#!/usr/bin/env python3
"""Zip a staged mod directory into a LeviLauncher .levipack.

Usage: package_levi.py <output.levipack> <staged-mod-dir>

The archive is written with the mod directory's basename as the single
top-level entry (e.g. spp_bedrock/manifest.json), which is what LeviLauncher
expects when importing. Python's zipfile is used so this works on any
runner/CMake version (cmake's ZIP archive support only arrived in 3.23).
"""
import os
import sys
import zipfile


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: package_levi.py <output.levipack> <staged-mod-dir>", file=sys.stderr)
        return 2

    out_path = sys.argv[1]
    src_dir = sys.argv[2]

    if not os.path.isdir(src_dir):
        print(f"error: staged mod dir not found: {src_dir}", file=sys.stderr)
        return 1

    top = os.path.basename(src_dir.rstrip("/"))
    if os.path.exists(out_path):
        os.remove(out_path)

    written = 0
    with zipfile.ZipFile(out_path, "w", zipfile.ZIP_DEFLATED) as zf:
        for root, _dirs, files in os.walk(src_dir):
            for name in files:
                full = os.path.join(root, name)
                rel = os.path.relpath(full, src_dir)
                zf.write(full, os.path.join(top, rel))
                written += 1

    print(f"Wrote {out_path} ({written} entries under {top}/)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
