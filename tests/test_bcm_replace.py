"""Update, repair and uninstall of installed add-ons, with an emulated path manager."""
import hashlib
import json
import os
import shutil
import subprocess
import unittest
import zipfile
from pathlib import Path

WORKER = os.environ.get('BCM_REPLACE_FIXTURE', '')
ID = 'bcm-replace-test'
APP = Path('/apps/sys.bcm-replace-test')
ADDONS, STATE = Path('/var/addons'), Path('/var/rootdata/bcm-manager')
STOCK = b'header { text: "Stock" }\nvalue: 1\n'
OTHER = b'second original file\n'
# Mimics the native installer: recipes read the visible file, then links replace it.
INSTALLER = r'''#!/usr/bin/env python3
import os, re, sys, zipfile
from pathlib import Path
mode = Path('/var/rootdata/test-installer-mode')
mode = mode.read_text() if mode.exists() else ''
archive = zipfile.ZipFile(sys.argv[1])
name = re.search(r'Package-Id: (\S+)', archive.read('MANIFEST').decode()).group(1)
addon = Path('/var/addons') / name
if mode == 'fail': print('Error: fixture failure'); sys.exit(0)
addon.mkdir(exist_ok=True)
for entry in archive.namelist():
    if entry == 'pkg.bar' or entry.endswith('/'): continue
    target = addon / entry; target.parent.mkdir(parents=True, exist_ok=True); target.write_bytes(archive.read(entry))
for stage in ('data', 'init'):
    recipe, links, output = addon / stage / 'patch', addon / stage / 'links', None
    if recipe.exists():
        generated = []
        for line in recipe.read_text().split('\n'):
            line = line.strip()
            if line.lstrip('!').startswith('/'):
                source = Path(line.lstrip('!')); output = addon / stage / source.name
                body = bytearray(source.read_bytes()); output.write_bytes(body)
                if not line.startswith('!'):
                    generated.append(f'ln:{source.name}:{source}')
                    generated += [f'ln:{source.name}:{alias}' for alias in source.parent.iterdir()
                                  if alias.is_symlink() and os.readlink(alias) == str(source)]
            elif line.startswith('0x'):
                offset, _, desired = re.findall(r'0x([0-9a-fA-F]+)', line)
                body = bytearray(output.read_bytes()); body[int(offset, 16)] = int(desired, 16); output.write_bytes(body)
        links.write_text((links.read_text() if links.exists() else '') + '\n#\n' + '\n'.join(generated) + '\n')
    if links.exists():
        for line in links.read_text().split('\n'):
            if not line.startswith('ln:') or mode == 'partial': continue
            _, source, target = line.split(':'); target = Path(target)
            if target.is_symlink() or target.exists(): target.unlink()
            target.symlink_to(addon / stage / source)
print('Installation completed successfully.')
'''


@unittest.skipUnless(WORKER and os.name == 'posix' and os.environ.get('BCM_ISOLATED_ROOT_TESTS') == '1',
                     'requires the isolated root container and the replacement fixture')
class ReplaceTests(unittest.TestCase):
    def setUp(self):
        self.clean()
        self.addCleanup(self.clean)
        (APP / 'native').mkdir(parents=True)
        self.known, self.other = APP / 'native/known.qml', APP / 'native/other.qml'
        self.known.write_bytes(STOCK); self.other.write_bytes(OTHER)
        ADDONS.mkdir(parents=True, exist_ok=True); STATE.parent.mkdir(parents=True, exist_ok=True)
        installer = Path('/var/rootdata/test-installer'); installer.write_text(INSTALLER); installer.chmod(0o755)
        self.mode = Path('/var/rootdata/test-installer-mode')
        self.input = Path('/var/rootdata/test-input'); self.input.mkdir()
        self.addon = ADDONS / ID

    def clean(self):
        for path in (APP, ADDONS / ID, STATE, Path('/var/rootdata/test-input')):
            shutil.rmtree(path, ignore_errors=True)
        for path in ('/var/rootdata/test-installer', '/var/rootdata/test-installer-mode'):
            Path(path).unlink(missing_ok=True)

    def recipe(self, desired='0x32'):
        return (f'{self.known}\n0x{STOCK.index(b"1"):x}: 0x31 {desired}\n'
                f'{self.other}\n0x0: 0x73 0x53\n')

    def install(self, version, desired='0x32', bar=False, expected=0):
        archive = self.input / 'community.zip'
        with zipfile.ZipFile(archive, 'w') as payload:
            payload.writestr('MANIFEST', f'Package-Id: {ID}\nPackage-Version: {version}\n')
            payload.writestr('data/links', f'ln:note.txt:{APP}/native/added.txt\n')
            payload.writestr('data/patch', self.recipe(desired))
            payload.writestr('data/note.txt', 'payload ' + version)
            if bar:
                original = self.input / 'pkg.bar'
                with zipfile.ZipFile(original, 'w') as application:
                    application.writestr('native/known.qml', STOCK); application.writestr('native/other.qml', OTHER)
                payload.write(original, 'pkg.bar')
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        return self.worker('--install-community', str(self.input), ID, version, digest, expected=expected)

    def worker(self, *arguments, expected=0):
        result = subprocess.run([WORKER, *arguments], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result.stdout

    def status(self):
        return self.worker('--status-community', ID).split()[-1]

    def snapshot(self):
        return {str(path): (path.stat().st_ino, path.stat().st_mtime_ns, path.read_bytes())
                for path in self.addon.rglob('*') if path.is_file()}

    def uninstall(self):
        plan = self.worker('--plan-remove-community', ID)
        approval = [line.split()[1] for line in plan.splitlines() if line.startswith('BCM_RESTORE_PLAN ')][0]
        return plan, self.worker('--uninstall-community', ID, approval)

    def assertPatched(self, value=b'2'):
        self.assertEqual(self.known.read_bytes(), STOCK.replace(b'1', value))
        self.assertEqual(self.other.read_bytes(), b'S' + OTHER[1:])

    def test_repeated_install_leaves_every_file_untouched(self):
        self.install('1.0.0.0')
        before = self.snapshot()
        for _ in range(4):
            self.assertIn('BCM_COMMUNITY_CURRENT', self.install('1.0.0.0'))
        self.assertEqual(self.snapshot(), before)
        self.assertEqual([path.name for path in STATE.glob('previous-*')], [])
        self.assertPatched()

    def test_update_patches_the_original_and_keeps_device_state(self):
        self.install('1.0.0.0')
        private = self.addon / 'init/private'; private.mkdir(parents=True); (private / 'device.json').write_text('{}')
        for number in range(1, 5):
            desired = 0x32 + number
            self.assertNotIn('CURRENT', self.install(f'1.0.0.{number}', hex(desired)))
            self.assertPatched(bytes([desired]))
            self.assertEqual(self.status(), f'1.0.0.{number}')
            self.assertEqual((private / 'device.json').read_text(), '{}')
        self.assertEqual(len(list(STATE.glob('previous-*'))), 1)
        self.assertIn('newer version', self.install('1.0.0.1', expected=1))

    def test_damaged_output_outside_the_recipe_is_found_and_repaired(self):
        self.install('1.0.0.0', bar=True)
        output = self.addon / 'data/known.qml'
        output.write_bytes(output.read_bytes().replace(b'Stock', b'Stuck'))
        self.assertEqual(self.status(), '!r')
        self.assertIn('Repair it first', self.worker('--plan-remove-community', ID, expected=1))
        # Without the original application the damaged file cannot be rebuilt.
        before = self.snapshot()
        self.assertIn('previous version was put back', self.install('1.0.0.0', expected=1))
        self.assertEqual(self.snapshot(), before)
        self.install('1.0.0.0', bar=True)
        self.assertEqual(self.status(), '1.0.0.0')
        self.assertPatched()

    def test_missing_mapping_and_payload_are_repaired(self):
        self.install('1.0.0.0')
        self.known.unlink(); self.known.write_bytes(b'replaced by something else')
        (self.addon / 'data/note.txt').unlink()
        self.assertEqual(self.status(), '!r')
        self.install('1.0.0.0')
        self.assertPatched()
        self.assertTrue((self.addon / 'data/note.txt').is_file())

    def test_private_folder_hides_mapped_files_from_apps_and_is_repaired(self):
        self.install('1.0.0.0')
        self.assertEqual([path.stat().st_mode & 0o777 for path in (self.addon, self.addon / 'data')], [0o755, 0o755])
        self.addon.chmod(0o700)
        self.assertEqual(self.status(), '!r')
        self.install('1.0.0.0')
        self.assertEqual(self.addon.stat().st_mode & 0o777, 0o755)

    def test_failed_update_puts_the_previous_version_back(self):
        self.install('1.0.0.0')
        before = self.snapshot()
        for mode in ('fail', 'partial'):
            self.mode.write_text(mode)
            self.assertIn('previous version was put back', self.install('1.0.0.1', '0x39', expected=1))
            self.assertEqual(self.snapshot(), before)
            self.assertEqual(self.status(), '1.0.0.0')
            self.assertPatched()
            self.assertFalse((STATE / 'restore-pending').exists())
        self.mode.unlink()
        self.install('1.0.0.1', '0x39')
        self.assertPatched(b'9')

    def test_system_alias_survives_update_rollback_and_uninstall(self):
        alias = APP / 'native/alias'
        alias.symlink_to(self.known)
        self.install('1.0.0.0')
        output = str(self.addon / 'data/known.qml')
        self.assertEqual(os.readlink(alias), output)
        self.install('1.0.0.1')
        self.assertEqual(os.readlink(alias), output)
        self.mode.write_text('partial')
        self.install('1.0.0.2', expected=1)
        self.assertEqual((os.readlink(alias), self.status()), (output, '1.0.0.1'))
        self.uninstall()
        self.assertEqual(os.readlink(alias), str(self.known))
        self.assertEqual(alias.read_bytes(), STOCK)

    def test_interrupted_update_recovers_the_previous_version(self):
        self.install('1.0.0.0')
        before = self.snapshot()
        backup = f'previous-{ID}-1-2'
        journal = f'BCM-REPLACE-1 {ID} {backup}\n' + ''.join(
            f'{path} {self.addon}/data/{path.name}\n' for path in (self.known, self.other))
        self.addon.rename(STATE / backup)
        self.known.unlink()
        (STATE / 'restore-pending').write_text(journal)
        self.assertIn('BCM_COMMUNITY_RESTORE_PENDING', self.worker('--status-community', ID))
        self.worker('--recover-community-restore')
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(self.status(), '1.0.0.0')

    def test_uninstall_restores_originals_and_allows_reinstall(self):
        for _ in range(3):
            self.install('1.0.0.0')
            plan, output = self.uninstall()
            self.assertIn(f'BCM_RESTORE_PATH {self.known}', plan)
            self.assertIn(f'BCM_COMMUNITY_REMOVED {ID}', output)
            self.assertFalse(self.addon.exists())
            self.assertFalse(self.known.is_symlink())
            self.assertFalse(os.path.lexists(APP / 'native/added.txt'))
            self.assertEqual((self.known.read_bytes(), self.other.read_bytes()), (STOCK, OTHER))
            self.assertEqual(self.status(), '-')


if __name__ == '__main__':
    unittest.main()
