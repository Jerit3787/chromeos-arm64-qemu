#!/bin/bash
# build.sh [FOLDER]: build "ChromeOS VM.app", by default into the project's folder. Needs Xcode's command line tools.
set -euo pipefail
R="$(cd "$(dirname "$0")/.." && pwd)"; OUT="${1:-$R}/ChromeOS VM.app"; T="$(mktemp -d)"; trap 'rm -r "$T"' EXIT; A="$T/a.app/Contents"; mkdir -p "$A/MacOS" "$A/Resources"
swiftc -O -swift-version 5 -target arm64-apple-macos13 -o "$A/MacOS/ChromeOSVM" "$R/app/main.swift" & swiftc -swift-version 5 -o "$T/icon" "$R/app/icon.swift"; wait $!
"$T/icon" "$T/i.iconset"; iconutil -c icns -o "$A/Resources/icon.icns" "$T/i.iconset"
P="$A/Info.plist"; plutil -create xml1 "$P"
for kv in CFBundleExecutable=ChromeOSVM CFBundleIdentifier=io.github.chromeos-arm64-vm CFBundleName="ChromeOS VM" CFBundlePackageType=APPL CFBundleIconFile=icon CFBundleShortVersionString=1.0 CFBundleVersion=1 LSMinimumSystemVersion=13.0 VMHome="$R"; do plutil -insert "${kv%%=*}" -string "${kv#*=}" "$P"; done
plutil -insert NSHighResolutionCapable -bool true "$P"
codesign -s - "$T/a.app" 2>/dev/null
[ ! -e "$OUT" ] || mv "$OUT" "$T/old.app"
mv "$T/a.app" "$OUT"; echo "built $OUT"
