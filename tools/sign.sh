#!/bin/bash
# sign.sh - re-sign the patched app on macOS (required before install / TestFlight)
#
#   ./sign.sh <unsigned.ipa> <output.ipa> <signing-identity>
#
#   signing-identity examples:
#     "Apple Development: you@example.com (XXXXXXXXXX)"
#     "Apple Distribution: Your Team (XXXXXXXXXX)"
#
# Requires: Xcode command line tools, a provisioning profile installed in
# ~/Library/MobileDevice/Provisioning Profiles, ldid (brew install ldid) optional.
set -euo pipefail

IPA="${1:?usage: sign.sh <unsigned.ipa> <out.ipa> <identity>}"
OUT="${2:?}"
IDENTITY="${3:?}"

# 出力先は cd 後に相対解決されないよう絶対化しておく
mkdir -p "$(dirname "$OUT")"
OUT="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== unpack"
unzip -q "$IPA" -d "$WORK"
APP="$(/bin/ls -d "$WORK"/Payload/*.app | head -n1)"

echo "== pick provisioning profile"
PROFILE=""
if [ -n "${KO_PROFILE:-}" ]; then
    PROFILE="$KO_PROFILE"
else
    # newest profile whose entitlements contain the app id
    if [ -d "$HOME/Library/MobileDevice/Provisioning Profiles" ]; then
        PROFILE="$(for p in "$HOME/Library/MobileDevice/Provisioning Profiles"/*.mobileprovision; do
            [ -e "$p" ] || continue
            if security cms -D -i "$p" 2>/dev/null | grep -q "$( /usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Info.plist" | sed 's/.*\.//')"; then
                echo "$p"; break
            fi
        done)"
    fi
fi
if [ -z "$PROFILE" ]; then
    echo "!! no provisioning profile found, set KO_PROFILE=/path/to/profile.mobileprovision"
    exit 1
fi
echo "   using $(basename "$PROFILE")"
cp "$PROFILE" "$APP/embedded.mobileprovision"

echo "== fix permissions"
chmod -R u+rwX "$APP"
find "$APP" -type f -perm -111 -exec chmod 755 {} \;
if [ -f "$APP/Game" ]; then chmod 755 "$APP/Game"; fi
find "$APP/Frameworks" -name "*.dylib" -exec chmod 755 {} \;

echo "== entitlements"
ENTS="$WORK/ents.plist"
if [ -f "$APP/archived-expanded-entitlements.xcent" ]; then
    cp "$APP/archived-expanded-entitlements.xcent" "$ENTS"
else
    security cms -D -i "$PROFILE" > "$WORK/profile.plist"
    /usr/libexec/PlistBuddy -x -c 'Print :Entitlements' "$WORK/profile.plist" > "$ENTS"
fi

echo "== sign nested binaries first"
find "$APP/Frameworks" -type d -name "*.framework" | while read -r fw; do
    NAME="$(basename "$fw" .framework)"
    if [ -f "$fw/$NAME" ]; then
        codesign -f -s "$IDENTITY" --timestamp=none --entitlements "$ENTS" "$fw/$NAME"
    fi
done
find "$APP/Frameworks" -name "*.dylib" -exec codesign -f -s "$IDENTITY" --entitlements "$ENTS" {} \;
find "$APP" -name "*.appex" -maxdepth 3 | while read -r ext; do
    codesign -f -s "$IDENTITY" --entitlements "$ENTS" "$ext"
done

echo "== sign bundle"
codesign -f -s "$IDENTITY" --entitlements "$ENTS" "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"

echo "== pack"
rm -rf "$WORK/META-INF"
( cd "$WORK" && zip -qry "$OUT" Payload )
echo "ok -> $OUT"
