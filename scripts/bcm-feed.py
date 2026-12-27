"""Sign an HTTPS BCM Manager catalog from public ZIPs in a verified release folder."""
import argparse
import base64
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import tempfile
import time
from urllib.parse import urlsplit
import zipfile

NAME = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]{0,127}\Z')
PACKAGE_VERSION = re.compile(r'v?[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}(?:\.[0-9]{1,9})?\Z')
BUILD_VERSION = re.compile(r'v?[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}\Z')
OEM_SOURCE = re.compile(
    r'/(?:base/(?:bin|usr/(?:bin|lib|sbin|hmi))|usr/lib|apps/sys\.[A-Za-z0-9_.+-]+/native)'
    r'(?:/[A-Za-z0-9_.+-]+)+')
MAX_ARCHIVE = 128 * 1024 * 1024
MAX_EXPANDED = MAX_ARCHIVE
TITLES = {'bbid': 'BlackBerry ID', 'appworld': 'BlackBerry World', 'bbm': 'BBM',
          'weather': 'Weather', 'geolocation': 'Location services', 'maps': 'Maps',
          'neo-bridge': 'Neo-bridge', 'uds_register': 'Hub Registration Utility',
          'vpn-profile-sync': 'VPN Profile Sync'}
WITHDRAWN_PACKAGES = {'volte'}


def version_numbers(value):
    if not isinstance(value, str) or not PACKAGE_VERSION.fullmatch(value):
        raise ValueError('Invalid package version.')
    parts = tuple(map(int, value.removeprefix('v').split('.')))
    return parts if len(parts) == 4 else parts + (0,)


def validate_author(value):
    if (not isinstance(value, str) or not value or value != value.strip() or
            len(value.encode('utf-8')) > 192 or
            any(ord(c) < 32 or 127 <= ord(c) <= 159 or c in '\u2028\u2029' for c in value)):
        raise ValueError('Package author must be nonempty single-line text, at most 192 UTF-8 bytes, without surrounding whitespace or control characters.')
    return value


def https_url(value):
    parsed = urlsplit(value)
    if (parsed.scheme != 'https' or not parsed.hostname or parsed.username or
            parsed.password or parsed.fragment or any(c.isspace() for c in value)):
        raise ValueError('Use an absolute HTTPS URL without credentials or fragment.')
    return value


def public_archive(path):
    """Reject malformed/executable-path ZIPs and accidental private release inputs."""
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
            if expanded > MAX_EXPANDED or info.flag_bits & 1:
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
        manifest = 'MANIFEST' if 'MANIFEST' in seen else 'MANIFEST.MF'
        body = archive.read(manifest).decode('utf-8')
        ids = re.findall(r'^Package-Id:\s*([^\r\n]+)', body, re.M)
        if len(ids) != 1 or not NAME.fullmatch(ids[0]):
            raise ValueError('Missing, duplicate or unsafe Package-Id.')
        if archive.testzip() is not None:
            raise ValueError('Corrupt package ZIP.')
        return ids[0]


def validate_proof(proof, package_id):
    # Match the existing native verifier's supported typed rows. Never accept
    # shell metacharacters or private key content checks from a release receipt.
    rows = proof.split(' ')
    if not proof or len(proof) > 65536 or not re.fullmatch(r'[A-Za-z0-9_./:+ -]+', proof):
        raise ValueError('Invalid release verification proof.')
    for row in rows:
        fields = row.split(':')
        kind = fields[0]
        counts = {'a': 2, 'f': 4, 'n': 4, 'l': 3, 'p': 5, 'q': 5}
        if kind not in counts or len(fields) != counts[kind]:
            raise ValueError('Invalid verification row.')
        for field in fields[1:]:
            if '..' in field.split('/') or '.' in field.split('/') or '//' in field:
                raise ValueError('Unsafe verification path.')
        path = fields[1]
        if not path.startswith('/') or path.startswith('/pps/'):
            raise ValueError('Unsupported verification destination.')
        public_certificate = kind == 'f' and re.fullmatch(r'/var/certmgr/common/user_trusted/[A-Za-z0-9._-]+', path)
        if kind in ('f', 'n', 'p', 'q') and not path.startswith('/var/addons/' + package_id + '/') and not public_certificate:
            raise ValueError('Verification content escapes its addon.')
        if kind == 'f' and path.lower().endswith(('.key', '.p12', '.pfx')):
            raise ValueError('Do not hash private keys in a public catalog.')
        if kind in ('f', 'n') and not all(f.isdecimal() for f in fields[2:]):
            raise ValueError('Invalid verification checksum.')
        if kind == 'l' and not fields[2].startswith('/var/addons/' + package_id + '/'):
            raise ValueError('Verification alias escapes its addon.')
        if kind in ('p', 'q'):
            owner, mode = fields[2], fields[4] if kind == 'p' else fields[3]
            if not owner.isdecimal() or not re.fullmatch('[rwxstST-]{9}', mode):
                raise ValueError('Invalid verification permissions.')
            if kind == 'p' and not fields[3].isdecimal():
                raise ValueError('Invalid verification group.')
            if kind == 'q' and not re.fullmatch(r'/apps/[A-Za-z0-9._+-]+', fields[4]):
                raise ValueError('Invalid application group reference.')
    return proof


def validate_icon(icon):
    if len(icon) < 33 or len(icon) > 32768 or not icon.startswith(b'\x89PNG\r\n\x1a\n') or icon[12:16] != b'IHDR' or b'PRIVATE KEY' in icon:
        raise ValueError('Package icons require a public PNG of at most 32 KiB.')
    width, height = int.from_bytes(icon[16:20], 'big'), int.from_bytes(icon[20:24], 'big')
    if not 1 <= width <= 256 or not 1 <= height <= 256:
        raise ValueError('Package icons must be at most 256 by 256 pixels.')


def dependency_specs(values):
    """Publisher input: NAME or NAME@MIN_VERSION; catalog names stay stable."""
    if not isinstance(values, list) or len(values) > 32:
        raise ValueError('Invalid package dependencies.')
    names, minimums = [], {}
    for value in values:
        if not isinstance(value, str):
            raise ValueError('Invalid package dependencies.')
        name, separator, minimum = value.partition('@')
        if not NAME.fullmatch(name) or name in names:
            raise ValueError('Invalid package dependencies.')
        if separator:
            version_numbers(minimum)
            minimums[name] = minimum
        names.append(name)
    return names, minimums


def validate_dependencies(packages):
    if not 1 <= len(packages) <= 32:
        raise ValueError('Catalog requires between 1 and 32 packages.')
    order = [p['name'] for p in packages]
    if len(order) != len(set(order)) or len({p['id'] for p in packages}) != len(packages):
        raise ValueError('Duplicate package name or native package identity.')
    for package in packages:
        for field in ('requires', 'required_addons'):
            values = package.get(field, [])
            if (not isinstance(values, list) or len(values) > 32 or
                    any(not isinstance(v, str) or not NAME.fullmatch(v) for v in values) or
                    len(values) != len(set(values))):
                raise ValueError('Invalid package dependencies.')
        if any(d not in order or order.index(d) >= order.index(package['name']) for d in package.get('requires', [])):
            raise ValueError('A dependency must precede its dependent in the catalog.')
        if 'requires_versions' in package:
            minimums = package['requires_versions']
            if not isinstance(minimums, dict) or set(minimums) != set(package.get('requires', [])):
                raise ValueError('Dependency versions must match the required packages.')
            versions = {p['name']: p['version'] for p in packages}
            for name, minimum in minimums.items():
                if version_numbers(versions[name]) < version_numbers(minimum):
                    raise ValueError('Dependency ' + name + ' does not meet minimum version ' + minimum + '.')


def unique_json_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('Duplicate JSON object key.')
        result[key] = value
    return result


def load_required_sources(path):
    if path is None:
        return None
    requirements = json.loads(path.read_text('utf-8'), object_pairs_hook=unique_json_object)
    if not isinstance(requirements, dict):
        raise ValueError('Required sources must be a JSON object keyed by package name.')
    return requirements


def validate_required_sources(requirements, archive, name):
    if not isinstance(requirements, dict) or not 1 <= len(requirements) <= 32:
        raise ValueError('Required sources must contain between 1 and 32 paths for ' + name + '.')
    for path, digest in requirements.items():
        if (not isinstance(path, str) or len(path) > 512 or not OEM_SOURCE.fullmatch(path) or
                any(part in ('.', '..') for part in path.split('/')) or
                path.lower().endswith(('.key', '.p12', '.pfx'))):
            raise ValueError('Invalid required OEM source path for ' + name + '.')
        if not isinstance(digest, str) or not re.fullmatch('[0-9a-f]{64}', digest):
            raise ValueError('Required OEM source SHA-256 must be lowercase hexadecimal for ' + name + '.')

    sources = set()
    with zipfile.ZipFile(archive) as package:
        for recipe in ('data/patch', 'init/patch'):
            if recipe not in package.namelist():
                continue
            with package.open(recipe) as stream:
                for line in stream:
                    path = line.strip().removeprefix(b'!')
                    if path.startswith(b'/'):
                        sources.add(path)
    if sources != {path.encode('ascii') for path in requirements}:
        raise ValueError('Required sources must exactly match the native patch recipe paths for ' + name + '.')
    return dict(sorted(requirements.items()))


def retained_archive(package, directory, base_url):
    name, package_id = package.get('name'), package.get('id')
    if not all(isinstance(v, str) and NAME.fullmatch(v) for v in (name, package_id)):
        raise ValueError('Invalid retained package identity.')
    digest, size = package.get('sha256'), package.get('size')
    if not isinstance(digest, str) or not re.fullmatch('[0-9a-f]{64}', digest) or type(size) is not int or not 0 < size <= MAX_ARCHIVE:
        raise ValueError('Invalid retained package checksum/size.')
    version_numbers(package.get('version'))
    validate_author(package.get('author'))
    validate_proof(package.get('verify', ''), package_id)
    validate_icon(base64.b64decode(package.get('icon_png', ''), validate=True))
    filename = name + '-' + digest[:16] + '.zip'
    base_url = base_url.rstrip('/')
    allowed = {base_url + '/' + filename}
    if base_url == 'https://bcm.blackcurrant.cloud/packages':
        allowed.add('https://bcm.futurein.cloud/packages/' + filename)
    if package.get('url') not in allowed:
        raise ValueError('Retained package URL differs from the publication base.')
    archive = directory / filename
    if not archive.is_file() or archive.is_symlink():
        raise ValueError('Missing regular retained archive: ' + filename)
    if archive.stat().st_size != size or hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise ValueError('Retained archive checksum mismatch: ' + name)
    if public_archive(archive) != package_id:
        raise ValueError('Retained archive native identity mismatch: ' + name)
    if 'required_sources' in package:
        validate_required_sources(package['required_sources'], archive, name)
    return archive, filename


def load_release(release, names):
    receipt_path = release / 'release.json'
    checksums = {}
    for row in (release / 'SHA256SUMS').read_text('ascii').splitlines():
        if not re.fullmatch(r'[0-9a-f]{64}  [A-Za-z0-9_./+-]+', row):
            raise ValueError('Invalid SHA256SUMS row.')
        digest, name = row.split('  ')
        if name in checksums:
            raise ValueError('Duplicate checksum.')
        checksums[name] = digest
    if checksums.get('release.json') != hashlib.sha256(receipt_path.read_bytes()).hexdigest():
        raise ValueError('Release receipt checksum mismatch.')
    receipt = json.loads(receipt_path.read_text('utf-8'))
    order = receipt.get('install_order', '').split()
    if receipt.get('install_schema') != 1 or len(set(order)) != len(order) or not set(names) <= set(order):
        raise ValueError('A matched release with install_schema 1 is required.')
    return receipt, checksums, order


def publish(release, names, base_url, version, sequence, notes, signing_key, output, expires_days=180,
            package_versions=None, previous_catalog=None, package_icons=None, author=None, package_authors=None,
            package_dependencies=None, retain_previous=False, required_sources=None, legacy_dependencies=False):
    https_url(base_url)
    if len(set(names)) != len(names) or not all(NAME.fullmatch(n) for n in names):
        raise ValueError('Select unique package names.')
    if {name.lower() for name in names} & WITHDRAWN_PACKAGES:
        raise ValueError('A withdrawn package cannot be published.')
    if names and release is None:
        raise ValueError('Selected packages require a verified release.')
    if not names and (release is not None or not retain_previous):
        raise ValueError('Select packages or retain a previous signed catalog without a new release.')
    if not NAME.fullmatch(version) or not 0 < sequence < 2**31 or not 1 <= expires_days <= 365:
        raise ValueError('Invalid version, sequence or expiry.')
    receipt, checksums, order = load_release(release, names) if names else ({}, {}, [])
    if output.exists():
        raise ValueError('Output must be a new directory; keep old releases immutable.')
    packages, ids, inputs = [], set(), []
    package_versions = package_versions or {}
    package_icons = package_icons or {}
    package_authors = package_authors or {}
    package_dependencies = {} if package_dependencies is None else package_dependencies
    required_sources = {} if required_sources is None else required_sources
    if not isinstance(required_sources, dict) or not set(required_sources) <= set(names):
        raise ValueError('Invalid required source package selection.')
    if not isinstance(package_dependencies, dict) or not set(package_dependencies) <= set(names):
        raise ValueError('Invalid package dependency selection.')
    for name, values in package_dependencies.items():
        dependency_names, _ = dependency_specs(values)
        if name in dependency_names:
            raise ValueError('Invalid package dependencies.')
    if retain_previous and not previous_catalog:
        raise ValueError('Retaining packages requires a previous signed catalog.')
    if not set(package_authors) <= set(names):
        raise ValueError('Invalid package author selection.')
    if author is not None:
        validate_author(author)
    for value in package_authors.values():
        validate_author(value)
    if not set(package_icons) <= set(names):
        raise ValueError('Invalid package icon selection.')
    if not set(package_versions) <= set(names) or not all(PACKAGE_VERSION.fullmatch(v) for v in package_versions.values()):
        raise ValueError('Invalid package version selection.')
    previous, previous_packages = {}, []
    if previous_catalog:
        outer = json.loads(previous_catalog.read_text('utf-8'), object_pairs_hook=unique_json_object)
        payload = base64.b64decode(outer['payload'], validate=True)
        signature = base64.b64decode(outer['signature'], validate=True)
        with tempfile.TemporaryDirectory(prefix='bcm-verify-') as scratch:
            public, message, sig = [Path(scratch) / p for p in ('public.pem', 'payload', 'signature')]
            message.write_bytes(payload); sig.write_bytes(signature)
            subprocess.run(['openssl', 'pkey', '-in', str(signing_key), '-pubout', '-out', str(public)], check=True, capture_output=True)
            subprocess.run(['openssl', 'dgst', '-sha256', '-verify', str(public), '-signature', str(sig), str(message)], check=True, capture_output=True)
        previous_document = json.loads(payload, object_pairs_hook=unique_json_object)
        previous_packages = previous_document['packages']
        previous = {p['name']: p for p in previous_packages}
        if len(previous) != len(previous_packages):
            raise ValueError('Duplicate package name in previous catalog.')
        if retain_previous and sequence <= previous_document['sequence']:
            raise ValueError('Retaining packages requires a higher release sequence.')
        previous_packages = [p for p in previous_packages
                             if not ({p['name'].lower(), p['id'].lower()} & WITHDRAWN_PACKAGES)]
        previous = {p['name']: p for p in previous_packages}
    available_names = set(names) | (set(previous) if retain_previous else set())
    for name in order:
        if name not in names:
            continue
        archive = release / 'dist' / (name + '.zip')
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        if checksums.get('dist/' + archive.name) != digest:
            raise ValueError('Release checksum mismatch: ' + name)
        package_id = public_archive(archive)
        if package_id.lower() in WITHDRAWN_PACKAGES:
            raise ValueError('A withdrawn package cannot be published.')
        if package_id in ids:
            raise ValueError('Duplicate native package identity.')
        ids.add(package_id)
        proof = validate_proof(receipt.get('package_verify', {}).get(name, ''), package_id)
        filename = name + '-' + digest[:16] + '.zip'
        old = previous.get(name, {})
        package_author = package_authors.get(name, author if author is not None else old.get('author', ''))
        if not package_author:
            raise ValueError('Supply --author or --package-author NAME=AUTHOR for ' + name)
        validate_author(package_author)
        package_version = package_versions.get(name, old.get('version', version) if old.get('sha256') == digest else version)
        next_numbers = version_numbers(package_version)
        retained = old.get('version') == package_version and old.get('sha256') == digest
        if old:
            previous_numbers = version_numbers(old['version'])
            if next_numbers < previous_numbers or (next_numbers == previous_numbers and (package_version != old['version'] or old['sha256'] != digest)):
                raise ValueError('Changed packages require a higher version; published package versions are immutable.')
        if not BUILD_VERSION.fullmatch(package_version) and not retained:
            raise ValueError('New package versions require MAJOR.MINOR.PATCH.BUILD, for example 2026.10.31.1.')
        requires, minimums = dependency_specs(package_dependencies.get(name,
            old.get('requires', ['bbid'] if name != 'bbid' and 'bbid' in available_names else [])))
        if name not in package_dependencies:
            minimums.update(old.get('requires_versions', {}))
        required_addons = ['neo-bridge'] if (receipt.get('kind') == 'private prepared bridge release' and
            name not in ('bbid', 'neo-bridge') and package_dependencies.get(name) != []) else []
        icon_path = Path(package_icons.get(name, Path(__file__).resolve().parents[1] / 'src/native/bcm-manager/assets/packages' / (name + '.png')))
        if not icon_path.is_file():
            raise ValueError('Supply --package-icon NAME=PNG for ' + name)
        icon = icon_path.read_bytes()
        validate_icon(icon)
        package = dict(name=name, id=package_id, size=archive.stat().st_size,
                       title=TITLES.get(name, name), author=package_author, version=package_version,
                       icon_png=base64.b64encode(icon).decode('ascii'),
                       requires=requires, requires_versions=minimums, required_addons=required_addons,
                       sha256=digest, url=base_url.rstrip('/') + '/' + filename, verify=proof)
        if name in required_sources or 'required_sources' in old:
            package['required_sources'] = validate_required_sources(
                required_sources.get(name, old.get('required_sources')), archive, name)
        packages.append(package)
        inputs.append((archive, filename))
    if retain_previous:
        selected = {p['name']: p for p in packages}
        merged = []
        for old in previous_packages:
            if old['name'] in selected:
                merged.append(selected[old['name']])
            else:
                archive, filename = retained_archive(old, previous_catalog.parent, base_url)
                inputs.append((archive, filename))
                merged.append(dict(old, url=base_url.rstrip('/') + '/' + filename))
        packages = merged + [p for p in packages if p['name'] not in previous]
    versions = {p['name']: p['version'] for p in packages}
    for package in packages:
        if legacy_dependencies:
            if package.get('requires_versions'):
                raise ValueError('Legacy dependency fields cannot represent a minimum package version.')
            package.pop('requires_versions', None)
        elif package['name'] in names:
            for dependency in package['requires']:
                if dependency in versions:
                    package['requires_versions'].setdefault(dependency, versions[dependency])
    validate_dependencies(packages)
    now = int(time.time())
    schema = 2 if any('required_sources' in package for package in packages) else 1
    payload = json.dumps(dict(schema=schema, version=version, sequence=sequence, issued=now,
                              expires=now + expires_days * 86400, notes=notes,
                              packages=packages), separators=(',', ':'), ensure_ascii=True).encode('ascii')
    if len(payload) > 512 * 1024:
        raise ValueError('Catalog payload exceeds 512 KiB.')
    with tempfile.TemporaryDirectory(prefix='bcm-sign-') as scratch:
        message, signature = Path(scratch) / 'payload', Path(scratch) / 'signature'
        message.write_bytes(payload)
        subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(signing_key),
                        '-out', str(signature), str(message)], check=True, capture_output=True)
        envelope = json.dumps(dict(schema=1, payload=base64.b64encode(payload).decode('ascii'),
                                   signature=base64.b64encode(signature.read_bytes()).decode('ascii')),
                              separators=(',', ':')) + '\n'
    output.mkdir(parents=True)
    try:
        for source, filename in inputs:
            shutil.copyfile(source, output / filename)
        (output / 'catalog.json').write_text(envelope, encoding='ascii')
    except Exception:
        shutil.rmtree(output)  # This invocation created this new output only.
        raise
    return output / 'catalog.json'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', type=Path)
    parser.add_argument('--packages', nargs='+', default=[])
    parser.add_argument('--base-url', required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--sequence', type=int, required=True)
    parser.add_argument('--notes', type=Path, required=True)
    parser.add_argument('--signing-key', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expires-days', type=int, default=180)
    parser.add_argument('--package-version', action='append', default=[], metavar='NAME=VERSION')
    parser.add_argument('--package-icon', action='append', default=[], metavar='NAME=PNG')
    parser.add_argument('--author', help='Default package creator credit; per-package values take precedence.')
    parser.add_argument('--package-author', action='append', default=[], metavar='NAME=AUTHOR')
    parser.add_argument('--previous-catalog', type=Path)
    parser.add_argument('--package-dependencies', action='append', default=[], metavar='NAME=DEP[@MIN_VERSION],DEP',
                        help='Required packages and minimum versions. Bare names use their catalog version; NAME= makes it standalone, including no inferred bridge prerequisite.')
    parser.add_argument('--retain-previous', action='store_true',
                        help='Retain eligible signed entries and verified archives beside --previous-catalog.')
    parser.add_argument('--legacy-dependencies', action='store_true',
                        help='Use dependency names only for a backend that does not accept requires_versions.')
    parser.add_argument('--required-sources', type=Path, metavar='FILE',
                        help='JSON mapping from selected package names to OEM recipe source paths and SHA-256 hashes.')
    args = parser.parse_args()
    try:
        print(publish(args.release, args.packages, args.base_url, args.version, args.sequence,
                      args.notes.read_text('utf-8'), args.signing_key, args.output, args.expires_days,
                      dict(item.split('=', 1) for item in args.package_version), args.previous_catalog,
                      dict(item.split('=', 1) for item in args.package_icon), args.author,
                      dict(item.split('=', 1) for item in args.package_author),
                      {name: values.split(',') if values else [] for name, values in
                       (item.split('=', 1) for item in args.package_dependencies)}, args.retain_previous,
                      load_required_sources(args.required_sources), args.legacy_dependencies))
    except (ValueError, OSError, KeyError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        # A failed OpenSSL command must not echo key contents or passphrases.
        parser.exit(1, 'Catalog creation failed: ' + str(error) + '\n')
