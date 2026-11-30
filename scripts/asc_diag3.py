import json, os, sys, time, urllib.error
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from asc_status import get
data = get("/v1/builds", {"filter[processingState]": "VALID", "limit": "20", "fields[builds]": "version,uploadedDate,processingState"}).get("data", [])
for b in data:
    print("BUILD", b["id"], json.dumps(b["attributes"]))
    try:
        app = get(f"/v1/builds/{b['id']}/app", {"fields[apps]": "bundleId,name"})["data"]
        print("   app", app["attributes"])
    except Exception as e:
        print("   app FAILED", type(e).__name__)
