"""Check a patch ZIP and record it in the registry. The ZIP itself stays out of git.

Upload the printed file to the printed GitHub release before pushing the registry.
"""
import argparse
import hashlib
import json
import shutil
from pathlib import Path

import patch_releases as patches


def write(path, data):
    path.write_bytes((json.dumps(data, ensure_ascii=False, indent=2) + '\n').encode())


def register(name, archive, root=patches.ROOT):
    package_id, version = patches.public_archive(archive)
    registry_path, releases_path = root / 'registry/registry.json', root / 'registry/releases.json'
    registry, releases = (json.loads(p.read_text('utf-8')) for p in (registry_path, releases_path))
    addon = next((a for a in registry['addons'] if a['id'] == name), None)
    if addon is None or addon['packageId'] != package_id:
        raise ValueError(f'Add a registry entry for {name} with packageId {package_id} first.')
    if any(r['id'] == name and r['version'] == version for r in releases['releases']):
        raise ValueError(f'{name} {version} is already published. Changed files need a new version.')
    current = addon['artifact']['version'] if addon.get('artifact') else '0.0.0.0'
    if tuple(map(int, version.split('.'))) <= tuple(map(int, current.split('.'))):
        raise ValueError(f'{version} must be newer than {current}.')
    body = archive.read_bytes()
    row = dict(id=name, version=version, size=len(body), sha256=hashlib.sha256(body).hexdigest())
    releases['releases'] = sorted(releases['releases'] + [row],
                                  key=lambda r: (r['id'], tuple(map(int, r['version'].split('.')))))
    addon.update(version=version, state='installable', artifact=dict(
        version=version, releaseUrl=patches.release_url(name, version), url=patches.mirror_url(name, version),
        size=row['size'], sha256=row['sha256']))
    write(registry_path, registry)
    write(releases_path, releases)
    return row


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('id', help='registry id, such as weather')
    parser.add_argument('zip', type=Path)
    args = parser.parse_args()
    row = register(args.id, args.zip)
    patches.CACHE.mkdir(parents=True, exist_ok=True)
    asset = patches.CACHE / f"{row['id']}-{row['version']}.zip"
    shutil.copyfile(args.zip, asset)
    print(f"Upload {asset}\nto a new release tagged {row['id']}-v{row['version']}:\n"
          f"https://github.com/T-REX-XP/bc-manager/releases/new?tag={row['id']}-v{row['version']}")
