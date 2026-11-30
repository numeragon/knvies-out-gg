#!/usr/bin/env python3
"""Diagnose: per-app builds with retries."""

import json
import os
import sys
import time
import urllib.error

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from asc_status import get  # noqa: E402


def retry(path: str, params: dict, tries: int = 3):
    last = None
    for _ in range(tries):
        try:
            return get(path, params)
        except Exception as error:  # noqa: BLE001
            last = error
            time.sleep(5)
    print(f"{path} FAILED {type(last).__name__}")
    return {"data": []}


def main() -> int:
    apps = retry("/v1/apps", {"fields[apps]": "bundleId,name", "limit": "50"}).get("data", [])
    for app in apps:
        data = retry(
            f"/v1/apps/{app['id']}/builds",
            {
                "sort": "-uploadedDate",
                "limit": "5",
                "fields[builds]": "version,uploadedDate,processingState",
            },
        ).get("data", [])
        print(
            app["attributes"]["bundleId"],
            "->",
            [(b["attributes"]["version"], b["attributes"]["processingState"]) for b in data] or "none",
        )
    for version in ("24", "23"):
        data = retry(
            "/v1/builds",
            {"filter[version]": version, "limit": "10", "fields[builds]": "version,processingState"},
        ).get("data", [])
        print(f"version {version} -> {json.dumps([b['attributes'] for b in data])}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
