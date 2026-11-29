#!/bin/bash
# bump-version.sh - set CFBundleVersion (and optionally CFBundleShortVersionString)
#
#   ./bump-version.sh <Payload/Game.app> <build-number> [<marketing-version>]
set -euo pipefail

APP="${1:?usage: bump-version.sh <app> <build> [<marketing>]}"
BUILD="${2:?build number required}"
MARKETING="${3:-}"

PB=/usr/libexec/PlistBuddy
PLIST="$APP/Info.plist"

CUR_ID="$($PB -c 'Print :CFBundleIdentifier' "$PLIST")"
CUR_VER="$($PB -c 'Print :CFBundleShortVersionString' "$PLIST" 2>/dev/null || echo 0)"
echo "bundle id : $CUR_ID"
echo "version   : $CUR_VER ($($PB -c 'Print :CFBundleVersion' "$PLIST" 2>/dev/null || echo '?'))"

$PB -c "Set :CFBundleVersion $BUILD" "$PLIST"
if [ -n "$MARKETING" ]; then
    $PB -c "Set :CFBundleShortVersionString $MARKETING" "$PLIST"
fi
echo "new       : ${MARKETING:-$CUR_VER} ($BUILD)"
