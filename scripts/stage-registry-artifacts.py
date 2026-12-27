"""Stage registry ZIPs from immutable repository packages into Pages."""
import hashlib
import json
from pathlib import Path
from urllib.parse import urlparse

root = Path(__file__).resolve().parents[1]
registry = json.loads((root / "registry/registry.json").read_text(encoding="utf-8"))
destination = root / "site/addons"
destination.mkdir(parents=True, exist_ok=True)
for addon in registry["addons"]:
    artifact = addon.get("artifact")
    if not artifact:
        continue
    name = Path(urlparse(artifact["url"]).path).name
    body = (root / artifact["repositoryPath"]).read_bytes()
    assert len(body) == artifact["size"], f"{name}: unexpected size"
    assert hashlib.sha256(body).hexdigest() == artifact["sha256"], f"{name}: checksum mismatch"
    (destination / name).write_bytes(body)
    print(f"Staged {name}: {len(body)} bytes")
