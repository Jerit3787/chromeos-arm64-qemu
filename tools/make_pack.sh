#!/bin/bash
# make_pack.sh OUT BIN: collect the files named in guest/pack.json for tools/guest_update.py. BIN holds the programs built for ChromeOS.
set -euo pipefail
R="$(cd "$(dirname "$0")/.." && pwd)"; OUT="$1"; BIN="$2"; rm -rf "$OUT.new"; mkdir -p "$OUT.new"
python3 -I -c 'import json,sys; [print(f.get("from") or f["with"]) for k in ("files","trees","wrap","patches") for f in json.load(open(sys.argv[1]))[k]]' "$R/guest/pack.json" | sort -u | while IFS= read -r f; do
  case "$f" in bin/*) s="$BIN/${f#bin/}" ;; *) s="$R/guest/$f" ;; esac
  mkdir -p "$OUT.new/$(dirname "$f")"; cp -R "$s" "$OUT.new/$f"
done
cp "$R/guest/pack.json" "$OUT.new/"; rm -rf "$OUT"; mv "$OUT.new" "$OUT"
