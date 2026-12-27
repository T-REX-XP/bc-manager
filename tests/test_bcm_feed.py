"""Real catalog signatures and public-package boundaries, without a handset."""
import base64
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('bcm_feed', ROOT / 'scripts/bcm-feed.py')
feed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(feed)


@unittest.skipUnless(shutil.which('openssl'), 'OpenSSL is required')
class BcmFeedTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.keys = tempfile.TemporaryDirectory(prefix='bcm-test-key-')
        cls.key = Path(cls.keys.name) / 'signer.pem'
        cls.public = Path(cls.keys.name) / 'public.pem'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048',
                        '-out', str(cls.key)], check=True, capture_output=True)
        subprocess.run(['openssl', 'pkey', '-in', str(cls.key), '-pubout', '-out', str(cls.public)],
                       check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        cls.keys.cleanup()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='bcm-feed-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.release = self.root / 'release'
        (self.release / 'dist').mkdir(parents=True)
        self.output = self.root / 'published'
        self.icon = self.root / 'icon.png'
        self.icon.write_bytes(base64.b64decode(
            'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jbpwAAAAASUVORK5CYII='))
        self.pack('weather', 'weather-native')
        self.pack('bbid', 'bbid-fix')
        self.receipt = dict(install_schema=1, install_order='bbid weather',
                            package_verify={n: f'f:/var/addons/{i}/data/file:1:2'
                                            for n, i in [('bbid', 'bbid-fix'), ('weather', 'weather-native')]})
        self.checksums()

    def pack(self, name, identity, extras=None):
        with zipfile.ZipFile(self.release / 'dist' / (name + '.zip'), 'w') as z:
            z.writestr('MANIFEST', 'Package-Id: ' + identity + '\n')
            z.writestr('data/file', b'public payload')
            for name, value in (extras or {}).items():
                z.writestr(name, value)

    def checksums(self):
        (self.release / 'release.json').write_text(json.dumps(self.receipt), encoding='utf-8')
        paths = [self.release / 'release.json', *sorted((self.release / 'dist').iterdir())]
        (self.release / 'SHA256SUMS').write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest() +
                                                    '  ' + p.relative_to(self.release).as_posix() + '\n' for p in paths), encoding='ascii')

    def publish(self, **kwargs):
        params = dict(release=self.release, names=['weather', 'bbid'], base_url='https://updates.example.test/bcm',
                      version='v4.8.0.1', sequence=1, notes='Fixes and improvements.', signing_key=self.key, output=self.output,
                      author='Fixture Creator')
        params.update(kwargs)
        params.setdefault('package_icons', {name: self.icon for name in params['names']})
        return feed.publish(**params)

    def test_signed_catalog_preserves_install_order_and_archive_bytes(self):
        path = self.publish()
        outer = json.loads(path.read_text())
        payload, signature = base64.b64decode(outer['payload']), base64.b64decode(outer['signature'])
        message, sig = self.root / 'message', self.root / 'signature'
        message.write_bytes(payload); sig.write_bytes(signature)
        command = ['openssl', 'dgst', '-sha256', '-verify', str(self.public), '-signature', str(sig), str(message)]
        self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
        document = json.loads(payload)
        self.assertEqual(outer['schema'], 1)
        self.assertEqual(document['schema'], 1)
        self.assertTrue(all('required_sources' not in p for p in document['packages']))
        self.assertEqual([p['name'] for p in document['packages']], ['bbid', 'weather'])
        self.assertEqual(document['sequence'], 1)
        for p in document['packages']:
            self.assertEqual(p['author'], 'Fixture Creator')
            target = self.output / p['url'].rsplit('/', 1)[1]
            self.assertEqual(target.read_bytes(), (self.release / 'dist' / (p['name'] + '.zip')).read_bytes())
        message.write_bytes(payload.replace(b'v4.8.0', b'v0.0.0'))
        self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)

    def test_package_authors_are_signed_individual_and_retained(self):
        first = self.publish(author='admin', package_authors={'weather': 'Renée & Team'})
        second = self.publish(author=None, previous_catalog=first, sequence=2, output=self.root / 'second')
        packages = json.loads(base64.b64decode(json.loads(second.read_text())['payload']))['packages']
        self.assertEqual([(p['name'], p['author']) for p in packages], [('bbid', 'admin'), ('weather', 'Renée & Team')])

    def test_missing_invalid_or_unknown_package_authors_are_rejected(self):
        for value in [None, '', ' ', ' admin', 'admin ', 'admin\nteam', 'ad\x00min', 'a\x7fb', 'a\u0085b', 'a\u2028b', 'é' * 97]:
            with self.subTest(author=value), self.assertRaises(ValueError):
                self.publish(author=value)
            self.assertFalse(self.output.exists())
        with self.assertRaisesRegex(ValueError, 'author selection'):
            self.publish(package_authors={'unknown': 'admin'})

    def test_receipt_tampering_is_rejected(self):
        (self.release / 'release.json').write_text('{}')
        with self.assertRaisesRegex(ValueError, 'receipt checksum'):
            self.publish()

    def test_package_tampering_is_rejected_before_output(self):
        with (self.release / 'dist/weather.zip').open('ab') as stream:
            stream.write(b'tamper')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            self.publish()
        self.assertFalse(self.output.exists())

    def test_private_identity_and_traversal_never_publish(self):
        for extra in [{'data/leaf': b'-----BEGIN PRIVATE KEY-----\nsecret'},
                      {'data/device.key': b'secret'}, {'data/../../escape': b'x'},
                      {'data/authorized_keys2': b'login identity'}, {'patch': b'old recipe'}]:
            with self.subTest(extra=list(extra)):
                self.pack('weather', 'weather-native', extra); self.checksums()
                with self.assertRaises(ValueError):
                    self.publish()
                self.assertFalse(self.output.exists())

    def test_duplicate_native_identity_is_rejected(self):
        self.pack('weather', 'bbid-fix'); self.checksums()
        with self.assertRaisesRegex(ValueError, 'Duplicate native'):
            self.publish()

    def test_missing_proof_cannot_create_installable_catalog(self):
        del self.receipt['package_verify']['weather']; self.checksums()
        with self.assertRaisesRegex(ValueError, 'verification'):
            self.publish()

    def test_native_copied_public_ca_proof_is_supported(self):
        self.receipt['package_verify']['bbid'] += ' f:/var/certmgr/common/user_trusted/4042bcee.0:123:456'
        self.checksums()
        self.assertTrue(self.publish().is_file())

    def test_per_package_versions_survive_unchanged_release(self):
        first = self.publish(package_versions={'weather': '1.2.0.7'})
        second = self.publish(version='v4.9.0.1', sequence=2, output=self.root / 'second', previous_catalog=first)
        payload = json.loads(base64.b64decode(json.loads(second.read_text())['payload']))
        packages = {p['name']: p for p in payload['packages']}
        self.assertEqual(packages['weather']['version'], '1.2.0.7')
        self.assertEqual(packages['bbid']['version'], 'v4.8.0.1')
        self.assertEqual(packages['weather']['requires'], ['bbid'])

    def test_same_day_builds_compare_numerically_and_keep_unchanged_packages(self):
        first = self.publish(version='2026.10.31.9')
        self.pack('weather', 'weather-native', {'data/new': b'new build'})
        self.checksums()
        second = self.publish(version='2026.10.31.10', sequence=2, output=self.root / 'second', previous_catalog=first)
        packages = {p['name']: p for p in json.loads(base64.b64decode(json.loads(second.read_text())['payload']))['packages']}
        self.assertEqual(packages['weather']['version'], '2026.10.31.10')
        self.assertEqual(packages['bbid']['version'], '2026.10.31.9')
        for version in ['2026.10.31.2', '2026.10.31.10', '2026.10.31.010']:
            self.pack('weather', 'weather-native', {'data/new': b'different bytes'})
            self.checksums()
            with self.subTest(version=version), self.assertRaisesRegex(ValueError, 'higher version'):
                self.publish(version=version, sequence=3, output=self.root / 'bad', previous_catalog=second)

    def test_new_versions_require_build_and_legacy_comparison_uses_zero(self):
        self.assertEqual(feed.version_numbers('2026.10.31'), (2026, 10, 31, 0))
        self.assertEqual(feed.version_numbers('2026.10.31.10'), (2026, 10, 31, 10))
        for version in ['2026.10.31', '1.2.3.4.5', '1.2.3+4']:
            with self.subTest(version=version), self.assertRaises(ValueError):
                self.publish(version=version)

    def test_legacy_versions_are_retained_unchanged_until_a_new_build(self):
        first = self.publish(version='2026.10.31.1')
        outer = json.loads(first.read_text())
        document = json.loads(base64.b64decode(outer['payload']))
        for package in document['packages']:
            package['version'] = '2026.10.31'
            package.pop('requires_versions', None)
        payload = json.dumps(document).encode()
        message, signature = self.root / 'legacy-payload', self.root / 'legacy-signature'
        message.write_bytes(payload)
        subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(self.key), '-out', str(signature), str(message)], check=True, capture_output=True)
        outer['payload'] = base64.b64encode(payload).decode()
        outer['signature'] = base64.b64encode(signature.read_bytes()).decode()
        legacy = self.root / 'legacy.json'; legacy.write_text(json.dumps(outer))
        second = self.publish(version='2026.10.31.2', sequence=2, output=self.root / 'second', previous_catalog=legacy)
        packages = json.loads(base64.b64decode(json.loads(second.read_text())['payload']))['packages']
        self.assertEqual([p['version'] for p in packages], ['2026.10.31', '2026.10.31'])
        self.pack('weather', 'weather-native', {'data/new': b'first explicit build'})
        self.checksums()
        third = self.publish(version='2026.10.31.2', sequence=3, output=self.root / 'third', previous_catalog=second)
        packages = json.loads(base64.b64decode(json.loads(third.read_text())['payload']))['packages']
        self.assertEqual([p['version'] for p in packages], ['2026.10.31', '2026.10.31.2'])

    def test_previous_version_catalog_must_have_the_same_publisher_signature(self):
        first = self.publish()
        outer = json.loads(first.read_text())
        signature = bytearray(base64.b64decode(outer['signature'])); signature[0] ^= 1
        outer['signature'] = base64.b64encode(signature).decode(); first.write_text(json.dumps(outer))
        with self.assertRaises(subprocess.CalledProcessError):
            self.publish(sequence=2, output=self.root / 'second', previous_catalog=first)

    def test_proof_cannot_inject_shell_or_hash_private_identity(self):
        for row in ['f:/var/addons/weather-native/data/a:1:2;id', 'f:/var/addons/weather-native/data/leaf.key:1:2',
                    'f:/var/addons/other/data/a:1:2', 'l:/usr/lib/a:/var/addons/other/data/a',
                    'f:/var/addons/weather-native/../secret:1:2', 'q:/var/addons/weather-native/a:0:rwx------:/tmp/evil']:
            with self.subTest(row=row):
                self.receipt['package_verify']['weather'] = row; self.checksums()
                with self.assertRaises(ValueError):
                    self.publish()

    def test_immutable_output_and_https_are_enforced(self):
        self.publish()
        before = (self.output / 'catalog.json').read_bytes()
        with self.assertRaisesRegex(ValueError, 'new directory'):
            self.publish()
        self.assertEqual(before, (self.output / 'catalog.json').read_bytes())
        for url in ['http://example.test/', 'https://user:password@example.test/', 'https://example.test/#fragment']:
            with self.subTest(url=url), self.assertRaises(ValueError):
                self.publish(base_url=url, output=self.root / 'bad')

    def test_downgrade_sequence_and_duplicate_selection_are_rejected(self):
        for sequence in [0, -1, 2**31]:
            with self.subTest(sequence=sequence), self.assertRaises(ValueError):
                self.publish(sequence=sequence)
        with self.assertRaises(ValueError):
            self.publish(names=['bbid', 'bbid'])

    def test_unix_zip_symlinks_are_rejected(self):
        path = self.release / 'dist/weather.zip'
        with zipfile.ZipFile(path, 'a') as z:
            info = zipfile.ZipInfo('data/alias'); info.create_system = 3; info.external_attr = 0o120777 << 16
            z.writestr(info, '/etc/passwd')
        self.checksums()
        with self.assertRaisesRegex(ValueError, 'Unsafe'):
            self.publish()

    def document(self, catalog):
        return json.loads(base64.b64decode(json.loads(catalog.read_text())['payload']))

    def test_withdrawn_package_cannot_be_selected_by_name_or_native_id(self):
        with self.assertRaisesRegex(ValueError, 'withdrawn package'):
            self.publish(names=['volte'])
        self.pack('weather', 'volte')
        self.checksums()
        with self.assertRaisesRegex(ValueError, 'withdrawn package'):
            self.publish()

    def test_reissue_drops_withdrawn_entries_and_preserves_surviving_zip_bytes(self):
        self.pack('volte', 'volte')
        self.receipt['install_order'] += ' volte'
        self.receipt['package_verify']['volte'] = 'f:/var/addons/volte/data/file:1:2'
        self.checksums()
        with patch.object(feed, 'WITHDRAWN_PACKAGES', set()):
            first = self.publish(names=['bbid', 'weather', 'volte'])
        old = self.document(first)['packages']
        (first.parent / old[-1]['url'].rsplit('/', 1)[1]).unlink()
        second = self.publish(release=None, names=[], previous_catalog=first, retain_previous=True,
                              sequence=2, output=self.root / 'second')
        self.assertEqual(self.document(second)['packages'], old[:-1])
        self.assertEqual(self.document(second)['sequence'], 2)
        self.assertEqual(sorted(p.name for p in second.parent.iterdir()),
                         sorted(['catalog.json', *(p['url'].rsplit('/', 1)[1] for p in old[:-1])]))
        for package in old[:-1]:
            filename = package['url'].rsplit('/', 1)[1]
            self.assertEqual((second.parent / filename).read_bytes(), (first.parent / filename).read_bytes())

    def prepare_standalone_package(self):
        self.pack('standalone', 'standalone-native')
        self.receipt = dict(install_schema=1, install_order='standalone', kind='private prepared bridge release',
                            package_verify={'standalone': 'f:/var/addons/standalone-native/data/file:1:2'})
        self.checksums()
        return dict(names=['standalone'], package_dependencies={'standalone': []},
                    package_icons={'standalone': self.icon})

    def test_explicit_empty_dependencies_disable_bbid_and_bridge_inference(self):
        self.receipt['kind'] = 'private prepared bridge release'; self.checksums()
        catalog = self.publish(package_dependencies={'weather': []})
        packages = {p['name']: p for p in self.document(catalog)['packages']}
        self.assertEqual(packages['weather']['requires'], [])
        self.assertEqual(packages['weather']['required_addons'], [])

    def test_dependency_overrides_are_validated_against_catalog_order(self):
        for dependencies in [[], {'unknown': []}, {'weather': 'bbid'}, {'weather': ['bbid', 'bbid']},
                             {'weather': ['weather']}, {'weather': ['missing']}, {'bbid': ['weather']}]:
            with self.subTest(dependencies=dependencies), self.assertRaises(ValueError):
                self.publish(package_dependencies=dependencies)
            self.assertFalse(self.output.exists())

    def test_retained_catalog_preserves_old_bbm_metadata_and_archive(self):
        self.pack('bbm', 'bbm-native')
        self.receipt = dict(install_schema=1, install_order='bbid bbm', kind='private prepared bridge release',
                            package_verify={'bbid': 'f:/var/addons/bbid-fix/data/file:1:2',
                                            'bbm': 'f:/var/addons/bbm-native/data/file:1:2'})
        self.checksums()
        old_base = 'https://bcm.futurein.cloud/packages'
        new_base = 'https://bcm.blackcurrant.cloud/packages'
        first = self.publish(names=['bbid', 'bbm'], base_url=old_base, package_versions={'bbm': '1.2.3.4'},
                             package_authors={'bbm': 'Original BBM Creator'})
        old = self.document(first)['packages']
        # A different, unselected BBM input must never replace the published ZIP.
        self.pack('bbm', 'bbm-native', {'data/later-input': b'not this publication'})
        params = self.prepare_standalone_package()
        second = self.publish(**params, base_url=new_base, previous_catalog=first, retain_previous=True,
                              sequence=2, output=self.root / 'second', author='Standalone Creator')
        packages = self.document(second)['packages']
        self.assertEqual([p['name'] for p in packages], ['bbid', 'bbm', 'standalone'])
        self.assertEqual(packages[:2], [dict(p, url=p['url'].replace(old_base, new_base)) for p in old])
        self.assertEqual(packages[2]['title'], 'standalone')
        self.assertEqual(packages[2]['requires'], [])
        self.assertEqual(packages[2]['required_addons'], [])
        for package in old:
            filename = package['url'].rsplit('/', 1)[1]
            self.assertEqual((second.parent / filename).read_bytes(), (first.parent / filename).read_bytes())

    def test_dependencies_default_to_catalog_versions(self):
        packages = self.document(self.publish())['packages']
        self.assertEqual(packages[1]['requires_versions'], {'bbid': packages[0]['version']})

    def test_legacy_dependencies_preserve_names_and_reject_minimums(self):
        with self.assertRaisesRegex(ValueError, 'cannot represent a minimum'):
            self.publish(legacy_dependencies=True, package_dependencies={'weather': ['bbid@4.8.0']})
        self.assertFalse(self.output.exists())
        packages = self.document(self.publish(legacy_dependencies=True))['packages']
        self.assertEqual(packages[1]['requires'], ['bbid'])
        self.assertTrue(all('requires_versions' not in package for package in packages))

    def test_explicit_minimum_dependency_version(self):
        packages = self.document(self.publish(package_dependencies={'weather': ['bbid@v4.8.0']}))['packages']
        self.assertEqual(packages[1]['requires'], ['bbid'])
        self.assertEqual(packages[1]['requires_versions'], {'bbid': 'v4.8.0'})

    def test_invalid_or_unsatisfied_dependency_version_is_not_published(self):
        for values in [['bbid@4.8.0.2'], ['bbid@4.8.1'], ['bbid@'], ['bbid@1.2'],
                       ['bbid@1.2.3.4.5'], ['bbid@1.2.3@1.0.0'], ['bbid', 'bbid@1.0.0'],
                       ['weather@1.0.0'], ['missing@1.0.0']]:
            with self.subTest(values=values), self.assertRaises(ValueError):
                self.publish(package_dependencies={'weather': values})
            self.assertFalse(self.output.exists())

    def test_minimum_dependency_versions_survive_republication(self):
        first = self.publish(package_dependencies={'weather': ['bbid@v4.8.0']})
        second = self.publish(previous_catalog=first, sequence=2, output=self.root / 'second')
        self.assertEqual(self.document(second)['packages'][1]['requires_versions'], {'bbid': 'v4.8.0'})

    def test_required_sources_signed_for_both_recipe_stages(self):
        stock_library = '/usr/lib/libweather.so'
        application_binary = '/apps/sys.weather-id/native/Weather'
        self.pack('weather', 'weather-native', {
            'data/patch': f'!{stock_library}\r\n0x0: 0x01 0x02\r\n',
            'init/patch': f'{application_binary}\n{stock_library}\n',
        })
        self.checksums()
        requirements = {stock_library: 'a' * 64, application_binary: 'b' * 64}
        catalog = self.publish(required_sources={'weather': requirements})
        outer = json.loads(catalog.read_text())
        document = self.document(catalog)
        self.assertEqual(outer['schema'], 1)
        self.assertEqual(document['schema'], 2)
        self.assertNotIn('required_sources', document['packages'][0])
        self.assertEqual(document['packages'][1]['required_sources'], requirements)

        message, signature = self.root / 'firmware-message', self.root / 'firmware-signature'
        payload = base64.b64decode(outer['payload'])
        message.write_bytes(payload)
        signature.write_bytes(base64.b64decode(outer['signature']))
        verify = ['openssl', 'dgst', '-sha256', '-verify', str(self.public), '-signature', str(signature), str(message)]
        self.assertEqual(subprocess.run(verify, capture_output=True).returncode, 0)
        message.write_bytes(payload.replace(b'a' * 64, b'c' * 64))
        self.assertNotEqual(subprocess.run(verify, capture_output=True).returncode, 0)

    def test_required_sources_reject_invalid_paths_hashes_and_inexact_coverage(self):
        valid_path = '/base/bin/weather'
        other_path = '/base/usr/lib/libother.so'
        self.pack('weather', 'weather-native', {'data/patch': f'{valid_path}\n{other_path}\n'})
        self.checksums()
        digest = 'a' * 64
        invalid = [None, [], {}, {valid_path: digest}, {valid_path: 'A' * 64, other_path: digest},
                   {valid_path: True, other_path: digest}, {valid_path: '0' * 63, other_path: digest},
                   {valid_path: digest, other_path: digest, '/usr/lib/extra': digest},
                   {f'/usr/lib/file-{index}': digest for index in range(33)}]
        for path in ('/var/accounts/data', '/base/bin/', '/base/bin/../file', '/base/bin/./file',
                     '/base/bin//file', '/base/bin/Stock.P12', '/usr/lib/Private.PFX',
                     '/apps/sys.weather/native/Private.KeY', '/apps/thirdparty/native/file',
                     '/base/usr/config/file', '/base/bin/' + 'a' * 503):
            invalid.append({path: digest, other_path: digest})
        for requirements in invalid:
            with self.subTest(requirements=requirements), self.assertRaises(ValueError):
                self.publish(required_sources={'weather': requirements})
            self.assertFalse(self.output.exists())
        with self.assertRaisesRegex(ValueError, 'required source package selection'):
            self.publish(required_sources={'unselected': {valid_path: digest}})

    def test_required_sources_survive_republication_and_retention(self):
        stock_library = '/usr/lib/libweather.so'
        self.pack('weather', 'weather-native', {'data/patch': stock_library + '\n'})
        self.checksums()
        requirements = {stock_library: 'a' * 64}
        first = self.publish(required_sources={'weather': requirements})
        republished = self.publish(previous_catalog=first, sequence=2, output=self.root / 'republished')
        retained = self.publish(names=['bbid'], previous_catalog=first, retain_previous=True,
                                sequence=2, output=self.root / 'retained')
        for catalog in (republished, retained):
            document = self.document(catalog)
            self.assertEqual(document['schema'], 2)
            self.assertEqual(document['packages'][1]['required_sources'], requirements)
        incompatible = dict(self.document(first)['packages'][1],
                            required_sources={'/usr/lib/libother.so': 'b' * 64})
        with self.assertRaisesRegex(ValueError, 'exactly match'):
            feed.retained_archive(incompatible, first.parent, 'https://updates.example.test/bcm')

    def test_inherited_required_sources_must_match_changed_recipe(self):
        self.pack('weather', 'weather-native', {'data/patch': '/usr/lib/libold.so\n'})
        self.checksums()
        first = self.publish(required_sources={'weather': {'/usr/lib/libold.so': 'a' * 64}})
        self.pack('weather', 'weather-native', {'init/patch': '!/usr/lib/libnew.so\n'})
        self.checksums()
        params = dict(previous_catalog=first, sequence=2, output=self.root / 'second', version='v4.8.0.2')
        with self.assertRaisesRegex(ValueError, 'exactly match'):
            self.publish(**params)
        with self.assertRaises(ValueError):
            self.publish(**params, required_sources={'weather': {}})
        replacement = {'/usr/lib/libnew.so': 'b' * 64}
        second = self.publish(**params, required_sources={'weather': replacement})
        self.assertEqual(self.document(second)['packages'][1]['required_sources'], replacement)

    def test_required_sources_file_rejects_duplicate_keys_and_non_objects(self):
        config = self.root / 'required-sources.json'
        for content in ('{"weather": {}, "weather": {}}',
                        '{"weather": {"/base/bin/a": "x", "/base/bin/a": "y"}}', 'null', '[]'):
            with self.subTest(content=content), self.assertRaises(ValueError):
                config.write_text(content, encoding='utf-8')
                feed.load_required_sources(config)

    def test_required_sources_file_works_with_both_publisher_commands(self):
        stock = '/base/usr/hmi/stock/runtime'
        self.pack('weather', 'weather-native', {'data/patch': f'{stock}\n'})
        self.checksums()
        requirements = {'weather': {stock: 'a' * 64}}
        config, notes, bundle = (self.root / name for name in ('required.json', 'notes.txt', 'patch.zip'))
        config.write_text(json.dumps(requirements), encoding='utf-8')
        notes.write_text('Fixture', encoding='utf-8')
        with zipfile.ZipFile(bundle, 'w') as archive:
            for name in ('release.json', 'SHA256SUMS', 'dist/weather.zip'):
                archive.write(self.release / name, name)
        commands = [
            ('bcm-feed.py', '--release', str(self.release), '--base-url', 'https://updates.example.test/bcm'),
            ('prepare-bcm-release.py', '--bundle', str(bundle)),
        ]
        for script, *arguments in commands:
            with self.subTest(script=script):
                output = self.root / script
                result = subprocess.run([
                    sys.executable, '-B', str(ROOT / 'scripts' / script), *arguments,
                    '--packages', 'weather', '--version', 'v4.8.0.1', '--sequence', '1', '--notes', str(notes),
                    '--signing-key', str(self.key), '--output', str(output), '--author', 'Fixture',
                    '--required-sources', str(config),
                ], capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr)
                document = self.document(output / 'catalog.json')
                self.assertEqual(document['schema'], 2)
                self.assertEqual(document['packages'][0]['required_sources'], requirements['weather'])

    def test_retained_dependency_can_be_used_by_new_package(self):
        first = self.publish()
        params = self.prepare_standalone_package()
        params['package_dependencies'] = {'standalone': ['weather']}
        second = self.publish(**params, previous_catalog=first, retain_previous=True,
                              sequence=2, output=self.root / 'second')
        self.assertEqual(self.document(second)['packages'][-1]['requires'], ['weather'])
        self.assertEqual(self.document(second)['packages'][-1]['requires_versions'], {'weather': 'v4.8.0.1'})

    def test_selected_update_keeps_retained_install_order(self):
        first = self.publish()
        old_bbid = self.document(first)['packages'][0]
        self.pack('weather', 'weather-native', {'data/update': b'new version'})
        self.receipt['install_order'] = 'weather'; self.checksums()
        second = self.publish(names=['weather'], previous_catalog=first, retain_previous=True,
                              version='v4.8.0.2', sequence=2, output=self.root / 'second')
        packages = self.document(second)['packages']
        self.assertEqual([p['name'] for p in packages], ['bbid', 'weather'])
        self.assertEqual(packages[0], old_bbid)
        self.assertEqual(packages[1]['version'], 'v4.8.0.2')
        self.assertEqual(packages[1]['requires'], ['bbid'])

    def test_missing_or_altered_retained_archives_are_refused(self):
        first = self.publish()
        package = self.document(first)['packages'][0]
        archive = first.parent / package['url'].rsplit('/', 1)[1]
        original = archive.read_bytes()
        params = self.prepare_standalone_package()
        for replacement in (None, original + b'tampered'):
            with self.subTest(replacement='missing' if replacement is None else 'tampered'):
                if replacement is None:
                    archive.unlink()
                else:
                    archive.write_bytes(replacement)
                with self.assertRaisesRegex(ValueError, 'retained archive|Retained archive'):
                    self.publish(**params, previous_catalog=first, retain_previous=True,
                                 sequence=2, output=self.root / 'second')
                self.assertFalse((self.root / 'second').exists())
                archive.write_bytes(original)

    def test_retention_requires_signed_previous_catalog_and_higher_sequence(self):
        with self.assertRaisesRegex(ValueError, 'previous signed catalog'):
            self.publish(retain_previous=True)
        first = self.publish()
        with self.assertRaisesRegex(ValueError, 'higher release sequence'):
            self.publish(previous_catalog=first, retain_previous=True,
                         sequence=1, output=self.root / 'second')

    def test_retention_rejects_duplicate_native_id_from_new_package(self):
        first = self.publish()
        params = self.prepare_standalone_package()
        self.pack('standalone', 'bbid-fix')
        self.receipt['package_verify']['standalone'] = 'f:/var/addons/bbid-fix/data/file:1:2'
        self.checksums()
        with self.assertRaisesRegex(ValueError, 'Duplicate package name or native'):
            self.publish(**params, previous_catalog=first, retain_previous=True,
                         sequence=2, output=self.root / 'second')
