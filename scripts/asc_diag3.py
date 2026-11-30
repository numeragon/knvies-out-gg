import json, os, sys, time, urllib.error
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from asc_status import get
for app_id in ("6840603620",):
    app = get(f"/v1/apps/{app_id}", {"fields[apps]": "bundleId,name,createdDate,sku"})["data"]
    print("APP", json.dumps(app["attributes"]))
try:
    up = get("/v1/buildUploads/c7c75317-6ebb-4b25-9f85-39c3e81111aa")["data"]
    print("UPLOAD", json.dumps(up["attributes"]))
    rel = up.get("relationships", {})
    print("REL", json.dumps(rel))
    b = get("/v1/buildUploads/c7c75317-6ebb-4b25-9f85-39c3e81111aa/build", {"fields[builds]": "version,processingState"})["data"]
    print("BUILD", json.dumps(b))
except urllib.error.HTTPError as e:
    print("UPLOAD HTTP", e.code, e.read()[:400])
except Exception as e:
    print("UPLOAD FAILED", type(e).__name__, e)
