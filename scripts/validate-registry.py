"""Validate the public discovery registry before publishing it."""
import json
import re
import hashlib
import importlib.util
import zipfile
from pathlib import Path
from urllib.parse import urlparse

ROOT = Path(__file__).resolve().parents[1]
data = json.loads((ROOT / "registry/registry.json").read_text(encoding="utf-8"))
assert data["schemaVersion"] == 1
assert isinstance(data["addons"], list)
seen = set()
spec = importlib.util.spec_from_file_location("bcm_feed", ROOT / "scripts/bcm-feed.py")
feed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(feed)
for addon in data["addons"]:
    for key in ("id", "name", "summary", "author", "maintainer", "source",
                "support", "packageId", "version", "platform", "firmware",
                "devices", "requires", "license", "risk", "state"):
        assert addon.get(key), f"{addon.get('id', '?')}: missing {key}"
    assert re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", addon["id"])
    assert addon["id"] not in seen
    seen.add(addon["id"])
    assert addon["state"] in ("source-only", "installable")
    icon = addon.get("icon")
    assert isinstance(icon, dict) and set(icon) == {"path", "alt"}
    assert re.fullmatch(r"icons/[a-z0-9-]+\.(?:svg|png)", icon["path"])
    assert icon["alt"].strip() and len(icon["alt"]) <= 120
    assert (ROOT / "site" / icon["path"]).is_file(), f"{addon['id']}: missing icon"
    for key in ("source", "support", "upstream", "sourceRelease"):
        if addon.get(key):
            parsed = urlparse(addon[key])
            assert parsed.scheme == "https" and parsed.netloc
    artifact = addon.get("artifact")
    if addon["state"] == "installable":
        assert artifact and artifact["version"] == addon["version"]
        parsed = urlparse(artifact["url"])
        assert parsed.scheme == "https" and parsed.netloc
        assert parsed.netloc == "t-rex-xp.github.io" and re.fullmatch(
            r"/bc-manager/addons/[a-z0-9-]+-[0-9]+(?:\.[0-9]+){3}\.zip", parsed.path)
        assert urlparse(artifact["url"]).path.endswith(
            f"/{addon['id']}-{addon['version']}.zip")
        repository_path = artifact.get("repositoryPath")
        assert repository_path == f"addons/{addon['id']}/{addon['version']}.zip"
        package = ROOT / repository_path
        assert package.is_file(), f"{addon['id']}: missing package"
        assert re.fullmatch(r"[0-9a-f]{64}", artifact["sha256"])
        assert isinstance(artifact["size"], int) and artifact["size"] > 0
        body = package.read_bytes()
        assert len(body) == artifact["size"], f"{addon['id']}: size mismatch"
        assert hashlib.sha256(body).hexdigest() == artifact["sha256"], f"{addon['id']}: digest mismatch"
        with zipfile.ZipFile(package) as archive:
            assert archive.testzip() is None, f"{addon['id']}: corrupt ZIP"
            names = archive.namelist()
            assert len(names) == len(set(names)), f"{addon['id']}: duplicate ZIP entries"
            manifest = archive.read("MANIFEST").decode("utf-8")
            assert f"Package-Id: {addon['packageId']}" in manifest.splitlines()
            assert f"Package-Version: {addon['version']}" in manifest.splitlines()
        assert feed.public_archive(package) == addon["packageId"], f"{addon['id']}: unsafe ZIP"
    else:
        assert artifact is None
print(f"Validated {len(seen)} registry add-on(s)")
