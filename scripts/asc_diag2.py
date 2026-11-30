import json, os, sys
sys.path.insert(0, "scripts")
from asc_status import get
apps = get("/v1/apps", {"fields[apps]": "bundleId,name", "limit": "50"}).get("data", [])
for app in apps:
    data = get("/v1/builds", {"filter[app]": app["id"], "sort": "-uploadedDate", "limit": "3", "fields[builds]": "version,uploadedDate,processingState"}).get("data", [])
    print(app["attributes"]["bundleId"], "->", [(b["attributes"]["version"], b["attributes"]["processingState"]) for b in data] or "none")
data = get("/v1/builds", {"sort": "-uploadedDate", "limit": "20", "fields[builds]": "version,uploadedDate,processingState", "include": "app"}).get("data", [])
print("ALL_BUILDS", len(data))
for b in data:
    print(b["attributes"], b.get("relationships", {}).get("app", {}).get("data", {}).get("id"))
