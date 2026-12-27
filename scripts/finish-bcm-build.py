"""Finish the Linux BB10 build with a matched bootstrap and verified receipt."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'src/native/bcm-manager'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(stage, output, number, go_image):
    descriptor = (stage / 'bar-descriptor.xml').read_text('utf-8')
    version = re.search(r'<versionNumber>([0-9.]+)</versionNumber>', descriptor).group(1) + '.' + str(number)
    bar = output / f'bc-manager-{version}.bar'
    bootstrap = output / f'bc-manager-bootstrap-{version}.zip'
    receipt_path = output / f'build-receipt-{version}.json'
    for path in (bar, bootstrap, receipt_path):
        if path.exists():
            raise ValueError(f'Build already exists: {path}')
    shutil.copyfile(stage / 'bcm-manager.bar', bar)
    payloads = {
        'MANIFEST': b'Package-Id: bcm-manager\n',
        'pkg.bar': bar.read_bytes(),
        'init/bcm-worker': (stage / 'bcm-worker').read_bytes(),
        'init/config/package-verify.sh': (stage / 'config/package-verify.sh').read_bytes(),
        'init/config/release-key.pem': (stage / 'config/release-key.pem').read_bytes(),
        'init/trusted': b'bcm-worker\nconfig/package-verify.sh\n',
        'init/perms': b'bcm-worker:0:0:755\nconfig/package-verify.sh:0:0:755\nconfig/release-key.pem:0:0:644\ntrusted:0:0:600\nperms:0:0:600\n',
    }
    with zipfile.ZipFile(bootstrap, 'x', compression=zipfile.ZIP_DEFLATED) as archive:
        for name, content in payloads.items():
            info = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
            info.external_attr = 0o100600 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, content)
    artifacts = []
    for name in ('bcm-manager', 'bcm-worker', 'bcm-fetch'):
        lines = (stage / (name + '.dependencies')).read_text().splitlines()
        artifacts.append({'name': name, 'sha256': sha(stage / name),
                          'dependencies': [line.strip() for line in lines if '(NEEDED)' in line]})
    sources = {path.relative_to(SOURCE).as_posix(): sha(path) for path in SOURCE.rglob('*') if path.is_file()}
    receipt = {'version': version, 'barFile': bar.name, 'bootstrapFile': bootstrap.name,
               'barSha256': sha(bar), 'bootstrapSha256': sha(bootstrap),
               'artifacts': artifacts, 'sources': sources, 'goToolchain': go_image,
               'tlsCaSha256': sha(stage / 'config/tls-ca.pem'),
               'compilerSha256': 'container:yamsergey/bb10-ndk@sha256:ab2f7a53011ec7792c8a7bb6ec63dcfd3d124d7fe55463cc25069b2f7e37a273',
               'publicKeySha256': sha(stage / 'config/release-key.pem'),
               'vendorJsonSha256': sha(ROOT / 'src/native/vendor/cJSON.c'),
               'verifierSha256': sha(ROOT / 'scripts/package-verify.sh'),
               'signing': 'Unsigned BAR for rooted-device installation; catalog signature is separate.'}
    receipt_path.write_text(json.dumps(receipt, indent=2) + '\n')
    (output / 'build-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print(version)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--stage', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--build', type=int, required=True)
    parser.add_argument('--go-image', required=True)
    args = parser.parse_args()
    build(args.stage, args.output, args.build, args.go_image)
