"""Mirror reviewed registry ZIPs into the static Pages publication."""
import hashlib
import json
from pathlib import Path
from urllib.parse import urlparse
from urllib.request import urlopen

root = Path(__file__).resolve().parents[1]
registry = json.loads((root / "registry/registry.json").read_text(encoding="utf-8"))
destination = root / "site/addons"
destination.mkdir(parents=True, exist_ok=True)
for addon in registry["addons"]:
    artifact = addon.get("artifact")
    if not artifact:
        continue
    name = Path(urlparse(artifact["url"]).path).name
    with urlopen(artifact["sourceUrl"], timeout=60) as response:
        body = response.read(artifact["size"] + 1)
    assert len(body) == artifact["size"], f"{name}: unexpected size"
    assert hashlib.sha256(body).hexdigest() == artifact["sha256"], f"{name}: checksum mismatch"
    (destination / name).write_bytes(body)
    print(f"Staged {name}: {len(body)} bytes")
