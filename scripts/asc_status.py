#!/usr/bin/env python3
"""Print the latest App Store Connect builds and their TestFlight states."""

import base64
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

import jwt

BASE = "https://api.appstoreconnect.apple.com"


def private_key() -> str:
    raw = os.environ["ASC_KEY_P8"].replace("\\n", "\n").strip()
    if not raw.startswith("-----BEGIN"):
        raw = base64.b64decode(raw).decode()
    return raw


def token() -> str:
    now = int(time.time())
    return jwt.encode(
        {
            "iss": os.environ["ASC_ISSUER_ID"],
            "iat": now,
            "exp": now + 900,
            "aud": "appstoreconnect-v1",
        },
        private_key(),
        algorithm="ES256",
        headers={"kid": os.environ["ASC_KEY_ID"], "typ": "JWT"},
    )


def get(path: str, params: dict | None = None) -> dict:
    url = BASE + path
    if params:
        url += "?" + urllib.parse.urlencode(params)
    request = urllib.request.Request(
        url,
        headers={"Authorization": f"Bearer {token()}", "Accept": "application/json"},
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.loads(response.read())


def main() -> int:
    bundle = os.environ["BUNDLE_ID"]
    apps = get(
        "/v1/apps",
        {"filter[bundleId]": bundle, "fields[apps]": "bundleId,name", "limit": "5"},
    ).get("data", [])
    if not apps:
        print(f"NO_APP_RECORD bundle_id={bundle}")
        return 1
    app = apps[0]
    print(f"APP id={app['id']} bundle={app['attributes'].get('bundleId')} name={app['attributes'].get('name')}")

    params = {
        "filter[app]": app["id"],
        "sort": "-uploadedDate",
        "limit": "10",
        "fields[builds]": "version,uploadedDate,processingState,expired,minOsVersion",
    }
    number = os.environ.get("BUILD_NUMBER", "")
    if number:
        params["filter[version]"] = number

    builds = get("/v1/builds", params).get("data", [])
    if not builds:
        print("NO_BUILDS")
        return 0

    for build in builds:
        attrs = build["attributes"]
        print(
            f"BUILD id={build['id']} version={attrs.get('version')} "
            f"uploaded={attrs.get('uploadedDate')} processingState={attrs.get('processingState')} "
            f"expired={attrs.get('expired')} minOs={attrs.get('minOsVersion')}"
        )
        try:
            detail = get(
                f"/v1/builds/{build['id']}/buildBetaDetail",
                {"fields[buildBetaDetails]": "internalBuildState,externalBuildState"},
            )["data"]
            print(f"  betaDetail {json.dumps(detail.get('attributes', {}))}")
        except urllib.error.HTTPError as error:
            print(f"  betaDetail HTTP {error.code}")
        try:
            groups = get(f"/v1/builds/{build['id']}/betaGroups").get("data", [])
            print(f"  groups {[g['attributes'].get('name') for g in groups] or 'none'}")
        except urllib.error.HTTPError as error:
            print(f"  groups HTTP {error.code}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
