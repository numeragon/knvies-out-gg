#!/usr/bin/env python3
"""Diagnose: list apps visible to the API key and recent builds/uploads."""

import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from asc_status import get  # noqa: E402


def show(path: str, params: dict) -> None:
    try:
        payload = get(path, params)
    except urllib.error.HTTPError as error:
        print(f"{path} -> HTTP {error.code} {error.read()[:300]}")
        return
    for item in payload.get("data", []):
        print(f"{path} {json.dumps(item.get('attributes', {}))}")


def main() -> int:
    apps = get("/v1/apps", {"fields[apps]": "bundleId,name,sku", "limit": "50"}).get("data", [])
    print(f"APPS={len(apps)}")
    for app in apps:
        print(f"APP {app['id']} {json.dumps(app.get('attributes', {}))}")
    for app in apps:
        show(
            "/v1/builds",
            {
                "filter[app]": app["id"],
                "sort": "-uploadedDate",
                "limit": "5",
                "fields[builds]": "version,uploadedDate,processingState",
            },
        )
    show(
        "/v1/buildUploads",
        {"sort": "-uploadedDate", "limit": "10", "fields[buildUploads]": "cfBundleVersion,cfBundleShortVersionString,uploadedDate,state"},
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
