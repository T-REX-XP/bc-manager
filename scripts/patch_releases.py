"""Patch ZIPs published as GitHub release assets, pinned by registry/releases.json."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / 'dist/patches'
MAX_ARCHIVE = 128 * 1024 * 1024
ID = re.compile(r'[a-z0-9]+(?:-[a-z0-9]+)*')
VERSION = re.compile(r'[0-9]{1,9}(?:\.[0-9]{1,9}){3}')
PACKAGE_ID = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]{0,127}')


def release_url(name, version):
    return (f'https://github.com/T-REX-XP/bc-manager/releases/download/'
            f'{name}-v{version}/{name}-{version}.zip')


def mirror_url(name, version):
    """Address used by BC Manager 1.1.0.143 and older and by the desktop installer."""
    return f'https://t-rex-xp.github.io/bc-manager/addons/{name}-{version}.zip'


def releases():
    data = json.loads((ROOT / 'registry/releases.json').read_text('utf-8'))
    rows = data['releases']
    if data['schemaVersion'] != 1 or len({(r['id'], r['version']) for r in rows}) != len(rows):
        raise ValueError('Invalid or duplicate patch release.')
    for row in rows:
        if (set(row) != {'id', 'version', 'size', 'sha256'} or not ID.fullmatch(row['id']) or
                not VERSION.fullmatch(row['version']) or not re.fullmatch('[0-9a-f]{64}', row['sha256']) or
                not isinstance(row['size'], int) or not 0 < row['size'] <= MAX_ARCHIVE):
            raise ValueError('Invalid patch release: ' + repr(row))
    return rows


def matches(body, row):
    return len(body) == row['size'] and hashlib.sha256(body).hexdigest() == row['sha256']


def fetch(row):
    """Return a verified local copy, downloading the release asset when needed."""
    path = CACHE / f"{row['id']}-{row['version']}.zip"
    if path.is_file() and matches(path.read_bytes(), row):
        return path
    with urllib.request.urlopen(release_url(row['id'], row['version']), timeout=60) as response:
        body = response.read(row['size'] + 1)
    if not matches(body, row):
        raise ValueError(path.name + ': the release asset differs from registry/releases.json')
    CACHE.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=CACHE, delete=False) as stream:
        stream.write(body)
    Path(stream.name).replace(path)
    return path


def public_archive(path):
    """Check a public patch ZIP and return its Package-Id and Package-Version."""
    if path.stat().st_size > MAX_ARCHIVE:
        raise ValueError('Package exceeds 128 MiB.')
    with zipfile.ZipFile(path) as archive:
        seen, expanded = set(), 0
        for info in archive.infolist():
            name = info.filename.rstrip('/')
            parts = PurePosixPath(name).parts
            if (not name or not re.fullmatch(r'[A-Za-z0-9_./+@-]+', name) or
                    name.startswith('/') or any(p in ('.', '..') for p in name.split('/')) or
                    name in seen or (info.external_attr >> 16) & 0o170000 not in (0, 0o100000, 0o040000)):
                raise ValueError('Unsafe or duplicate package entry: ' + name)
            if name not in ('MANIFEST', 'MANIFEST.MF', 'pkg.bar', 'data', 'init',
                            'THIRD_PARTY_LICENSES', 'LICENSE', 'GO-LICENSE') and parts[0] not in ('data', 'init'):
                raise ValueError('Unsupported package entry: ' + name)
            seen.add(name)
            if len(seen) > 10000:
                raise ValueError('Too many package entries.')
            expanded += info.file_size
            if expanded > MAX_ARCHIVE or info.flag_bits & 1:
                raise ValueError('Expanded/encrypted package is unsupported.')
            # Inspect payload bytes, including extensionless private identities.
            if not info.is_dir():
                with archive.open(info) as stream:
                    previous = b''
                    while chunk := stream.read(1024 * 1024):
                        scan = previous + chunk
                        if re.search(rb'-----BEGIN (?:[A-Z0-9 ]*PRIVATE KEY|OPENSSH PRIVATE KEY)-----', scan):
                            raise ValueError('Private key in public package: ' + name)
                        previous = scan[-100:]
                if name.lower().endswith(('.key', '.p12', '.pfx')) or 'authorized_keys' in name.lower():
                    raise ValueError('Private credential path in public package: ' + name)
        if archive.testzip() is not None:
            raise ValueError('Corrupt package ZIP.')
        manifest = archive.read('MANIFEST' if 'MANIFEST' in seen else 'MANIFEST.MF').decode('utf-8')
    values = [re.findall(r'^' + key + r':\s*([^\r\n]+)', manifest, re.M) for key in ('Package-Id', 'Package-Version')]
    if [len(v) for v in values] != [1, 1]:
        raise ValueError('MANIFEST needs one Package-Id and one Package-Version.')
    package_id, version = (v[0].strip() for v in values)
    if not PACKAGE_ID.fullmatch(package_id) or not VERSION.fullmatch(version):
        raise ValueError('Unsafe Package-Id or Package-Version.')
    return package_id, version
