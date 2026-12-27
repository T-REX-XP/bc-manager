"""Import reviewed public Patcher4 release ZIPs as BC Manager binary packages."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PUBLIC = {
    'appworld': ('577a2c99195bab4886b374ca4a234214f2cdce2ee8b538912eada165bb2d702b', 'appworld'),
    'bbid': ('ae15911df0ddb4d3d41a17072527f18d834ea7f89cbda50442401cf77ea42750', 'bbid-fix'),
    'geolocation': ('bb2ede66d62a35e499139443a82fe5060c698d62cf355a718409df0cca781a6e', 'geolocation'),
    'maps': ('3e6d142be54dba707b08640641c1bcc4431bf92eb6e84ec3c468be7dc4fad8b5', 'maps'),
    'uds-register': ('1caff2b1be60102bdf6d88110f6d1e8c0df64bd255624ec26c35e56f2296367f', 'uds_register'),
    'vpn-profile-sync': ('8c71ca02d6ab6ebab56d8b6e3ab91be396d31ac62419ca31527fe50b822c95e0', 'vpn-profile-sync'),
    'weather': ('31662e55d7499056b5801518422c81e669fcf5389e3cc75d0e4650173fc07b1e', 'gYABgKOf0EhVEWtCxrbBQ00sPSg'),
}
VERSION = '2026.12.25.0'


def import_one(source, name, expected, package_id):
    if hashlib.sha256(source.read_bytes()).hexdigest() != expected:
        raise ValueError(f'{source}: source release digest differs from reviewed release')
    output = ROOT / 'addons' / name / (VERSION + '.zip')
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        raise ValueError(f'{output} already exists; published artifacts are immutable')
    with zipfile.ZipFile(source) as incoming:
        names = incoming.namelist()
        if len(set(names)) != len(names) or 'MANIFEST' not in names:
            raise ValueError(f'{source}: invalid archive layout')
        manifest = incoming.read('MANIFEST').decode('utf-8')
        if not re.search(r'^Package-Id: ' + re.escape(package_id) + r'\r?$', manifest, re.M):
            raise ValueError(f'{source}: unexpected package identity')
        if 'Package-Version:' in manifest:
            raise ValueError(f'{source}: already versioned; review separately')
        with zipfile.ZipFile(output, 'w') as outgoing:
            for info in incoming.infolist():
                if info.filename == 'RELEASE':
                    continue  # The native worker accepts release data under data/ only.
                if info.filename == 'MANIFEST':
                    body = manifest.rstrip('\r\n') + '\nPackage-Version: ' + VERSION + '\n'
                    outgoing.writestr(info, body.encode('utf-8'))
                else:
                    outgoing.writestr(info, incoming.read(info))
    return {'sha256': hashlib.sha256(output.read_bytes()).hexdigest(), 'size': output.stat().st_size}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('release_dist', type=Path, help='Patcher4 release dist directory')
    args = parser.parse_args()
    result = {}
    for name, (digest, package_id) in PUBLIC.items():
        source_name = 'uds_register' if name == 'uds-register' else name
        result[name] = import_one(args.release_dist / (source_name + '.zip'), name, digest, package_id)
    print(json.dumps(result, indent=2))
