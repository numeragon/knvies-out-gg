import json, os, sys, time, urllib.error
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from asc_status import get
def r(path, params=None, tries=3):
    for _ in range(tries):
        try:
            return get(path, params)
        except Exception as e:
            print("  retry", path, type(e).__name__)
            time.sleep(5)
    return {"data": None}
app = r("/v1/apps/6840603620", {"fields[apps]": "bundleId,name"})
print("APP", json.dumps(app.get("data") and app["data"]["attributes"]))
up = r("/v1/buildUploads/c7c75317-6ebb-4b25-9f85-39c3e81111aa")
print("UPLOAD", json.dumps((up.get("data") or {}).get("attributes")))
print("REL", json.dumps((up.get("data") or {}).get("relationships")))
b = r("/v1/buildUploads/c7c75317-6ebb-4b25-9f85-39c3e81111aa/build", {"fields[builds]": "version,processingState"})
print("BUILD", json.dumps(b.get("data")))
