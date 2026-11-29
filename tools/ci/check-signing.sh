#!/bin/bash
# check-signing.sh - preflight the signing material before running CI (macOS)
#
#   ./check-signing.sh <cert.p12> <p12-password> <profile.mobileprovision> <bundle-id>
#
# CI を回す前に、証明書・プロファイル・Bundle ID が噛み合っているかローカルで確認します。
set -uo pipefail

P12="${1:?usage: check-signing.sh <p12> <password> <profile> <bundle-id>}"
PW="${2:?}"
PROFILE="${3:?}"
BUNDLE="${4:?}"

fail() { echo "NG  $*"; exit 1; }
ok() { echo "OK  $*"; }

[ -f "$P12" ] || fail "p12 が見つかりません"
[ -f "$PROFILE" ] || fail "profile が見つかりません"

K="$(mktemp -d)/pre.keychain-db"
KP="preflight"
security create-keychain -p "$KP" "$K" >/dev/null
security unlock-keychain -p "$KP" "$K" >/dev/null
if security import "$P12" -k "$K" -P "$PW" -T /usr/bin/codesign >/dev/null 2>&1; then
    ok "p12 をインポートできました（パスワード一致）"
else
    fail "p12 をインポートできません（パスワード誤り or 秘密鍵なし）"
fi

ID="$(security find-identity -v -p codesigning "$K" | grep -E 'Apple (Distribution|Development)' | head -n1 | sed -E 's/.*"(.*)".*/\1/')"
if [ -n "$ID" ]; then ok "署名 ID: $ID"; else fail "コード署名できる証明書が p12 に含まれていません"; fi
case "$ID" in
    "Apple Distribution"*) ok "配布用証明書です（TestFlight 可）" ;;
    "Apple Development"*) echo "WARN 開発用証明書です（TestFlight には配布用推奨）" ;;
esac

security delete-keychain "$K" >/dev/null 2>&1 || true

TMP="$(mktemp)"
if security cms -D -i "$PROFILE" > "$TMP" 2>/dev/null; then ok "profile を読めました"; else fail "profile が壊れています"; fi

APP_ID="$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:application-identifier' "$TMP" 2>/dev/null || true)"
EXP="$(/usr/libexec/PlistBuddy -c 'Print :ExpirationDate' "$TMP" 2>/dev/null || true)"
echo "    profile app id : ${APP_ID:-?}"
echo "    profile 失効    : ${EXP:-?}"

case "$APP_ID" in
    *".$BUNDLE"|"$BUNDLE") ok "Bundle ID と一致: $BUNDLE" ;;
    "") fail "profile から application-identifier を取得できません" ;;
    *) fail "Bundle ID 不一致: profile=$APP_ID / app=$BUNDLE" ;;
esac

if /usr/libexec/PlistBuddy -c 'Print :ProvisionsAllDevices' "$TMP" >/dev/null 2>&1; then
    echo "WARN Ad Hoc / 開発用 profile です（TestFlight には App Store 用を推奨）"
fi

DEV="$(/usr/libexec/PlistBuddy -c 'Print :DeveloperCertificates:0' "$TMP" 2>/dev/null | head -c 32)"
[ -n "$DEV" ] && ok "profile に証明書が含まれています"

rm -f "$TMP"
echo "preflight 完了"
