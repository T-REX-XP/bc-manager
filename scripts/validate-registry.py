"""Validate the public discovery registry before publishing it."""
import json
import re
import struct
from pathlib import Path
from urllib.parse import urlparse

import patch_releases as patches

ROOT = Path(__file__).resolve().parents[1]
HANDSET_ICONS = ROOT / "src/native/bcm-manager/assets/packages"
MAX_ICON_BYTES = 128 * 1024


def validate_icon(addon):
    addon_id = addon["id"]
    icon = addon.get("icon")
    assert isinstance(icon, dict) and set(icon) == {"path", "alt"}, addon_id
    assert re.fullmatch(r"icons/[a-z0-9-]+\.(?:svg|png)", icon["path"]), addon_id
    assert icon["alt"].strip() and len(icon["alt"]) <= 120, addon_id
    path = ROOT / "site" / icon["path"]
    assert path.is_file(), f"{addon_id}: missing public icon"
    assert 0 < path.stat().st_size <= MAX_ICON_BYTES, f"{addon_id}: invalid icon size"
    if path.suffix == ".png":
        image = path.read_bytes()
        assert len(image) >= 33 and image.startswith(
            b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR"
        ), f"{addon_id}: invalid PNG header"
        width, height = struct.unpack_from(">II", image, 16)
        assert 0 < width == height <= 128, f"{addon_id}: expected a square PNG up to 128×128"
        bundled = HANDSET_ICONS / f"{addon_id}.png"
        assert bundled.is_file(), f"{addon_id}: missing bundled handset icon"
        assert bundled.read_bytes() == image, f"{addon_id}: public and handset icons differ"


data = json.loads((ROOT / "registry/registry.json").read_text(encoding="utf-8"))
assert data["schemaVersion"] == 1
assert isinstance(data["addons"], list)
seen = set()
package_ids = set()
released = {(row["id"], row["version"]): row for row in patches.releases()}
for addon in data["addons"]:
    for key in ("id", "name", "summary", "author", "maintainer", "source",
                "support", "packageId", "version", "platform", "firmware",
                "devices", "requires", "license", "risk", "state"):
        assert addon.get(key), f"{addon.get('id', '?')}: missing {key}"
    assert re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", addon["id"])
    assert addon["id"] not in seen
    seen.add(addon["id"])
    assert addon["packageId"] not in package_ids, f"Duplicate package ID: {addon['packageId']}"
    package_ids.add(addon["packageId"])
    assert addon["state"] in ("source-only", "installable")
    validate_icon(addon)
    for key in ("source", "support", "upstream", "sourceRelease"):
        if addon.get(key):
            parsed = urlparse(addon[key])
            assert parsed.scheme == "https" and parsed.netloc
    artifact = addon.get("artifact")
    if addon["state"] == "installable":
        assert addon["packageId"] != "neo-bridge", "A private bridge cannot be published as a community add-on"
        assert artifact and artifact["version"] == addon["version"]
        row = released.get((addon["id"], addon["version"]))
        assert row, f"{addon['id']}: {addon['version']} is missing from registry/releases.json"
        assert artifact == {
            "version": addon["version"],
            "releaseUrl": patches.release_url(addon["id"], addon["version"]),
            "url": patches.mirror_url(addon["id"], addon["version"]),
            "size": row["size"],
            "sha256": row["sha256"],
        }, f"{addon['id']}: unexpected artifact"
        assert patches.public_archive(patches.fetch(row)) == (addon["packageId"], addon["version"]), \
            f"{addon['id']}: unexpected package identity"
    else:
        assert artifact is None
dependencies = {}
for addon in data["addons"]:
    linked = addon.get("packageDependencies", [])
    assert isinstance(linked, list) and all(isinstance(item, str) and item in seen for item in linked), addon["id"]
    assert len(set(linked)) == len(linked), f"Duplicate dependency: {addon['id']}"
    dependencies[addon["id"]] = linked

pending = set()
checked = set()

def validate_dependencies(addon_id):
    assert addon_id not in pending, f"Cyclic dependency: {addon_id}"
    if addon_id in checked:
        return
    pending.add(addon_id)
    for dependency in dependencies[addon_id]:
        validate_dependencies(dependency)
    pending.remove(addon_id)
    checked.add(addon_id)

for addon_id in dependencies:
    validate_dependencies(addon_id)
print(f"Validated {len(seen)} registry add-on(s)")
