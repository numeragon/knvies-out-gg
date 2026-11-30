#!/bin/bash
# sign-app.sh - 展開済み .app を配布プロファイルで署名する（再パックなし）
#
#   KO_PROFILE=/path/profile.mobileprovision ./sign-app.sh <App.app> <identity>
#
# entitlements はプロファイルから作り直す（元アプリの NetEase 向けを捨てる）。
# exportArchive 前に署名しておくと、export が正しい entitlements を読む。
set -euo pipefail

APP="${1:?usage: KO_PROFILE=... sign-app.sh <app> <identity>}"
IDENTITY="${2:?identity required}"
PROFILE="${KO_PROFILE:?KO_PROFILE is required}"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== fix permissions"
chmod -R u+rwX "$APP"
find "$APP" -type f -perm -111 -exec chmod 755 {} \;
if [ -f "$APP/Game" ]; then chmod 755 "$APP/Game"; fi
find "$APP/Frameworks" -name "*.dylib" -exec chmod 755 {} \; 2>/dev/null || true

echo "== thin fat binaries to arm64"
find "$APP" -type f | while read -r f; do
    MAGIC=$(xxd -l 4 -p "$f" 2>/dev/null || true)
    case "$MAGIC" in
        cafebabe|cafebabf|bebafeca)
            if lipo -info "$f" 2>/dev/null | grep -q arm64; then
                lipo -thin arm64 "$f" -output "$f.thin" && mv "$f.thin" "$f"
                chmod 755 "$f"
                echo "   thinned $(basename "$f")"
            fi
            ;;
    esac
done

echo "== entitlements from profile"
security cms -D -i "$PROFILE" > "$WORK/profile.plist"
ENTSRC="$WORK/profile_ents.plist"
/usr/libexec/PlistBuddy -x -c 'Print :Entitlements' "$WORK/profile.plist" > "$ENTSRC" 2>/dev/null \
    || { echo "!! profile has no Entitlements"; exit 1; }

TEAM="$(/usr/libexec/PlistBuddy -c 'Print :com.apple.developer.team-identifier' "$ENTSRC")"
BUNDLE="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Info.plist")"
PRODID="$TEAM.$BUNDLE"
echo "   team=$TEAM bundle=$BUNDLE"

ENTS="$WORK/ents.plist"
cp "$ENTSRC" "$ENTS"
/usr/libexec/PlistBuddy -c "Set :application-identifier $PRODID" "$ENTS"
/usr/libexec/PlistBuddy -c "Set :com.apple.developer.team-identifier $TEAM" "$ENTS"
/usr/libexec/PlistBuddy -c "Delete :keychain-access-groups" "$ENTS" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :keychain-access-groups array" "$ENTS"
/usr/libexec/PlistBuddy -c "Add :keychain-access-groups:0 string $PRODID" "$ENTS"
cp "$ENTSRC" "$WORK/ents-original.plist"
rm -f "$APP/archived-expanded-entitlements.xcent"

echo "== plugins"
rm -rf "$APP/PlugIns"
echo "   removed PlugIns"

echo "== sign nested binaries first"
if [ -f "$APP/Frameworks/KnivesOverlay.framework/KnivesOverlay.dylib" ]; then
    install_name_tool -id "@rpath/KnivesOverlay.framework/KnivesOverlay.dylib" \
        "$APP/Frameworks/KnivesOverlay.framework/KnivesOverlay.dylib" 2>/dev/null || true
fi
find "$APP/Frameworks" -type d -name "*.framework" | while read -r fw; do
    EXEC="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$fw/Info.plist" 2>/dev/null || true)"
    [ -n "$EXEC" ] || EXEC="$(basename "$fw" .framework)"
    if [ -f "$fw/$EXEC" ]; then
        codesign -f -s "$IDENTITY" --timestamp=none --entitlements "$ENTS" "$fw/$EXEC"
    fi
done
find "$APP/Frameworks" -name "*.dylib" -exec codesign -f -s "$IDENTITY" --timestamp=none --entitlements "$ENTS" {} \;

echo "== sign bundle"
codesign -f -s "$IDENTITY" --entitlements "$ENTS" "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"
echo "signed -> $APP"
