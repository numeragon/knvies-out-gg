#!/usr/bin/env python3
"""Wait for an App Store Connect buildUpload to finish and fail on ITMS errors.

`altool --wait` returns 0 even when processing ends in FAILED, so CI succeeds by
mistake. This script polls the upload record and exits non-zero on failure.
"""

import json
import sys
import time
import urllib.error

from asc_status import get


def main() -> int:
    upload_id = sys.argv[1]
    for _ in range(60):
        try:
            data = get(f"/v1/buildUploads/{upload_id}")["data"]
        except urllib.error.HTTPError as error:
            print(f"buildUploads 取得失敗: HTTP {error.code}")
            return 1
        state = (data.get("attributes") or {}).get("state") or {}
        current = state.get("state", "UNKNOWN")
        print(f"upload state: {current}")
        if current == "PROCESSING":
            time.sleep(15)
            continue
        for item in state.get("errors") or []:
            print(f"ITMS-{item.get('code')}: {item.get('description')}")
        for item in state.get("warnings") or []:
            print(f"warning ITMS-{item.get('code')}: {item.get('description')}")
        print(json.dumps({"state": current, "errors": state.get("errors") or []}))
        return 0 if current == "COMPLETE" else 1
    print("処理がタイムアウトしました")
    return 1


if __name__ == "__main__":
    sys.exit(main())
