#!/bin/bash
# fetch-ipa.sh - locate the decrypted source IPA for CI
#
# Resolution order:
#   1. $IPA_URL               (single .ipa)
#   2. $IPA_PART_URLS         (comma separated split parts, cat'ed together)
#   3. ipa/*.ipa in the repo  (plain commit or git-lfs)
#
#   ./fetch-ipa.sh <output path>
set -euo pipefail

OUT="${1:?usage: fetch-ipa.sh <output>}"

if [ -n "${IPA_URL:-}" ]; then
    echo "== downloading $IPA_URL"
    curl -fL --retry 3 --retry-delay 5 -o "$OUT" "$IPA_URL"
elif [ -n "${IPA_PART_URLS:-}" ]; then
    echo "== downloading split parts"
    : > "$OUT"
    i=0
    IFS=',' read -ra PARTS <<< "$IPA_PART_URLS"
    TOTAL=${#PARTS[@]}
    for p in "${PARTS[@]}"; do
        i=$((i + 1))
        echo "   part $i/$TOTAL"
        curl -fL --retry 3 --output "$RUNNER_TEMP/part.$i" "$p"
        cat "$RUNNER_TEMP/part.$i" >> "$OUT"
        rm -f "$RUNNER_TEMP/part.$i"
    done
else
    SRC="$(/bin/ls ipa/*.ipa 2>/dev/null | head -n1 || true)"
    if [ -z "$SRC" ]; then
        echo "!! no IPA: set IPA_URL or IPA_PART_URLS, or commit ipa/*.ipa (git lfs)" >&2
        exit 1
    fi
    echo "== using $SRC"
    cp "$SRC" "$OUT"
fi

SIZE=$(stat -f %z "$OUT")
echo "== source ipa: $SIZE bytes"
# sanity: a zip starts with PK\x03\x04
MAGIC=$(head -c 4 "$OUT" | od -An -tx1 | tr -d ' \n')
if [ "$MAGIC" != "504b0304" ]; then
    echo "!! not a zip/ipa (magic $MAGIC)" >&2
    exit 1
fi
