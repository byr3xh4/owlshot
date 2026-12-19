#!/usr/bin/env bash
# Builds build/Owlshot.app (universal arm64 + x86_64), gates on `--selftest all`, packages build/Owlshot-macOS.dmg
# and build/Owlshot-macOS.zip (the in-app updater's download).
# Usage: [OWLSHOT_VERSION=1.2.3] scripts/build_app.sh        (macOS 14+, Xcode command line tools)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build"
APP="$OUT/Owlshot.app"
DMG="$OUT/Owlshot-macOS.dmg"
ZIP="$OUT/Owlshot-macOS.zip"
ICONSET="$OUT/AppIcon.iconset"
STAGE="$OUT/dmg"
ARCHS=(--arch arm64 --arch x86_64)

cd "$ROOT"
rm -rf "$APP" "$DMG" "$ZIP" "$ICONSET" "$STAGE"
mkdir -p "$OUT"

echo "==> swift build (release, arm64 + x86_64)"
swift build -c release "${ARCHS[@]}"
BIN="$(swift build -c release "${ARCHS[@]}" --show-bin-path)/Owlshot"
lipo "$BIN" -verify_arch arm64 x86_64

echo "==> bundle"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN" "$APP/Contents/MacOS/Owlshot"
# Drop debug + local symbols (object-file build paths of the CI runner); before codesign, which seals the binary.
strip -S -x "$APP/Contents/MacOS/Owlshot"
cp "$ROOT/Info.plist" "$APP/Contents/Info.plist"
cp -R "$ROOT"/Resources/*.lproj "$APP/Contents/Resources/"
# Shared emoji catalog (monorepo shared/, also embedded in the Windows exe).
cp "$ROOT/../shared/emoji_catalog.json" "$APP/Contents/Resources/emoji_catalog.json"
printf 'APPL????' > "$APP/Contents/PkgInfo"
if [ -n "${OWLSHOT_VERSION:-}" ]; then  # release builds take the version from the git tag
    plutil -replace CFBundleShortVersionString -string "$OWLSHOT_VERSION" "$APP/Contents/Info.plist"
fi
plutil -lint "$APP/Contents/Info.plist"

echo "==> AppIcon.icns (rendered from OwlLogo.swift)"
"$APP/Contents/MacOS/Owlshot" --make-iconset "$ICONSET"
iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/AppIcon.icns"
rm -rf "$ICONSET"

echo "==> codesign (ad-hoc)"
codesign --force --sign - "$APP"
codesign --verify --strict --verbose=2 "$APP"

echo "==> selftest gate"
if ! "$APP/Contents/MacOS/Owlshot" --selftest all; then
    echo "selftest failed: no DMG built" >&2
    exit 1
fi

echo "==> dmg"
mkdir -p "$STAGE"
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
hdiutil create -volname "Owlshot" -srcfolder "$STAGE" -fs HFS+ -format UDZO -ov "$DMG"
rm -rf "$STAGE"

echo "==> zip (updater asset)"
ditto -c -k --sequesterRsrc --keepParent "$APP" "$ZIP"

echo "==> done: $DMG, $ZIP"
