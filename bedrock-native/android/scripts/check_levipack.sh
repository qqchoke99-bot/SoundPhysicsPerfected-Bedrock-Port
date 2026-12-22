#!/usr/bin/env bash
# Checks a .levipack against LeviLauncher's rule: exactly one shared library, which
# must be the mod's own libspp_bedrock.so.
#
# Usage: check_levipack.sh <file.levipack>
set -euo pipefail

if [[ $# -ne 1 || ! -f "$1" ]]; then
    echo "usage: check_levipack.sh <file.levipack>" >&2
    exit 2
fi

entries="$(unzip -Z1 "$1")"
echo "$entries"

so_entries="$(grep -E '\.so([.0-9]*)?$' <<< "$entries" || true)"
count="$(grep -c . <<< "$so_entries" || true)"
if [[ "$count" -ne 1 ]]; then
    echo "error: expected exactly one shared library in the levipack, found $count:" >&2
    echo "$so_entries" >&2
    exit 1
fi
if [[ "$so_entries" != "spp_bedrock/libspp_bedrock.so" ]]; then
    echo "error: the one shared library must be spp_bedrock/libspp_bedrock.so, got: $so_entries" >&2
    exit 1
fi
echo "ok: one shared library (spp_bedrock/libspp_bedrock.so)"
