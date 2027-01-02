"""Patch release records, the public ZIP boundary and registration."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import patch_releases as patches
import importlib
register = importlib.import_module('register-patch')


class PatchReleaseTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='bcm-registry-test-')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / 'registry').mkdir()
        self.write('registry.json', dict(schemaVersion=1, addons=[
            dict(id='weather', packageId='weather-native', version='1.0.0.1', state='source-only', artifact=None)]))
        self.write('releases.json', dict(schemaVersion=1, releases=[]))

    def write(self, name, data):
        (self.root / 'registry' / name).write_text(json.dumps(data), 'utf-8')

    def read(self, name):
        return json.loads((self.root / 'registry' / name).read_text('utf-8'))

    def pack(self, version='1.0.0.2', identity='weather-native', extras=None):
        path = self.root / 'patch.zip'
        with zipfile.ZipFile(path, 'w') as archive:
            archive.writestr('MANIFEST', f'Package-Id: {identity}\nPackage-Version: {version}\n')
            archive.writestr('data/file', b'public payload')
            for name, body in (extras or {}).items():
                archive.writestr(name, body)
        return path

    def test_registration_pins_the_release_asset(self):
        path = self.pack()
        row = register.register('weather', path, self.root)
        self.assertEqual(row['sha256'], hashlib.sha256(path.read_bytes()).hexdigest())
        addon = self.read('registry.json')['addons'][0]
        self.assertEqual((addon['state'], addon['version']), ('installable', '1.0.0.2'))
        self.assertEqual(addon['artifact']['releaseUrl'], 'https://github.com/T-REX-XP/bc-manager/releases/'
                         'download/weather-v1.0.0.2/weather-1.0.0.2.zip')
        self.assertEqual(addon['artifact']['url'], 'https://t-rex-xp.github.io/bc-manager/addons/weather-1.0.0.2.zip')
        self.assertEqual(self.read('releases.json')['releases'], [row])

    def test_registration_refuses_reuse_downgrade_and_other_packages(self):
        register.register('weather', self.pack(), self.root)
        before = self.read('registry.json')
        for version, identity in (('1.0.0.2', 'weather-native'), ('1.0.0.1', 'weather-native'), ('1.0.0.3', 'other')):
            with self.subTest(version=version, identity=identity), self.assertRaises(ValueError):
                register.register('weather', self.pack(version, identity), self.root)
        self.assertEqual(before, self.read('registry.json'))

    def test_private_or_unsafe_archives_are_refused(self):
        for extras in ({'data/id': b'-----BEGIN RSA PRIVATE KEY-----\nfixture'}, {'data/leaf.key': b'x'},
                       {'../escape': b'x'}, {'RELEASE': b'x'}):
            with self.subTest(extras=list(extras)), self.assertRaises(ValueError):
                patches.public_archive(self.pack(extras=extras))

    def test_symlinks_are_refused(self):
        path = self.pack()
        with zipfile.ZipFile(path, 'a') as archive:
            link = zipfile.ZipInfo('data/link'); link.external_attr = 0o120777 << 16
            archive.writestr(link, '/etc/passwd')
        with self.assertRaises(ValueError):
            patches.public_archive(path)

    def test_replaced_release_asset_is_refused_and_not_cached(self):
        body = self.pack().read_bytes()
        row = dict(id='weather', version='1.0.0.2', size=len(body), sha256=hashlib.sha256(body).hexdigest())

        class Response:
            def __init__(self, data): self.data = data
            def __enter__(self): return self
            def __exit__(self, *_): return False
            def read(self, limit): return self.data[:limit]
        cache = self.root / 'cache'
        with patch.object(patches, 'CACHE', cache):
            for bad in (body[:-1] + b'?', body + b'?', b''):
                with patch.object(patches.urllib.request, 'urlopen', return_value=Response(bad)), self.assertRaises(ValueError):
                    patches.fetch(row)
            self.assertFalse(cache.exists())
            with patch.object(patches.urllib.request, 'urlopen', return_value=Response(body)):
                self.assertEqual(patches.fetch(row).read_bytes(), body)
            with patch.object(patches.urllib.request, 'urlopen', side_effect=AssertionError('cached copy expected')):
                patches.fetch(row)


if __name__ == '__main__':
    unittest.main()
