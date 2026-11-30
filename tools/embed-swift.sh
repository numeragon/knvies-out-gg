#!/bin/bash
# embed-swift.sh - prebuilt .app に Swift ランタイムを用意する
#
#   ./embed-swift.sh <Game.app> <SwiftSupport/iphoneos の出力先>
#
# App Store は Swift 製バイナリに SwiftSupport/iphoneos と app/Frameworks の
# 両方への同梱を要求する（ITMS-90424/90426/90429）。
# Xcode の archive/export と同じ配置・同じ Apple 署名のままコピーし、
# Frameworks 側の再署名は exportArchive に任せる。
set -euo pipefail

APP="${1:?usage: embed-swift.sh <app> <swift-support-dir>}"
DEST="${2:?}"
mkdir -p "$DEST" "$APP/Frameworks"

REFS="$(find "$APP" -type f \( -name '*.dylib' -o -perm -111 \) -print0 2>/dev/null \
    | xargs -0 otool -L 2>/dev/null \
    | grep -oE 'libswift[^/]+\.dylib' | sort -u || true)"
if [ -z "$REFS" ]; then
    echo "no Swift runtime dependencies; SwiftSupport not needed"
    exit 0
fi

DEV="$(xcode-select -p)/Toolchains/XcodeDefault.xctoolchain/usr/lib"
DIRS=()
for dir in "$DEV"/swift*/iphoneos; do [ -d "$dir" ] && DIRS+=("$dir"); done
for dir in /Applications/Xcode*.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib/swift*/iphoneos; do
    [ -d "$dir" ] && DIRS+=("$dir")
done

while read -r lib; do
    for dir in "${DIRS[@]}"; do
        if [ ! -f "$dir/$lib" ]; then continue; fi
        [ -f "$DEST/$lib" ] || cp -p "$dir/$lib" "$DEST/$lib"
        [ -f "$APP/Frameworks/$lib" ] || cp -p "$dir/$lib" "$APP/Frameworks/$lib"
        break
    done
done <<< "$REFS"

if ! /bin/ls "$DEST"/*.dylib >/dev/null 2>&1; then
    for dir in "${DIRS[@]}"; do
        if [ -d "$dir" ]; then
            cp -p "$dir"/libswift*.dylib "$DEST/" 2>/dev/null || true
            cp -p "$dir"/libswift*.dylib "$APP/Frameworks/" 2>/dev/null || true
            break
        fi
    done
fi
if ! /bin/ls "$DEST"/*.dylib >/dev/null 2>&1; then
    echo "!! Swift ランタイムを用意できませんでした"
    exit 1
fi

for ref in $REFS; do
    if [ ! -f "$DEST/$ref" ] || [ ! -f "$APP/Frameworks/$ref" ]; then
        echo "   missing swift runtime: $ref"
    fi
done
chmod 755 "$APP/Frameworks"/*.dylib 2>/dev/null || true
chmod 644 "$DEST"/*.dylib 2>/dev/null || true
echo "swift runtimes: refs=$(printf '%s\n' "$REFS" | wc -l | tr -d ' ') placed=$(/bin/ls "$DEST" | wc -l | tr -d ' ')"
