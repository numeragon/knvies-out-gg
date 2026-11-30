import json, os, sys, time, urllib.error
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from asc_status import get
for state in ("PROCESSING", "FAILED", "INVALID", "VALID"):
    try:
        data = get("/v1/builds", {"filter[processingState]": state, "limit": "10", "fields[builds]": "version,uploadedDate,processingState", "include": "app"}).get("data", [])
        print(state, "->", len(data))
        for b in data:
            print("  ", b["attributes"], b["relationships"]["app"]["data"]["id"])
    except Exception as e:
        print(state, "FAILED", type(e).__name__)
        time.sleep(3)
try:
    get("/v1/apps/6840603620/builds", {"limit": "1"})
    print("app-builds OK")
except urllib.error.HTTPError as e:
    print("app-builds HTTP", e.code, e.read()[:300])
