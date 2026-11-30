#!/bin/bash
# sign.sh - re-sign the patched app on macOS (required before install / TestFlight)
#
#   ./sign.sh <unsigned.ipa> <output.ipa> <signing-identity>
#
#   signing-identity examples:
#     "Apple Development: you@example.com (XXXXXXXXXX)"
#     "Apple Distribution: Your Team (XXXXXXXXXX)"
#
# 元 IPA の entitlements は NetEase のチーム/バンドル ID を持っているため、
# そのままでは App Store Connect に弾かれる。プロファイルから entitlements を作り直し、
# application-identifier / keychain-access-groups を自分のチームとバンドル ID に差し替える。
#
# PlugIns（ウィジェット/通知拡張）は別 App ID のプロファイルが必要なため既定で削除する。
# 残したい場合は KO_KEEP_PLUGINS=1 を付け、各拡張用のプロファイルも用意すること。
set -euo pipefail

IPA="${1:?usage: sign.sh <unsigned.ipa> <out.ipa> <identity>}"
OUT="${2:?}"
IDENTITY="${3:?}"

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

echo "== thin fat binaries to arm64"
# App Store は arm64 以外のスライス（armv7 等）を拒否する（ITMS-90125）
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

# 元の entitlements は使わない（チーム ID が違うため）
rm -f "$APP/archived-expanded-entitlements.xcent"

echo "== plugins"
# 拡張ごとのプロファイルが 3 つ揃っていれば残す（元アプリとの差分を減らす）
if [ -n "${PROFILE_NSE:-}" ] && [ -n "${PROFILE_VW:-}" ] && [ -n "${PROFILE_VWI:-}" ]; then
    KO_KEEP_PLUGINS=1
fi
if [ "${KO_KEEP_PLUGINS:-0}" = "1" ]; then
    echo "   keeping PlugIns"
else
    rm -rf "$APP/PlugIns"
    echo "   removed PlugIns"
fi

# appex 1 つ分の entitlements を作り、バンドル ID を <app>.<suffix> に付け替える
make_appex_ents() {
    local ext="$1" suffix="$2" prof="$3"
    local ents="$WORK/appex_ents.plist"
    security cms -D -i "$prof" > "$WORK/appex.plist"
    /usr/libexec/PlistBuddy -x -c 'Print :Entitlements' "$WORK/appex.plist" > "$ents"
    local id="$TEAM.$BUNDLE.$suffix"
    /usr/libexec/PlistBuddy -c "Set :application-identifier $id" "$ents"
    /usr/libexec/PlistBuddy -c "Set :com.apple.developer.team-identifier $TEAM" "$ents"
    /usr/libexec/PlistBuddy -c "Delete :keychain-access-groups" "$ents" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Add :keychain-access-groups array" "$ents"
    /usr/libexec/PlistBuddy -c "Add :keychain-access-groups:0 string $id" "$ents"
    /usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $id" "$ext/Info.plist"
    cp "$prof" "$ext/embedded.mobileprovision"
    printf '%s' "$ents"
}

echo "== swift support"
# App Store は Swift 成果物に SwiftSupport/ と Frameworks/ の両方への同梱を要求する
# （90424/90426/90429）。署名は両方とも自チームで揃え、SwiftSupport は署名後の
# Frameworks から上書きコピーして完全に同一ファイルにする（90433 対策）。
SWIFT_REFS="$(find "$APP" -type f \( -name '*.dylib' -o -perm -111 \) -print0 2>/dev/null \
    | xargs -0 otool -L 2>/dev/null \
    | grep -oE 'libswift[^/]+\.dylib' | sort -u || true)"
if [ -n "$SWIFT_REFS" ]; then
    SWIFT_DEST="$WORK/SwiftSupport/iphoneos"
    mkdir -p "$SWIFT_DEST" "$APP/Frameworks"

    SWIFT_LIB_DIRS=()
    DEV="$(xcode-select -p)/Toolchains/XcodeDefault.xctoolchain/usr/lib"
    for dir in "$DEV"/swift*/iphoneos; do [ -d "$dir" ] && SWIFT_LIB_DIRS+=("$dir"); done
    # 既定のツールチェーンに無いオーバーレイ（Concurrency 等）は他の Xcode から探す
    for dir in /Applications/Xcode*.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib/swift*/iphoneos; do
        [ -d "$dir" ] && SWIFT_LIB_DIRS+=("$dir")
    done

    printf '%s\n' "$SWIFT_REFS" | while read -r lib; do
        for dir in "${SWIFT_LIB_DIRS[@]}"; do
            if [ ! -f "$dir/$lib" ]; then continue; fi
            [ -f "$SWIFT_DEST/$lib" ] || cp -p "$dir/$lib" "$SWIFT_DEST/$lib"
            [ -f "$APP/Frameworks/$lib" ] || cp -p "$dir/$lib" "$APP/Frameworks/$lib"
            break
        done
    done
    # 参照はあるが 1 つも補えなかった場合は、ランタイム一式を両方に入れる
    if ! /bin/ls "$SWIFT_DEST"/*.dylib >/dev/null 2>&1; then
        for dir in "${SWIFT_LIB_DIRS[@]}"; do
            if [ -d "$dir" ]; then
                cp -p "$dir"/libswift*.dylib "$SWIFT_DEST/" 2>/dev/null || true
                cp -p "$dir"/libswift*.dylib "$APP/Frameworks/" 2>/dev/null || true
                break
            fi
        done
    fi
    if ! /bin/ls "$SWIFT_DEST"/*.dylib >/dev/null 2>&1; then
        echo "!! SwiftSupport を生成できませんでした（Swift ランタイムが見つかりません）"
        exit 1
    fi
    for ref in $SWIFT_REFS; do
        [ -f "$SWIFT_DEST/$ref" ] && [ -f "$APP/Frameworks/$ref" ] || echo "   missing SwiftSupport lib: $ref"
    done
    chmod 644 "$SWIFT_DEST"/*.dylib 2>/dev/null || true
    chmod 755 "$APP/Frameworks"/*.dylib 2>/dev/null || true
    echo "   refs=$(printf '%s\n' "$SWIFT_REFS" | wc -l | tr -d ' ') libs=$(/bin/ls "$SWIFT_DEST" | wc -l | tr -d ' ')"
else
    echo "   no Swift runtime dependencies; skipping SwiftSupport"
fi

echo "== sign nested binaries first"
if [ -f "$APP/Frameworks/KnivesOverlay.framework/KnivesOverlay.dylib" ]; then
    install_name_tool -id "@rpath/KnivesOverlay.framework/KnivesOverlay.dylib" \
        "$APP/Frameworks/KnivesOverlay.framework/KnivesOverlay.dylib" 2>/dev/null || true
fi
find "$APP/Frameworks" -name "*.framework" | while read -r fw; do
    EXEC="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$fw/Info.plist" 2>/dev/null || true)"
    [ -n "$EXEC" ] || EXEC="$(basename "$fw" .framework)"
    if [ -f "$fw/$EXEC" ]; then
        codesign -f -s "$IDENTITY" --timestamp=none --entitlements "$ENTS" "$fw/$EXEC"
    fi
done
# Swift ランタイムは Xcode の export と同じく entitlements なし・セキュアタイムスタンプ付きで署名する
find "$APP/Frameworks" -name 'libswift*.dylib' -exec codesign -f -s "$IDENTITY" --timestamp {} \;
find "$APP/Frameworks" -name "*.dylib" ! -name 'libswift*.dylib' -exec codesign -f -s "$IDENTITY" --timestamp=none --entitlements "$ENTS" {} \;
if [ "${KO_KEEP_PLUGINS:-0}" = "1" ]; then
    sign_appex() {
        local ext="$APP/PlugIns/$1"
        [ -d "$ext" ] || return 0
        local e
        e="$(make_appex_ents "$ext" "$2" "$3")"
        echo "   appex $1 -> $TEAM.$BUNDLE.$2"
        codesign -f -s "$IDENTITY" --timestamp=none --entitlements "$e" "$ext"
    }
    sign_appex NotificationServiceExtension NSE "$PROFILE_NSE"
    sign_appex VisionWidgetExtension VW "$PROFILE_VW"
    sign_appex VisionWidgetIntent VWI "$PROFILE_VWI"
fi

echo "== sign bundle"
codesign -f -s "$IDENTITY" --entitlements "$ENTS" "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"

# SwiftSupport は Apple 署名済みのまま残す（Xcode の export と同じで Frameworks 側とは別物）。
# Frameworks 側の libswift は上で自チーム署名済み。両方に存在することを確認する。
if [ -d "$WORK/SwiftSupport/iphoneos" ]; then
    for s in "$WORK/SwiftSupport/iphoneos"/*.dylib; do
        [ -e "$s" ] || continue
        name="$(basename "$s")"
        f="$APP/Frameworks/$name"
        if [ ! -f "$f" ]; then
            echo "!! $name が Frameworks にありません"
            exit 1
        fi
        codesign --verify --strict "$f"
    done
    echo "   SwiftSupport and Frameworks both contain $( /bin/ls "$WORK/SwiftSupport/iphoneos" | wc -l | tr -d ' ' ) swift libs"
fi

echo "== entitlement summary"
codesign -d --entitlements :- "$APP" 2>/dev/null | /usr/libexec/PlistBuddy -c 'Print :application-identifier' /dev/stdin 2>/dev/null || true

echo "== pack"
rm -rf "$WORK/META-INF"
TARGETS=(Payload)
[ -d "$WORK/SwiftSupport" ] && TARGETS+=(SwiftSupport)
( cd "$WORK" && zip -qry "$OUT" "${TARGETS[@]}" )
echo "ok -> $OUT"
