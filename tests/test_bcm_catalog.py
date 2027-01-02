"""Run the actual C++ verifier/parser, built with QtCore/OpenSSL/libarchive."""
import base64
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = os.environ.get('BCM_CATALOG_FIXTURE')


@unittest.skipUnless(FIXTURE, 'Set BCM_CATALOG_FIXTURE to the host-built native fixture')
class BcmCatalogTests(unittest.TestCase):
    def test_community_dependency_order_and_invalid_graphs(self):
        registry = json.loads((Path(__file__).resolve().parents[1] / 'registry/registry.json').read_text(encoding='utf-8'))
        addons = {addon['id']: addon for addon in registry['addons']}
        addons['weather']['packageDependencies'] = ['maps', 'geolocation']
        addons['maps']['packageDependencies'] = ['bbid']
        addons['geolocation']['packageDependencies'] = ['bbid']
        path = self.root / 'registry.json'
        command = [FIXTURE, 'registry-order', str(path), 'weather']

        def verify():
            path.write_text(json.dumps(registry), encoding='utf-8')
            return subprocess.run(command, capture_output=True, text=True, timeout=10)

        result = verify()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'bbid,maps,geolocation,weather')
        addons['bbid']['packageDependencies'] = ['weather']
        self.assertIn('Cyclic registry dependency', verify().stderr)
        addons['bbid']['packageDependencies'] = ['missing-package']
        self.assertIn('Unknown registry dependency', verify().stderr)

    @classmethod
    def setUpClass(cls):
        cls.keys = tempfile.TemporaryDirectory(prefix='bcm-core-key-')
        cls.key = Path(cls.keys.name) / 'private.pem'
        cls.public = Path(cls.keys.name) / 'public.pem'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048',
                        '-out', str(cls.key)], check=True, capture_output=True)
        subprocess.run(['openssl', 'pkey', '-in', str(cls.key), '-pubout', '-out', str(cls.public)],
                       check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        cls.keys.cleanup()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='bcm-core-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.package = dict(name='weather', id='weather-native', size=100, sha256='a' * 64,
                            url='https://updates.example.test/weather.zip',
                            verify='f:/var/addons/weather-native/data/output:123:456')
        self.document = dict(schema=1, version='v4.8.0', sequence=2, issued=int(time.time()) - 10,
                             expires=int(time.time()) + 3600, notes='Real release notes.', packages=[self.package])

    def envelope(self, payload=None):
        message = json.dumps(self.document).encode() if payload is None else payload
        source, signature = self.root / 'message', self.root / 'signature'
        source.write_bytes(message)
        subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(self.key), '-out', str(signature), str(source)],
                       check=True, capture_output=True)
        return dict(schema=1, payload=base64.b64encode(message).decode(), signature=base64.b64encode(signature.read_bytes()).decode())

    def parse(self, envelope=None):
        source = self.root / 'catalog.json'
        source.write_text(json.dumps(self.envelope() if envelope is None else envelope))
        return subprocess.run([FIXTURE, 'catalog', str(source), str(self.public)], capture_output=True, text=True)

    def test_valid_signed_catalog(self):
        result = self.parse()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'v4.8.0 2 1')

    def test_application_bar_metadata_and_package_policy(self):
        manifest = ('Archive-Manifest-Version: 1.5\r\n\r\nPackage-Type: application\r\n'
                    'Package-Id: testDev_fixture\r\nPackage-Name: example.app\r\n'
                    'Package-Version: 1.2.3.4\r\n\r\nApplication-Name: Test\r\n App\r\n\r\n'
                    'Archive-Asset-Name: native/app\r\n\r\n')
        path = self.root / 'application.bar'

        def inspect(text, entry='native/app'):
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('META-INF/MANIFEST.MF', text)
                archive.writestr(entry, b'fixture')
            return subprocess.run([FIXTURE, 'application-bar', str(path)], capture_output=True, text=True)

        ordinary = inspect(manifest)
        self.assertEqual(ordinary.returncode, 0, ordinary.stderr)
        self.assertEqual(ordinary.stdout.strip(), 'TestApp 1.2.3.4\ntestDev_fixture')
        for bad in [
            inspect(manifest.replace('Package-Type: application', 'Package-Type: system')),
            inspect(manifest.replace('example.app', 'cloud.futurein.blackcurrant.patch.weather')),
            inspect(manifest.replace('Package-Version:', 'Patch-Package-Type: system\r\nPackage-Version:')),
            inspect(manifest, 'native/assets/addons/weather.zip'),
            inspect(manifest, 'native/../outside'),
        ]:
            self.assertNotEqual(bad.returncode, 0, bad.stdout)

    def test_signed_package_icons_are_bounded_and_canonical(self):
        icon = (Path(__file__).resolve().parents[1] / 'src/native/bcm-manager/assets/packages/weather.png').read_bytes()
        self.package['icon_png'] = base64.b64encode(icon).decode()
        self.assertEqual(self.parse().returncode, 0)
        for broken in [b'not a png', icon[:16] + (257).to_bytes(4, 'big') + icon[20:], icon + b'x' * 32768]:
            with self.subTest(length=len(broken)):
                self.package['icon_png'] = base64.b64encode(broken).decode()
                self.assertNotEqual(self.parse().returncode, 0)
        self.package['icon_png'] = base64.b64encode(icon).decode() + '!'
        self.assertNotEqual(self.parse().returncode, 0)

    def test_package_versions_and_dependency_selection_are_signed_and_ordered(self):
        self.package.update(version='2.0.0', title='Weather', requires=['bbid'], required_addons=['neo-bridge'])
        identity = dict(self.package, name='bbid', id='bbid-fix', version='1.0.0', title='BlackBerry ID',
                        requires=[], required_addons=[], verify='f:/var/addons/bbid-fix/data/file:1:2')
        self.document['packages'] = [identity, self.package]
        source = self.root / 'catalog.json'; source.write_text(json.dumps(self.envelope()))
        result = subprocess.run([FIXTURE, 'selection', str(source), str(self.public), 'weather'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'bbid:1.0.0,weather:2.0.0')
        for names in [['unknown'], ['weather', 'weather']]:
            result = subprocess.run([FIXTURE, 'selection', str(source), str(self.public), *names], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
        self.package['requires'] = ['unknown']
        self.assertNotEqual(self.parse().returncode, 0)

    def test_versioned_dependencies_are_validated_and_displayed(self):
        self.package.update(version='2.0.0.1', requires=['bbid'], requires_versions={'bbid': 'v1.2.3.9'},
                            required_addons=['neo-bridge'])
        identity = dict(self.package, name='bbid', id='bbid-fix', version='1.2.3.10', title='BlackBerry ID',
                        requires=[], requires_versions={}, required_addons=[], verify='f:/var/addons/bbid-fix/data/file:1:2')
        self.document['packages'] = [identity, self.package]
        source = self.root / 'catalog.json'
        source.write_text(json.dumps(self.envelope()))
        result = subprocess.run([FIXTURE, 'dependencies', str(source), str(self.public)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('BlackBerry ID v1.2.3.9 or later; neo-bridge (must already be configured on this phone)', result.stdout)
        for minimum in ['1.2.3', '1.2.3.0', 'v1.2.3.10', '1.2.3.010']:
            self.package['requires_versions'] = {'bbid': minimum}
            self.assertEqual(self.parse().returncode, 0)
        for invalid in [{'bbid': '1.2.3.11'}, {'bbid': '1.2.4'}, {'bbid': '1.2'}, {'bbid': 12},
                        {'bbid': '1.2.3.1000000000'}, {'weather': '1.0.0'}, {}, [], None]:
            self.package['requires_versions'] = invalid
            with self.subTest(invalid=invalid):
                self.assertNotEqual(self.parse().returncode, 0)
        del self.package['requires_versions']
        source.write_text(json.dumps(self.envelope()))
        result = subprocess.run([FIXTURE, 'dependencies', str(source), str(self.public)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('BlackBerry ID (catalog version 1.2.3.10)', result.stdout)

    def test_transitive_versioned_dependencies_select_each_package_once_in_order(self):
        self.package.update(version='3.0.0.1', requires=['location', 'bbid'],
                            requires_versions={'location': '2.0.0.1', 'bbid': '1.0.0'})
        identity = dict(self.package, name='bbid', id='bbid-fix', version='1.0.0.1',
                        requires=[], requires_versions={}, verify='f:/var/addons/bbid-fix/data/file:1:2')
        location = dict(self.package, name='location', id='location-native', version='2.0.0.1',
                        requires=['bbid'], requires_versions={'bbid': '1.0.0.1'},
                        verify='f:/var/addons/location-native/data/file:1:2')
        self.document['packages'] = [identity, location, self.package]
        source = self.root / 'catalog.json'
        source.write_text(json.dumps(self.envelope()))
        result = subprocess.run([FIXTURE, 'selection', str(source), str(self.public), 'weather'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'bbid:1.0.0.1,location:2.0.0.1,weather:3.0.0.1')
        location['requires_versions']['bbid'] = '1.0.0.2'
        self.assertNotEqual(self.parse().returncode, 0)

    def test_dependency_version_tampering_invalidates_signature(self):
        self.package['requires_versions'] = {}
        outer = self.envelope()
        payload = json.loads(base64.b64decode(outer['payload']))
        payload['packages'][0]['requires_versions'] = {'bbid': '1.0.0.1'}
        outer['payload'] = base64.b64encode(json.dumps(payload).encode()).decode()
        self.assertNotEqual(self.parse(outer).returncode, 0)

    def test_package_author_is_preserved_and_legacy_is_unspecified(self):
        source = self.root / 'catalog.json'
        for author in ['admin', 'Renée & Team', 'é' * 96, '<b>Creator</b>', r'Literal\u0000']:
            self.package['author'] = author
            source.write_text(json.dumps(self.envelope()))
            result = subprocess.run([FIXTURE, 'authors', str(source), str(self.public)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, 'weather\t' + author + '\n')
        del self.package['author']
        source.write_text(json.dumps(self.envelope()))
        result = subprocess.run([FIXTURE, 'authors', str(source), str(self.public)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'weather\t\n')

    def test_invalid_package_author_is_rejected(self):
        for author in ['', ' admin', 'admin ', 'a\nb', 'ad\x00min', 'a\x7fb', 'a\u0085b', 'a\u2028b', 'é' * 97, 42, None]:
            with self.subTest(author=author):
                self.package['author'] = author
                self.assertNotEqual(self.parse().returncode, 0)

    def test_author_tampering_invalidates_signature(self):
        self.package['author'] = 'admin'
        outer = self.envelope()
        outer['payload'] = base64.b64encode(base64.b64decode(outer['payload']).replace(b'admin', b'other')).decode()
        self.assertNotEqual(self.parse(outer).returncode, 0)

    def test_failed_native_command_retains_output_and_fails(self):
        log = self.root / 'installer.log'
        result = subprocess.run([FIXTURE, 'failure-log', str(log)], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(log.read_text().strip(), 'Error: fixture failure')

    def test_four_part_package_version_is_preserved_by_native_catalog(self):
        self.package['version'] = '2026.10.31.12'
        source = self.root / 'catalog.json'; source.write_text(json.dumps(self.envelope()))
        result = subprocess.run([FIXTURE, 'selection', str(source), str(self.public), 'weather'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'weather:2026.10.31.12')
        for version in ['1.2', '1.2.3.4.5', '1.2.3+4', 'release', '1.2.3.1000000000']:
            self.package['version'] = version
            with self.subTest(version=version):
                self.assertNotEqual(self.parse().returncode, 0)

    def test_public_ca_copy_proof_remains_verifiable(self):
        self.package['verify'] += ' f:/var/certmgr/common/user_trusted/4042bcee.0:123:456'
        result = self.parse()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_payload_and_signature_tampering(self):
        for field in ['payload', 'signature']:
            envelope = self.envelope()
            raw = bytearray(base64.b64decode(envelope[field])); raw[20] ^= 1
            envelope[field] = base64.b64encode(raw).decode()
            with self.subTest(field=field):
                self.assertNotEqual(self.parse(envelope).returncode, 0)

    def test_invalid_time_sequence_schema_and_duplicate_packages(self):
        cases = [('expires', int(time.time()) - 1), ('issued', int(time.time()) + 3600),
                 ('sequence', 0), ('sequence', 2.5), ('schema', 2), ('packages', [self.package, self.package])]
        for name, value in cases:
            original = self.document[name]
            self.document[name] = value
            with self.subTest(name=name, value=value):
                self.assertNotEqual(self.parse().returncode, 0)
            self.document[name] = original

    def test_http_credentials_shell_rows_and_other_addon_proofs_rejected(self):
        cases = [('url', 'http://example.test/a.zip'), ('url', 'https://user:secret@example.test/a.zip'),
                 ('verify', 'f:/var/addons/weather-native/data/a:1:2;id'),
                 ('verify', 'f:/var/addons/other/data/a:1:2'),
                 ('verify', 'f:/var/addons/weather-native/data/leaf.key:1:2')]
        for name, value in cases:
            original = self.package[name]; self.package[name] = value
            with self.subTest(name=name, value=value):
                self.assertNotEqual(self.parse().returncode, 0)
            self.package[name] = original

    def test_duplicate_json_keys_and_trailing_data_rejected_even_with_valid_signature(self):
        body = json.dumps(self.document)
        for message in [body.replace('"sequence": 2', '"sequence": 2, "sequence": 3'), body + '{}']:
            with self.subTest(message=message):
                self.assertNotEqual(self.parse(self.envelope(message.encode())).returncode, 0)

    def test_archive_roundtrip_keeps_bytes_and_unix_modes(self):
        original, prepared = self.root / 'original.zip', self.root / 'prepared.zip'
        with zipfile.ZipFile(original, 'w') as z:
            for name, data, mode in [('MANIFEST', b'Package-Id: native-id\n', 0o100644),
                                     ('init/start.sh', b'#!/bin/sh\n', 0o100755), ('data/file', b'\x00payload', 0o100600)]:
                info = zipfile.ZipInfo(name); info.create_system = 3; info.external_attr = mode << 16
                z.writestr(info, data)
        result = subprocess.run([FIXTURE, 'archive', str(original), str(prepared)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        with zipfile.ZipFile(original) as a, zipfile.ZipFile(prepared) as b:
            for name in a.namelist():
                self.assertEqual(a.read(name), b.read(name))
                self.assertEqual(a.getinfo(name).external_attr >> 16 & 0o777, b.getinfo(name).external_attr >> 16 & 0o777)

    def test_native_archive_parser_rejects_private_keys_traversal_and_symlinks(self):
        for name, data, mode in [('data/../escape', b'a', 0o100600), ('data/link', b'/etc/passwd', 0o120777),
                                 ('data/leaf', b'\x00binary\x00-----BEGIN RSA PRIVATE KEY-----', 0o100600), ('patch', b'a', 0o100600)]:
            path = self.root / 'bad.zip'
            with zipfile.ZipFile(path, 'w') as z:
                z.writestr('MANIFEST', 'Package-Id: native-id\n')
                info = zipfile.ZipInfo(name); info.create_system = 3; info.external_attr = mode << 16
                z.writestr(info, data)
            result = subprocess.run([FIXTURE, 'archive', str(path)], capture_output=True)
            with self.subTest(name=name):
                self.assertNotEqual(result.returncode, 0)

    def prepare_update(self, old_recipe=b'/usr/lib/original\n0x1: 0x01 0x02\n', new_recipe=b'/usr/lib/original\n0x1: 0x01 0x02\n', old_start=None):
        old, incoming, prepared = self.root / 'installed.zip', self.root / 'incoming.zip', self.root / 'prepared.zip'
        for path, recipe, runtime, links in [(old, old_recipe, b'old runtime', b'ln:runtime:/usr/lib/runtime\nln:original:/usr/lib/original\n'),
                                            (incoming, new_recipe, b'new runtime', b'ln:runtime:/usr/lib/runtime\n')]:
            with zipfile.ZipFile(path, 'w') as z:
                z.writestr('MANIFEST', 'Package-Id: native-id\n')
                z.writestr('data/runtime', runtime); z.writestr('data/links', links)
                if recipe is not None:
                    z.writestr('data/patch', recipe)
                if path == old and old_start:
                    z.writestr('init/start.sh', old_start)
        return subprocess.run([FIXTURE, 'reuse', str(incoming), str(old), str(prepared)], capture_output=True, text=True), prepared

    def test_runtime_update_reuses_identical_recipe_and_effective_links(self):
        result, prepared = self.prepare_update()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'data')
        with zipfile.ZipFile(prepared) as z:
            self.assertNotIn('data/patch', z.namelist())
            self.assertEqual(z.read('data/runtime'), b'new runtime')
            self.assertEqual(z.read('data/links'), b'ln:runtime:/usr/lib/runtime\nln:original:/usr/lib/original\n')

    def test_changed_removed_recipes_and_stale_startup_never_prepare_native_install(self):
        for kwargs in [dict(new_recipe=b'/usr/lib/original\n0x1: 0x01 0x03\n'), dict(new_recipe=None),
                       dict(old_start=b'#!/bin/sh\nold-service\n')]:
            with self.subTest(kwargs=kwargs):
                result, prepared = self.prepare_update(**kwargs)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(prepared.exists())


class KnownReleaseTests(unittest.TestCase):
    def test_known_release_table_matches_reviewed_archives(self):
        subprocess.run([sys.executable, '-B', str(ROOT / 'scripts/generate-known-releases.py'), '--check'], check=True)
