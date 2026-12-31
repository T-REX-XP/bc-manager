"""Verify a BC Manager build receipt and produce a handset installation plan."""
import argparse
import base64
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'src/native/bcm-manager'
APP_PACKAGE_NAME = 'bcman.blackcurrant.cloud'
LEGACY_PACKAGE_NAME = 'cloud.futurein.bcm.manager'
PERMISSIONS = b'bcm-worker:0:0:755\nconfig/package-verify.sh:0:0:755\nconfig/release-key.pem:0:0:644\ntrusted:0:0:600\nperms:0:0:600\n'


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def posix_cksum(data):
    table = []
    for value in range(256):
        crc = value << 24
        for _ in range(8):
            crc = ((crc << 1) ^ (0x04C11DB7 if crc & 0x80000000 else 0)) & 0xffffffff
        table.append(crc)
    crc = 0
    for value in data:
        crc = ((crc << 8) ^ table[(crc >> 24) ^ value]) & 0xffffffff
    length = len(data)
    while length:
        crc = ((crc << 8) ^ table[(crc >> 24) ^ (length & 255)]) & 0xffffffff
        length >>= 8
    return str((~crc) & 0xffffffff) + ':' + str(len(data))


def safe_relative(name):
    return (isinstance(name, str) and re.fullmatch(r'[A-Za-z0-9_./+-]+', name) and
            not name.startswith('/') and not any(p in ('', '.', '..') for p in name.split('/')))


def open_archive(path):
    archive = zipfile.ZipFile(path)
    try:
        names = archive.namelist()
        require(len(names) == len(set(names)), 'Duplicate archive entries.')
        require(sum(i.file_size for i in archive.infolist()) <= 128 * 1024 * 1024, 'Expanded archive exceeds 128 MiB.')
        for item in archive.infolist():
            require(safe_relative(item.filename.rstrip('/')), 'Unsafe archive path.')
            require((item.external_attr >> 16) & 0o170000 in (0, 0o100000, 0o040000), 'Archive links are unsupported.')
        require(archive.testzip() is None, 'Corrupt archive.')
        return archive
    except Exception:
        archive.close()
        raise


def verify(receipt_path, check_source=False):
    receipt_path = Path(receipt_path).resolve()
    receipt = json.loads(receipt_path.read_text('utf-8-sig'))
    version = receipt.get('version', '')
    require(re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+', version), 'Invalid full build version.')
    require(int(version.rsplit('.', 1)[1]) <= 65535, 'BAR build number exceeds 65535.')
    expected_names = {'barFile': 'bc-manager-' + version + '.bar', 'bootstrapFile': 'bc-manager-bootstrap-' + version + '.zip'}
    paths = {}
    for field, name in expected_names.items():
        require(receipt.get(field) == name, 'Receipt artifact name/version mismatch: ' + field)
        path = receipt_path.parent / name
        require(path.is_file() and path.stat().st_size <= 128 * 1024 * 1024, 'Missing/oversized artifact: ' + name)
        require(digest(path.read_bytes()) == receipt[field.replace('File', 'Sha256')], 'Artifact checksum mismatch: ' + name)
        paths[field] = path
    if check_source:
        for name, expected in receipt['sources'].items():
            require(safe_relative(name), 'Unsafe source receipt path.')
            require(digest((SOURCE / name).read_bytes()) == expected, 'Source changed since build: ' + name)
        for path, field in ((ROOT / 'scripts/package-verify.sh', 'verifierSha256'),
                            (ROOT / 'src/native/vendor/cJSON.c', 'vendorJsonSha256'),
                            (ROOT / 'assets/isrgrootx1.pem', 'tlsCaSha256')):
            require(digest(path.read_bytes()) == receipt[field], 'Build input changed: ' + path.name)
    files = {}
    with open_archive(paths['barFile']) as bar:
        manifest_bytes = bar.read('META-INF/MANIFEST.MF')
        manifest_text = manifest_bytes.decode().replace('\r\n', '\n').replace('\n ', '')
        sections = [dict(line.split(': ', 1) for line in section.splitlines() if ': ' in line)
                    for section in manifest_text.split('\n\n')]
        header = {key: value for section in sections for key, value in section.items() if not key.startswith('Archive-Asset-')}
        package_name = header.get('Package-Name')
        allowed_names = (APP_PACKAGE_NAME,) if check_source else (APP_PACKAGE_NAME, LEGACY_PACKAGE_NAME)
        require(header.get('Application-Name') == 'BC Manager' and package_name in allowed_names, 'Unexpected application identity.')
        require(header.get('Application-Version') == version and header.get('Package-Version') == version, 'BAR version differs from receipt.')
        package_id = header.get('Package-Id', '')
        require(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,127}', package_id), 'Unsafe BAR package ID.')
        identity = package_name + '.' + package_id
        app = '/apps/' + identity
        files[app + '/META-INF/MANIFEST.MF'] = posix_cksum(manifest_bytes)
        checked = set()
        for section in sections:
            name = section.get('Archive-Asset-Name')
            if not name:
                continue
            require(name not in checked, 'Duplicate BAR asset digest.')
            data = bar.read(name)
            actual = base64.urlsafe_b64encode(hashlib.sha512(data).digest()).decode().rstrip('=')
            require(actual == section.get('Archive-Asset-SHA-512-Digest'), 'BAR asset digest mismatch: ' + name)
            checked.add(name)
        native = {name for name in bar.namelist() if name.startswith('native/') and not name.endswith('/')}
        require(native <= checked, 'BAR assets lack manifest digests.')
        require({a['name'] for a in receipt['artifacts']} == {'bcm-manager', 'bcm-worker', 'bcm-fetch'}, 'Expected three native executables.')
        for artifact in receipt['artifacts']:
            data = bar.read('native/' + artifact['name'])
            require(digest(data) == artifact['sha256'], 'Executable receipt mismatch.')
            require(data[:6] == b'\x7fELF\x01\x01' and len(data) >= 20 and struct.unpack_from('<H', data, 18)[0] == 40, 'Executable is not 32-bit little-endian ARM.')
        key = bar.read('native/config/release-key.pem')
        require(key.startswith(b'-----BEGIN PUBLIC KEY-----') and b'PRIVATE KEY' not in key, 'Only the public release key belongs in the BAR.')
        for name, field in (('release-key.pem', 'publicKeySha256'), ('package-verify.sh', 'verifierSha256'), ('tls-ca.pem', 'tlsCaSha256')):
            require(digest(bar.read('native/config/' + name)) == receipt[field], 'Configuration receipt mismatch: ' + name)
        for name in sorted(native):
            files[app + '/' + name] = posix_cksum(bar.read(name))
        require('native/self-bootstrap.zip' in native, 'BAR has no embedded worker setup.')
        with zipfile.ZipFile(io.BytesIO(bar.read('native/self-bootstrap.zip'))) as self_bootstrap:
            expected = {'MANIFEST', 'init/bcm-worker', 'init/config/release-key.pem',
                        'init/config/package-verify.sh', 'init/trusted', 'init/perms'}
            require(set(self_bootstrap.namelist()) == expected and len(self_bootstrap.namelist()) == len(expected),
                    'Unexpected embedded worker setup layout.')
            require(self_bootstrap.testzip() is None, 'Corrupt embedded worker setup.')
            require(self_bootstrap.read('MANIFEST') == b'Package-Id: bcm-manager\n', 'Embedded worker setup has wrong identity.')
            require(self_bootstrap.read('init/trusted') == b'bcm-worker\nconfig/package-verify.sh\n' and
                    self_bootstrap.read('init/perms') == PERMISSIONS, 'Embedded worker trust or permissions differ.')
            for name in ('bcm-worker', 'config/release-key.pem', 'config/package-verify.sh'):
                require(self_bootstrap.read('init/' + name) == bar.read('native/' + name),
                        'Embedded worker setup differs from the BAR: ' + name)
        with open_archive(paths['bootstrapFile']) as bootstrap:
            expected = {'MANIFEST', 'pkg.bar', 'init/bcm-worker', 'init/config/release-key.pem', 'init/config/package-verify.sh', 'init/trusted', 'init/perms'}
            require(set(bootstrap.namelist()) == expected, 'Unexpected bootstrap layout.')
            require(bootstrap.read('MANIFEST') == b'Package-Id: bcm-manager\n', 'Unexpected bootstrap package identity.')
            require(bootstrap.read('pkg.bar') == paths['barFile'].read_bytes(), 'Bootstrap contains a different BAR.')
            require(bootstrap.read('init/trusted') == b'bcm-worker\nconfig/package-verify.sh\n' and bootstrap.read('init/perms') == PERMISSIONS, 'Unexpected native trust or permission declarations.')
            for name in ('bcm-worker', 'config/release-key.pem', 'config/package-verify.sh'):
                require(bootstrap.read('init/' + name) == bar.read('native/' + name), 'Bootstrap/BAR parity failure: ' + name)
            for name in ('bcm-worker', 'config/release-key.pem', 'config/package-verify.sh', 'trusted', 'perms'):
                files['/var/addons/bcm-manager/init/' + name] = posix_cksum(bootstrap.read('init/' + name))
    checks = ['# BCM installed build verification', 'set -e',
              'bcm_version=$(sed -n \'s/^Application-Version: \\([0-9.]*\\).*$/\\1/p\' ' + app + '/META-INF/MANIFEST.MF)',
              'test "$bcm_version" = ' + version]
    for path, checksum in files.items():
        checks += ['test -f ' + path + ' -a ! -L ' + path,
                   'set -- $(cksum ' + path + '); test "$1:$2" = ' + checksum]
    checks += ['test -x ' + app + '/native/bcm-manager', 'test -x /var/addons/bcm-manager/init/bcm-worker',
               'test -x /var/addons/bcm-manager/init/config/package-verify.sh',
               'for bcm_file in bcm-worker config/package-verify.sh config/release-key.pem trusted perms; do',
               '  set -- $(ls -ldn /var/addons/bcm-manager/init/$bcm_file); test "$3:$4" = 0:0',
               '  case "$bcm_file:$1" in bcm-worker:-rwxr-xr-x|config/package-verify.sh:-rwxr-xr-x|config/release-key.pem:-rw-r--r--|trusted:-rw-------|perms:-rw-------) ;; *) exit 1;; esac',
               'done', 'echo BCM_INSTALLED_MATCH ' + version]
    return {'version': version, 'barFile': str(paths['barFile']), 'bootstrapFile': str(paths['bootstrapFile']),
            'barSha256': receipt['barSha256'], 'bootstrapSha256': receipt['bootstrapSha256'],
            'appDirectory': app, 'applicationIdentity': identity,
            'files': files, 'verifyCommand': '\n'.join(checks)}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--receipt', type=Path, default=ROOT / 'dist/bcm-manager/build-receipt.json')
    parser.add_argument('--check-source', action='store_true')
    parser.add_argument('--plan-file', type=Path)
    args = parser.parse_args()
    try:
        plan = verify(args.receipt, args.check_source)
        if args.plan_file:
            args.plan_file.write_text(json.dumps(plan, indent=2) + '\n', encoding='utf-8')
        print(json.dumps({key: plan[key] for key in ('version', 'barFile', 'bootstrapFile', 'barSha256', 'bootstrapSha256')}))
    except (ValueError, KeyError, OSError, zipfile.BadZipFile) as error:
        parser.exit(1, 'Build verification failed: ' + str(error) + '\n')
