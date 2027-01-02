"""Read-only root inventory and plan tests in an isolated Docker filesystem."""
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
WORKER = os.environ.get('BCM_WORKER_FIXTURE')


def known_release(name, version):
    sys.path.insert(0, str(ROOT / 'scripts'))
    import patch_releases as patches
    return patches.fetch(next(r for r in patches.releases() if (r['id'], r['version']) == (name, version)))


ISOLATED = bool(WORKER and os.environ.get('BCM_ISOLATED_ROOT_TESTS') == '1' and Path('/.dockerenv').is_file() and os.geteuid() == 0)


@unittest.skipUnless(ISOLATED, 'Root inventory fixtures require the isolated Docker test flag')
class BcmInventoryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.keys = tempfile.TemporaryDirectory(prefix='bcm-inventory-')
        cls.key = Path(cls.keys.name) / 'signer.pem'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048', '-out', str(cls.key)], check=True, capture_output=True)
        subprocess.run(['openssl', 'pkey', '-in', str(cls.key), '-pubout', '-out', str(Path(WORKER).parent / 'config/release-key.pem')], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls): cls.keys.cleanup()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='bcm-status-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.addon = Path('/var/addons/bcm-status-test')
        self.state = Path('/var/rootdata/bcm-manager')
        # These exact test paths are only created inside the isolated container.
        self.assertFalse(self.addon.exists()); self.assertFalse(self.state.exists())
        self.addCleanup(lambda: shutil.rmtree(self.addon, ignore_errors=True))
        self.addCleanup(lambda: shutil.rmtree(self.state, ignore_errors=True))
        self.old = b'previous runtime'
        self.current = b'current runtime'

    def proof(self, content, package_id='bcm-status-test', filename='runtime'):
        file = self.root / 'crc-input'; file.write_bytes(content)
        crc, size = subprocess.check_output(['cksum', str(file)], text=True).split()[:2]
        return f'f:/var/addons/{package_id}/data/{filename}:{crc}:{size}'

    def test_community_status_requires_patched_bytes_and_live_mapping(self):
        data = self.addon / 'data'
        data.mkdir(parents=True)
        (self.addon / 'MANIFEST').write_text('Package-Id: bcm-status-test\nPackage-Version: 2.0.0\n')
        target = self.root / 'runtime'
        output = data / 'runtime'
        (data / 'patch').write_text(f'{target}\n0x0: 0x41 0x42\n')
        (data / 'links').write_text(f'ln:runtime:{target}\n')

        def status():
            return subprocess.check_output([WORKER, '--status-community', self.addon.name], text=True).strip()

        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS bcm-status-test !r')
        output.write_bytes(b'A')
        target.symlink_to(output)
        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS bcm-status-test !r')
        output.write_bytes(b'B')
        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS bcm-status-test 2.0.0')
        target.unlink()
        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS bcm-status-test !r')

    def test_community_status_names_a_known_release_without_recorded_version(self):
        addon = Path('/var/addons/uds_register')
        self.assertFalse(addon.exists())
        self.addCleanup(lambda: shutil.rmtree(addon, ignore_errors=True))
        with zipfile.ZipFile(known_release('uds-register', '2026.12.25.0')) as archive:
            names = [name for name in archive.namelist() if name.startswith(('init/', 'data/')) and not name.endswith('/')]
            for name in names:
                (addon / name).parent.mkdir(parents=True, exist_ok=True)
                (addon / name).write_bytes(archive.read(name))
        (addon / 'MANIFEST').write_text('Package-Id: uds_register\nPackage-Type: data\n')

        def status():
            return subprocess.check_output([WORKER, '--status-community', addon.name], text=True).strip()

        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS uds_register 2026.12.25.0')
        changed = next(addon / name for name in names if (addon / name).stat().st_size and not name.endswith('/links'))
        original = changed.read_bytes()
        changed.write_bytes(original + b'x')
        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS uds_register unknown')
        changed.unlink()
        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS uds_register unknown')
        changed.write_bytes(original)
        (addon / 'MANIFEST').write_text('Package-Id: uds_register\nPackage-Version: 9.9.9.9\n')
        self.assertEqual(status(), 'BCM_COMMUNITY_STATUS uds_register 9.9.9.9')

    def test_community_status_accepts_pps_attribute_reordering(self):
        data = self.addon / 'data'
        data.mkdir(parents=True)
        (self.addon / 'MANIFEST').write_text('Package-Id: bcm-status-test\nPackage-Version: 2.0.0\n')
        target = Path('/pps/bcm-status-test/metars')
        target.parent.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, target.parent)
        (data / 'metars').write_text('@metars\nservice_enabled:b:true\nrequest_radius:n:100\n')
        (data / 'links').write_text(f'cp:metars:{target}\n')
        target.write_text('@metars\nrequest_radius:n:100\nservice_enabled:b:true\n')
        command = [WORKER, '--status-community', self.addon.name]
        self.assertIn('bcm-status-test 2.0.0', subprocess.check_output(command, text=True))
        target.write_text('@metars\nrequest_radius:n:100\nservice_enabled:b:false\n')
        self.assertIn('bcm-status-test !', subprocess.check_output(command, text=True))

    def test_community_install_blocks_missing_prerequisite_before_staging(self):
        self.installer_for_plan()
        status = subprocess.check_output([WORKER, '--status-community', 'neo-bridge'], text=True)
        self.assertIn('BCM_COMMUNITY_STATUS neo-bridge -', status)
        result = self.run_worker('--install-community', self.addon.name, '2.0.0', 'a' * 64, 'neo-bridge')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('requires a configured Neo Bridge', result.stdout)
        self.assertFalse(self.addon.exists())
        self.assertEqual(list(self.state.glob('community-*')), [])

    def test_removed_community_addon_with_dangling_mapping_requires_recovery(self):
        target = self.root / 'runtime'
        original_overlay = self.addon / 'data' / 'runtime'
        backup = self.state / ('removed-' + self.addon.name + '-123')
        (backup / 'data').mkdir(parents=True)
        (backup / 'data' / 'links').write_text(f'ln:runtime:{target}\n')
        target.symlink_to(original_overlay)
        command = [WORKER, '--status-community', self.addon.name]
        self.assertIn('bcm-status-test !', subprocess.check_output(command, text=True))
        target.unlink()
        self.assertIn('bcm-status-test -', subprocess.check_output(command, text=True))

    def test_removed_community_addon_with_copied_carrier_settings_needs_recovery(self):
        target = Path('/pps/services/carrier_config/bcm-status-test/metars')
        target.parent.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, target.parent)
        backup = self.state / ('removed-' + self.addon.name + '-123') / 'data'
        backup.mkdir(parents=True)
        (backup / 'links').write_text(f'cp:metars:{target}\n')
        (backup / 'metars').write_text('@metars\nservice_enabled:b:true\nserver_url::https://example.test\n')
        target.write_text('@metars\nserver_url::https://example.test\nservice_enabled:b:true\n')
        command = [WORKER, '--status-community', self.addon.name]
        self.assertIn('bcm-status-test !', subprocess.check_output(command, text=True))
        target.write_text('@metars\nservice_enabled:b:false\n')
        self.assertIn('bcm-status-test -', subprocess.check_output(command, text=True))

    def test_removal_plan_requires_original_record_and_unchanged_owned_mapping(self):
        target = Path('/apps/sys.bcm-restore-test/native/runtime')
        target.parent.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, target.parent.parent)
        data = self.addon / 'data'
        data.mkdir(parents=True)
        (self.addon / 'MANIFEST').write_text('Package-Id: bcm-status-test\nPackage-Version: 2.0.0\n')
        output = data / 'runtime'
        output.write_bytes(b'patched')
        target.symlink_to(output)
        (data / 'links').write_text(f'ln:runtime:{target}\n')
        command = [WORKER, '--plan-remove-community', self.addon.name]

        def plan():
            return subprocess.run(command, capture_output=True, text=True, timeout=10)

        self.assertIn('original-file record is missing', plan().stdout)
        record = self.state / 'restore-originals' / self.addon.name
        record.parent.mkdir(parents=True)
        stock = hashlib.sha256(b'original').hexdigest()
        record.write_text(f'BCM-RESTORE-1 {self.addon.name} 2.0.0\n{target} {output} {stock} 0 0 420\n')
        result = plan()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn(f'BCM_RESTORE_PATH {target}', result.stdout)
        self.assertIn(f'BCM_RESTORE_PLAN {hashlib.sha256(record.read_bytes()).hexdigest()}', result.stdout)
        self.assertEqual(target.readlink(), output)
        dependent = self.addon.parent / 'bcm-restore-dependent'
        dependent.mkdir()
        self.addCleanup(shutil.rmtree, dependent)
        (dependent / 'MANIFEST').write_text('Package-Id: bcm-restore-dependent\n')
        dependencies = self.state / 'community-dependencies'
        dependencies.mkdir()
        dependency_record = dependencies / dependent.name
        dependency_record.write_text(self.addon.name)
        self.assertIn('Another installed package requires', plan().stdout)
        dependency_record.unlink()
        target.unlink()
        target.write_bytes(b'unrelated file')
        self.assertIn('Live mapping changed', plan().stdout)
        self.assertEqual(target.read_bytes(), b'unrelated file')

    def test_interrupted_archived_restore_rechecks_original_before_clearing_journal(self):
        target = Path('/apps/sys.bcm-restore-test/native/runtime')
        target.parent.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, target.parent.parent)
        target.write_bytes(b'changed')
        target.chmod(0o644)
        archive = 'removed-bcm-status-test-123-456'
        self.state.mkdir(parents=True, mode=0o700)
        (self.state / archive).mkdir()
        (self.state / archive / 'MANIFEST').write_text('Package-Id: bcm-status-test\n')
        journal = self.state / 'restore-pending'
        stock = hashlib.sha256(b'original').hexdigest()
        output = self.addon / 'data' / 'runtime'
        journal.write_text(f'{archive}\n1\nBCM-RESTORE-1 {self.addon.name} 2.0.0\n{target} {output} {stock} 0 0 420\n')
        command = [WORKER, '--recover-community-restore']
        result = subprocess.run(command, capture_output=True, text=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(journal.exists())
        target.write_bytes(b'original')
        result = subprocess.run(command, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertFalse(journal.exists())

    def sign_catalog(self, packages, *, schema=1):
        payload = json.dumps(dict(schema=schema, version='2026.10.30', sequence=2, issued=int(time.time()) - 1,
                                  expires=int(time.time()) + 3600, notes='Fixture', packages=packages)).encode()
        message, signature = self.root / 'payload', self.root / 'signature'; message.write_bytes(payload)
        subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(self.key), '-out', str(signature), str(message)], check=True, capture_output=True)
        (self.root / 'catalog.json').write_text(json.dumps(dict(schema=1, payload=base64.b64encode(payload).decode(),
                                                              signature=base64.b64encode(signature.read_bytes()).decode())))
        return hashlib.sha256(payload).hexdigest()

    def status(self, required_addons=None, version='2.0.0'):
        package = dict(name='weather', id='bcm-status-test', title='Weather', version=version,
                       size=100, sha256='a' * 64, url='https://bcm.blackcurrant.cloud/packages/weather.zip',
                       verify=self.proof(self.current), requires=[], required_addons=required_addons or [])
        self.sign_catalog([package])
        return subprocess.run([WORKER, '--status', str(self.root)], capture_output=True, text=True)

    def plan_package(self, name='weather', package_id='bcm-status-test', requires=(), *, alias=None, source=None):
        archive = self.root / f'{name}.zip'
        proof = self.proof(self.current, package_id)
        with zipfile.ZipFile(archive, 'w') as payload:
            payload.writestr('MANIFEST', f'Package-Id: {package_id}\nPackage-Type: data\n')
            payload.writestr('data/runtime', self.current)
            if alias is not None:
                payload.writestr('data/links', f'ln:runtime:{alias}\n')
                proof += f' l:{alias}:/var/addons/{package_id}/data/runtime'
            if source is not None:
                recipe = f'!{source}\n0x00: 0x70 0x50\n'.encode()
                payload.writestr('data/patch', recipe)
                proof += ' ' + self.proof(recipe, package_id, 'patch')
                proof += ' ' + self.proof(b'Previous runtime', package_id, source.name)
        return dict(name=name, id=package_id, title=name.title(), version='2.0.0',
                    size=archive.stat().st_size, sha256=hashlib.sha256(archive.read_bytes()).hexdigest(),
                    url=f'https://bcm.blackcurrant.cloud/packages/{name}.zip',
                    verify=proof, requires=list(requires), required_addons=[])

    def installer_for_plan(self):
        installer = Path('/var/rootdata/installer')
        self.assertFalse(installer.exists())
        installer.parent.mkdir(parents=True, exist_ok=True)
        self.addCleanup(installer.unlink, missing_ok=True)
        shutil.copyfile(ROOT / 'src/patcher/patchdata/var/rootdata/installer', installer)
        installer.chmod(0o600)  # Preflight checks its hash. Fixtures must never run it.

    def run_worker(self, mode, *arguments):
        return subprocess.run([WORKER, mode, str(self.root), *arguments],
                              capture_output=True, text=True, timeout=30)

    def approved_plan(self, *selection):
        result = self.run_worker('--plan', *selection)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = result.stdout.splitlines()
        approvals = [line for line in lines if line.startswith('BCM_PLAN_OK ')]
        self.assertEqual(len(approvals), 1, lines)
        approval = re.fullmatch(r'BCM_PLAN_OK ([0-9a-f]{64})', approvals[0])
        self.assertIsNotNone(approval, approvals)
        return [line for line in lines if line.startswith('BCM_PLAN ')], approval[1]

    def assert_no_install_state(self):
        self.assertFalse((self.state / 'pending').exists())
        self.assertFalse((self.state / 'checkpoint').exists())
        self.assertEqual(list((self.state / 'packages').glob('*')), [])
        self.assertEqual(list(self.state.glob('release-*')), [])

    def firmware_source(self, name='bcm-source-fixture.so'):
        source = Path('/usr/lib') / name
        with source.open('xb') as fixture:
            self.addCleanup(source.unlink, missing_ok=True)
            fixture.write(self.old)
        return source

    def assert_source_check_rejected(self, *arguments):
        result = self.run_worker(*arguments)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('BCM_ERROR ', result.stdout)
        self.assertNotIn('BCM_PLAN_OK ', result.stdout)
        self.assertNotIn('BCM_SUCCESS ', result.stdout)
        self.assertFalse(self.addon.exists())
        self.assert_no_install_state()
        return result.stdout

    def stage_interrupted_release(self, *, commit_ready=True, checkpoint_exists=False):
        digest = self.sign_catalog([self.plan_package()])
        transaction = self.state / 'release-2-123-456'
        self.state.mkdir(mode=0o700, parents=True)
        transaction.mkdir(mode=0o700)
        shutil.copyfile(self.root / 'catalog.json', transaction / 'catalog.json')
        (self.state / 'pending').write_text(f'{transaction}\n')
        if commit_ready:
            (transaction / 'commit-ready').write_text(f'{digest} weather\n')
        if checkpoint_exists:
            (self.state / 'checkpoint').write_text(f'2 {digest}\n')
        return transaction, digest

    def run_recovery(self):
        return subprocess.run([WORKER, '--recover'], capture_output=True, text=True, timeout=30)

    def foreign_addon_target(self):
        addon = Path('/var/addons/bcm-alias-existing-test')
        self.assertFalse(addon.exists())
        self.addCleanup(lambda: shutil.rmtree(addon, ignore_errors=True))
        target = addon / 'data/runtime'
        target.parent.mkdir(parents=True)
        target.write_bytes(self.old)
        return target

    def installed(self, content):
        (self.addon / 'data').mkdir(parents=True); (self.addon / 'data/runtime').write_bytes(content)

    def record(self):
        (self.state / 'packages').mkdir(parents=True)
        (self.state / 'packages/weather').write_text('BCM-PACKAGE-1 weather bcm-status-test 1.0.0 ' + 'b' * 64 + '\n' + self.proof(self.old) + '\n')

    def test_absent_and_required_setup_are_explicit(self):
        result = self.status(['neo-bridge'])
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn('BCM_PACKAGE weather absent - neo-bridge', result.stdout)
        self.assertFalse(self.state.exists())

    def test_current_bytes_infer_signed_available_version(self):
        self.installed(self.current); result = self.status()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('BCM_PACKAGE weather installed 2.0.0 -', result.stdout)
        self.assertFalse(self.state.exists())

    def test_build_number_is_preserved_in_verified_inventory(self):
        self.installed(self.current)
        result = self.status(version='2026.10.31.12')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('BCM_PACKAGE weather installed 2026.10.31.12 -', result.stdout)

    def test_old_version_is_only_shown_after_its_files_are_verified(self):
        self.installed(self.old); self.record(); result = self.status()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('BCM_PACKAGE weather different 1.0.0 -', result.stdout)
        (self.addon / 'data/runtime').write_bytes(b'modified after installation')
        result = self.status()
        self.assertIn('BCM_PACKAGE weather different - -', result.stdout)

    def test_unknown_version_is_not_invented_and_pending_install_blocks_actions(self):
        self.installed(self.old); self.state.mkdir(parents=True); (self.state / 'pending').write_text('fixture interruption')
        result = self.status()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('BCM_PACKAGE weather different - -', result.stdout)
        self.assertIn('BCM_STATUS_BLOCKED recovery', result.stdout)

    def test_old_catalog_cannot_offer_an_installed_package_downgrade(self):
        self.state.mkdir(parents=True)
        (self.state / 'checkpoint').write_text('3 ' + 'c' * 64 + '\n')
        result = self.status()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('older or conflicting release', result.stdout)

    def test_plan_reports_dependency_order_and_leaves_installed_bytes_untouched(self):
        self.installer_for_plan()
        dependent_id = 'bcm-plan-dependent-test'
        dependent = Path('/var/addons') / dependent_id
        self.assertFalse(dependent.exists())
        self.installed(self.current)
        self.sign_catalog([self.plan_package(), self.plan_package('dependent', dependent_id, ['weather'])])
        rows, approval = self.approved_plan('dependent')
        self.assertEqual(rows, ['BCM_PLAN weather keep', 'BCM_PLAN dependent install'])
        self.assertEqual(self.approved_plan('dependent'), (rows, approval))
        self.assertEqual((self.addon / 'data/runtime').read_bytes(), self.current)
        self.assertFalse(dependent.exists())
        self.assert_no_install_state()

    def test_install_requires_current_approval_before_any_mutation(self):
        self.installer_for_plan()
        self.sign_catalog([self.plan_package()])
        self.installed(self.current)
        rows, previous_approval = self.approved_plan('weather')
        self.assertEqual(rows, ['BCM_PLAN weather keep'])
        for arguments in [(), ('weather',)]:
            result = self.run_worker('--install', *arguments)
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn('BCM_ERROR ', result.stdout)
            self.assert_no_install_state()
        (self.addon / 'data/runtime').write_bytes(self.old)
        rows, new_approval = self.approved_plan('weather')
        self.assertEqual(rows, ['BCM_PLAN weather update'])
        self.assertNotEqual(previous_approval, new_approval)
        result = self.run_worker('--install', previous_approval, 'weather')
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('The update plan changed', result.stdout)
        self.assertEqual((self.addon / 'data/runtime').read_bytes(), self.old)
        self.assert_no_install_state()

    def test_install_rejects_approval_for_another_selection(self):
        self.installer_for_plan()
        second_id = 'bcm-plan-second-test'
        self.sign_catalog([self.plan_package(), self.plan_package('second', second_id)])
        _, weather_approval = self.approved_plan('weather')
        result = self.run_worker('--install', weather_approval, 'second')
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('The update plan changed', result.stdout)
        self.assertFalse(self.addon.exists())
        self.assertFalse((Path('/var/addons') / second_id).exists())
        self.assert_no_install_state()

    def test_approved_keep_only_apply_is_idempotent(self):
        self.installer_for_plan()
        digest = self.sign_catalog([self.plan_package()])
        self.installed(self.current)
        for _ in range(2):
            rows, approval = self.approved_plan('weather')
            self.assertEqual(rows, ['BCM_PLAN weather keep'])
            result = self.run_worker('--install', approval, 'weather')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('BCM_SUCCESS 2', result.stdout.splitlines())
            self.assertFalse((self.state / 'pending').exists())
            self.assertEqual((self.state / 'checkpoint').read_text(), f'2 {digest}\n')
            self.assertEqual((self.addon / 'data/runtime').read_bytes(), self.current)
        ready_markers = [marker.read_text() for marker in self.state.glob('release-*/commit-ready')]
        self.assertEqual(ready_markers, [f'{digest} weather\n'] * 2)

    def test_plan_rejects_signed_catalog_with_tampered_zip(self):
        self.installer_for_plan()
        self.sign_catalog([self.plan_package()])
        archive = self.root / 'weather.zip'
        original = archive.read_bytes()
        archive.write_bytes(bytes([original[0] ^ 1]) + original[1:])
        result = self.run_worker('--plan', 'weather')
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('Package checksum mismatch', result.stdout)
        self.assertNotIn('BCM_PLAN_OK ', result.stdout)
        self.assertFalse(self.addon.exists())
        self.assert_no_install_state()

    def test_plan_accepts_exact_signed_firmware_source_bytes(self):
        self.installer_for_plan()
        source = self.firmware_source()
        package = self.plan_package(source=source)
        package['required_sources'] = {str(source): hashlib.sha256(self.old).hexdigest()}
        self.sign_catalog([package], schema=2)

        rows, _ = self.approved_plan('weather')

        self.assertEqual(rows, ['BCM_PLAN weather install'])
        self.assertEqual(source.read_bytes(), self.old)
        self.assertFalse(self.addon.exists())
        self.assert_no_install_state()

    def test_plan_accepts_verified_unchanged_recipe_outputs_without_stock_source(self):
        self.installer_for_plan()
        source = self.firmware_source()
        package = self.plan_package(source=source)
        package['required_sources'] = {str(source): hashlib.sha256(self.old).hexdigest()}
        self.sign_catalog([package], schema=2)
        self.installed(self.current)
        with zipfile.ZipFile(self.root / 'weather.zip') as archive:
            (self.addon / 'data/patch').write_bytes(archive.read('data/patch'))
        generated = self.addon / 'data' / source.name
        generated.write_bytes(b'Previous runtime')
        source.unlink()

        rows, _ = self.approved_plan('weather')
        self.assertEqual(rows, ['BCM_PLAN weather keep'])
        (self.addon / 'data/runtime').write_bytes(self.old)
        rows, _ = self.approved_plan('weather')
        self.assertEqual(rows, ['BCM_PLAN weather update'])
        self.assertEqual(generated.read_bytes(), b'Previous runtime')
        self.assertFalse(source.exists())
        self.assert_no_install_state()

    def test_plan_and_approved_apply_reject_changed_or_missing_firmware_source(self):
        self.installer_for_plan()
        source = self.firmware_source()
        package = self.plan_package(source=source)
        package['required_sources'] = {str(source): hashlib.sha256(self.old).hexdigest()}
        self.sign_catalog([package], schema=2)
        _, approval = self.approved_plan('weather')

        for content in (b'previous bottle!', None):
            with self.subTest(content=content):
                if content is None:
                    source.unlink()
                else:
                    self.assertEqual(len(content), len(self.old))
                    source.write_bytes(content)
                self.assertIn(str(source), self.assert_source_check_rejected('--plan', 'weather'))
                self.assertIn(str(source), self.assert_source_check_rejected('--install', approval, 'weather'))
                if content is None:
                    self.assertFalse(source.exists())
                else:
                    self.assertEqual(source.read_bytes(), content)

    def test_schema_one_rejects_signed_required_sources(self):
        self.installer_for_plan()
        source = self.firmware_source()
        package = self.plan_package(source=source)
        package['required_sources'] = {str(source): hashlib.sha256(self.old).hexdigest()}
        self.sign_catalog([package])

        self.assert_source_check_rejected('--plan', 'weather')

    def test_plan_rejects_firmware_source_outside_allowed_roots(self):
        self.installer_for_plan()
        source = self.root / 'bcm-source-fixture.so'
        source.write_bytes(self.old)
        package = self.plan_package(source=source)
        package['required_sources'] = {str(source): hashlib.sha256(self.old).hexdigest()}
        self.sign_catalog([package], schema=2)

        self.assert_source_check_rejected('--plan', 'weather')
        self.assertEqual(source.read_bytes(), self.old)

    def test_plan_rejects_firmware_source_symlink_that_leaves_allowed_roots(self):
        self.installer_for_plan()
        source = self.firmware_source()
        target = self.root / 'stock-runtime'
        source.rename(target)
        source.symlink_to(target)
        package = self.plan_package(source=source)
        package['required_sources'] = {str(source): hashlib.sha256(self.old).hexdigest()}
        self.sign_catalog([package], schema=2)

        result = self.assert_source_check_rejected('--plan', 'weather')

        self.assertIn(f'Required stock firmware source is missing or unsupported for weather: {source}', result)
        self.assertEqual(source.readlink(), target)
        self.assertEqual(target.read_bytes(), self.old)

    def test_plan_rejects_missing_or_extra_signed_firmware_source_keys(self):
        self.installer_for_plan()
        source = self.firmware_source()
        package = self.plan_package(source=source)
        digest = hashlib.sha256(self.old).hexdigest()
        extra = self.firmware_source('bcm-unreferenced-source-fixture.so')

        for sources in (None, {}, {str(extra): digest}, {str(source): digest, str(extra): digest}):
            with self.subTest(sources=sources):
                if sources is not None:
                    package['required_sources'] = sources
                self.sign_catalog([package], schema=2)
                self.assert_source_check_rejected('--plan', 'weather')
                self.assertEqual(source.read_bytes(), self.old)
                self.assertEqual(extra.read_bytes(), self.old)

    def test_plan_rejects_overlap_between_selected_addon_aliases(self):
        self.installer_for_plan()
        destination = self.root / 'namespace'
        child = destination / 'runtime'
        second_id = 'bcm-alias-second-test'
        for first, second in [(destination, destination), (destination, child), (child, destination)]:
            with self.subTest(first=first, second=second):
                self.sign_catalog([
                    self.plan_package(alias=first),
                    self.plan_package('second', second_id, ['weather'], alias=second),
                ])
                result = self.run_worker('--plan', 'second')
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn(str(destination), result.stdout)
                self.assertNotIn('BCM_PLAN_OK ', result.stdout)
                self.assertFalse(destination.exists())
                self.assertFalse(self.addon.exists())
                self.assertFalse((Path('/var/addons') / second_id).exists())
                self.assert_no_install_state()

    def test_plan_preserves_live_alias_owned_by_another_addon(self):
        self.installer_for_plan()
        target = self.foreign_addon_target()
        destination = self.root / 'runtime-link'
        destination.symlink_to(target)
        self.sign_catalog([self.plan_package(alias=destination)])
        result = self.run_worker('--plan', 'weather')
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(str(destination), result.stdout)
        self.assertNotIn('BCM_PLAN_OK ', result.stdout)
        self.assertEqual(destination.readlink(), target)
        self.assertEqual(target.read_bytes(), self.old)
        self.assertFalse(self.addon.exists())
        self.assert_no_install_state()

    def test_approved_apply_rejects_foreign_alias_created_after_review(self):
        self.installer_for_plan()
        destination = self.root / 'runtime-link'
        self.sign_catalog([self.plan_package(alias=destination)])
        rows, approval = self.approved_plan('weather')
        self.assertEqual(rows, ['BCM_PLAN weather install'])
        target = self.foreign_addon_target()
        destination.symlink_to(target)
        result = self.run_worker('--install', approval, 'weather')
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(str(destination), result.stdout)
        self.assertNotIn('BCM_SUCCESS ', result.stdout)
        self.assertEqual(destination.readlink(), target)
        self.assertEqual(target.read_bytes(), self.old)
        self.assertFalse(self.addon.exists())
        self.assert_no_install_state()

    def test_plan_accepts_existing_alias_owned_by_same_addon(self):
        self.installer_for_plan()
        self.installed(self.old)
        target = self.addon / 'data/runtime'
        destination = self.root / 'runtime-link'
        destination.symlink_to(target)
        self.sign_catalog([self.plan_package(alias=destination)])
        rows, _ = self.approved_plan('weather')
        self.assertEqual(rows, ['BCM_PLAN weather update'])
        self.assertEqual(destination.readlink(), target)
        self.assertEqual(target.read_bytes(), self.old)
        self.assert_no_install_state()

    def test_plan_accepts_stock_file_and_stock_symlink_as_alias_destinations(self):
        self.installer_for_plan()
        stock = self.root / 'stock-runtime'
        stock.write_bytes(self.old)
        stock_link = self.root / 'stock-runtime-link'
        stock_link.symlink_to(stock)
        for destination in [stock, stock_link]:
            with self.subTest(destination=destination):
                self.sign_catalog([self.plan_package(alias=destination)])
                rows, _ = self.approved_plan('weather')
                self.assertEqual(rows, ['BCM_PLAN weather install'])
                self.assertEqual(stock.read_bytes(), self.old)
                self.assertEqual(stock_link.readlink(), stock)
                self.assertFalse(self.addon.exists())
                self.assert_no_install_state()

    def assert_recovers_verified_completion(self, checkpoint_exists):
        self.installed(self.current)
        transaction, digest = self.stage_interrupted_release(checkpoint_exists=checkpoint_exists)
        result = self.run_worker('--status')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('BCM_STATUS_CAN_RECOVER', result.stdout.splitlines())
        result = self.run_recovery()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('BCM_RECOVERY_OK', result.stdout.splitlines())
        self.assertEqual((self.state / 'checkpoint').read_text(), f'2 {digest}\n')
        self.assertFalse((self.state / 'pending').exists())
        self.assertTrue((transaction / 'commit-ready').is_file())
        self.assertEqual((self.addon / 'data/runtime').read_bytes(), self.current)
        result = self.run_worker('--status')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertNotIn('BCM_STATUS_CAN_RECOVER', result.stdout)
        self.assertNotIn('BCM_STATUS_BLOCKED', result.stdout)

    def test_recovers_verified_completion_before_checkpoint(self):
        self.assert_recovers_verified_completion(checkpoint_exists=False)

    def test_recovers_verified_completion_after_identical_checkpoint(self):
        self.assert_recovers_verified_completion(checkpoint_exists=True)

    def test_recovery_preserves_pending_when_installed_proof_fails(self):
        self.installed(self.old)
        transaction, _ = self.stage_interrupted_release()
        result = self.run_recovery()
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('PC recovery is required', result.stdout)
        self.assertEqual((self.state / 'pending').read_text(), f'{transaction}\n')
        self.assertFalse((self.state / 'checkpoint').exists())
        self.assertEqual((self.addon / 'data/runtime').read_bytes(), self.old)

    def test_recovery_preserves_pending_before_verified_completion(self):
        self.installed(self.current)
        transaction, _ = self.stage_interrupted_release(commit_ready=False)
        result = self.run_worker('--status')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('BCM_STATUS_BLOCKED recovery', result.stdout.splitlines())
        self.assertNotIn('BCM_STATUS_CAN_RECOVER', result.stdout)
        result = self.run_recovery()
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('PC recovery is required', result.stdout)
        self.assertEqual((self.state / 'pending').read_text(), f'{transaction}\n')
        self.assertFalse((self.state / 'checkpoint').exists())
        self.assertEqual((self.addon / 'data/runtime').read_bytes(), self.current)
