#!/usr/bin/env python3
"""Check that every @SerialEntry field in the supplied SPP source exists in SppConfig.hpp."""
from __future__ import annotations

import argparse
import re
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONFIG_HEADER = ROOT / "include/spp/config/SppConfig.hpp"
LICENSE = ROOT / "licenses/SPP-MIT-LICENSE.txt"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("source_zip", type=Path, help="Path to the supplied SPP source ZIP")
    args = parser.parse_args()

    if not args.source_zip.is_file():
        print(f"ERROR: source ZIP not found: {args.source_zip}", file=sys.stderr)
        return 2
    if not CONFIG_HEADER.is_file() or not LICENSE.is_file():
        print("ERROR: SppConfig.hpp or copied SPP MIT license is missing", file=sys.stderr)
        return 2

    with zipfile.ZipFile(args.source_zip) as archive:
        matches = [name for name in archive.namelist() if name.endswith("/config/Config.java")]
        if len(matches) != 1:
            print(f"ERROR: expected one SPP config/Config.java, found {len(matches)}", file=sys.stderr)
            return 2
        java_text = archive.read(matches[0]).decode("utf-8", errors="replace")

    cpp_text = CONFIG_HEADER.read_text(encoding="utf-8")
    fields = re.findall(r"@SerialEntry\s+public\s+[\w<>?, .]+?\s+(\w+)\s*=", java_text)
    missing = [field for field in fields if not re.search(rf"\b{re.escape(field)}\b", cpp_text)]

    print(f"SPP Config.java @SerialEntry fields: {len(fields)}")
    print(f"Fields present in SppConfig.hpp: {len(fields) - len(missing)}")
    if missing:
        print("Missing: " + ", ".join(missing), file=sys.stderr)
        return 1
    print("PASS: all serialized SPP config fields are represented in the native config model")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
