"""Package a prepared Neo-bridge installation or identity-preserving update."""

import argparse
import base64
import hashlib
import io
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET
import zipfile

from cryptography.hazmat.primitives.ciphers.aead import AESGCM


ROOT = Path(__file__).resolve().parents[1]
MAGIC = b'NEOBRIDGE-AES256-GCM-1\0'
ASSET = 'native/assets/bridge/'
IDENTITY_KEYS = {'data/server.key', 'data/appworld-server.key'}
CARRIER = ROOT / 'src/native/bcm-manager/bar-launcher'


def private_archive(source, update):
    with zipfile.ZipFile(source) as archive:
        names = archive.namelist()
        if len(set(names)) != len(names) or archive.testzip() is not None:
            raise ValueError('Invalid prepared bridge ZIP.')
        if b'Package-Id: neo-bridge' not in archive.read('MANIFEST').splitlines():
            raise ValueError('Use a prepared neo-bridge ZIP.')
        keys = {name for name in names if name.lower().endswith(('.key', '.p12', '.pfx'))}
        if 'data/server.key' not in keys or not keys <= IDENTITY_KEYS:
            raise ValueError('Unsupported bridge identity layout.')
        if not update:
            return source.read_bytes()
        result = io.BytesIO()
        with zipfile.ZipFile(result, 'w') as filtered:
            for entry in archive.infolist():
                if entry.filename not in keys:
                    filtered.writestr(entry, archive.read(entry))
        return result.getvalue()


def prepare(args):
    if not re.fullmatch(r'[0-9]{1,9}(?:\.[0-9]{1,9}){3}', args.version):
        raise ValueError('Use a four-part release version.')
    if not 0 < args.sequence < 2**31 or not 1 <= args.build_number <= 65535:
        raise ValueError('Invalid sequence or BAR build number.')
    update = args.mode == 'update'
    source = args.archive.resolve()
    proof = subprocess.check_output([str(args.proof_tool.resolve()), 'package-proof', '--archive', str(source),
                                     '--checksums', str(ROOT / 'scripts/patch-checksums.json')], text=True).strip()
    plaintext = private_archive(source, update)
    key, nonce = secrets.token_bytes(32), secrets.token_bytes(12)
    encrypted = MAGIC + nonce + AESGCM(key).encrypt(nonce, plaintext, MAGIC)
    now = int(time.time())
    package = dict(name='neo-bridge', id='neo-bridge', version=args.version, title='Private Neo-bridge',
                   required_addons=['neo-bridge'] if update else [], size=len(encrypted),
                   sha256=hashlib.sha256(encrypted).hexdigest(),
                   url='https://bcm.blackcurrant.cloud/packages/private-neo-bridge.enc', verify=proof)
    payload = json.dumps(dict(schema=1, version=args.version, sequence=args.sequence,
                              issued=now, expires=now + 180 * 86400,
                              notes='Private Neo-bridge provisioning.', packages=[package]),
                         separators=(',', ':')).encode('ascii')
    signature = subprocess.check_output(['openssl', 'dgst', '-sha256', '-sign', str(args.signing_key.resolve())], input=payload)
    envelope = json.dumps(dict(schema=1, payload=base64.b64encode(payload).decode('ascii'),
                              signature=base64.b64encode(signature).decode('ascii')), separators=(',', ':')).encode('ascii')

    output = args.output.resolve()
    unlock = args.unlock_file.absolute()
    if unlock.resolve().is_relative_to(output) or unlock.exists():
        raise ValueError('Use a new unlock file outside the BAR output directory.')
    output.mkdir()
    with tempfile.TemporaryDirectory(dir=output) as temp:
        stage = Path(temp)
        assets = stage / 'assets' / 'bridge'
        assets.mkdir(parents=True)
        (assets / 'catalog.json').write_bytes(envelope)
        (assets / 'neo-bridge.enc').write_bytes(encrypted)
        shutil.copyfile(args.launcher, stage / 'patch-bundle')
        shutil.copyfile(ROOT / 'src/native/bcm-manager/assets/packages/package.png', stage / 'assets/icon.png')
        (stage / 'assets/main.qml').write_text(
            'import bb.cascades 1.4\nPage {\n'
            '    titleBar: TitleBar { title: "Private Neo-bridge" }\n'
            '    Container { leftPadding: ui.du(3); rightPadding: ui.du(3); topPadding: ui.du(3)\n'
            '        Label { multiline: true; text: "Open the private BAR and its separate unlock file in BC Manager." }\n'
            '    }\n}\n', encoding='ascii')
        descriptor = ET.parse(CARRIER / 'bar-descriptor.xml')
        namespace = '{http://www.qnx.com/schemas/application/1.0}'
        ET.register_namespace('', namespace[1:-1])
        for field, value in {'id': 'cloud.blackcurrant.bcm.private.neobridge', 'name': 'Private Neo-bridge',
                             'buildId': str(args.build_number), 'description': 'Encrypted Neo-bridge carrier for BC Manager'}.items():
            descriptor.getroot().find(namespace + field).text = value
        descriptor.write(stage / 'bar-descriptor.xml', encoding='utf-8', xml_declaration=True)
        candidate = stage / 'carrier.bar'
        subprocess.run([str(args.packager.resolve()), '-package', str(candidate), 'bar-descriptor.xml'], cwd=stage, check=True)
        with zipfile.ZipFile(candidate) as bar:
            if bar.testzip() is not None or bar.read(ASSET + 'catalog.json') != envelope or bar.read(ASSET + 'neo-bridge.enc') != encrypted:
                raise ValueError('Packed private BAR failed asset verification.')
        filename = f'private-neo-bridge-{args.mode}-{args.version}'
        # Keep the unlock file separately from the BAR and never pass it as a process argument.
        descriptor = os.open(unlock, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        with os.fdopen(descriptor, 'wb') as stream:
            stream.write(key.hex().encode('ascii') + b'\n')
        candidate.replace(output / (filename + '.bar'))
    print(output / (filename + '.bar'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ('archive', 'proof-tool', 'signing-key', 'launcher', 'packager', 'output', 'unlock-file'):
        parser.add_argument('--' + field, type=Path, required=True)
    parser.add_argument('--mode', choices=('install', 'update'), required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--sequence', type=int, required=True)
    parser.add_argument('--build-number', type=int, required=True)
    try:
        prepare(parser.parse_args())
    except (OSError, ValueError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Private BAR preparation failed: {error}\n')
