"""Build receipt and handset deployment failure boundaries."""
import base64
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def module(name, filename):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'scripts' / filename)
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


verify = module('bcm_build_verify', 'verify-bcm-build.py')
make_self_setup = module('bcm_self_setup', 'make-bcm-self-bootstrap.py')


def fixture(directory, package_name=verify.APP_PACKAGE_NAME):
    version = '1.1.0.15'
    elf = b'\x7fELF\x01\x01' + bytes(12) + struct.pack('<H', 40)
    files = {'native/' + name: elf + name.encode() for name in ('bcm-manager', 'bcm-worker', 'bcm-fetch')}
    files.update({'native/config/release-key.pem': b'-----BEGIN PUBLIC KEY-----\nfixture-public-only\n-----END PUBLIC KEY-----\n',
                  'native/config/package-verify.sh': b'#!/bin/sh\nexit 0\n',
                  'native/config/tls-ca.pem': b'public CA fixture', 'native/assets/main.qml': b'Page {}'})
    self_setup = io.BytesIO()
    with zipfile.ZipFile(self_setup, 'w') as archive:
        archive.writestr('MANIFEST', b'Package-Id: bcm-manager\n')
        for name in ('bcm-worker', 'config/release-key.pem', 'config/package-verify.sh'):
            archive.writestr('init/' + name, files['native/' + name])
        archive.writestr('init/trusted', b'bcm-worker\nconfig/package-verify.sh\n')
        archive.writestr('init/perms', verify.PERMISSIONS)
    files['native/self-bootstrap.zip'] = self_setup.getvalue()
    manifest = 'Application-Name: BC Manager\nPackage-Name: ' + package_name + '\nPackage-Id: testRel_fixture\nApplication-Version: ' + version + '\nPackage-Version: ' + version + '\n\n'
    for name, data in files.items():
        digest = base64.urlsafe_b64encode(hashlib.sha512(data).digest()).decode().rstrip('=')
        manifest += 'Archive-Asset-Name: ' + name + '\nArchive-Asset-SHA-512-Digest: ' + digest + '\n\n'
    bar = directory / ('bc-manager-' + version + '.bar')
    with zipfile.ZipFile(bar, 'w') as archive:
        archive.writestr('META-INF/MANIFEST.MF', manifest)
        for name, data in files.items(): archive.writestr(name, data)
    bootstrap = directory / ('bc-manager-bootstrap-' + version + '.zip')
    with zipfile.ZipFile(bootstrap, 'w') as archive:
        archive.writestr('MANIFEST', b'Package-Id: bcm-manager\n')
        archive.writestr('pkg.bar', bar.read_bytes())
        for name in ('bcm-worker', 'config/release-key.pem', 'config/package-verify.sh'):
            archive.writestr('init/' + name, files['native/' + name])
        archive.writestr('init/trusted', b'bcm-worker\nconfig/package-verify.sh\n')
        archive.writestr('init/perms', verify.PERMISSIONS)
    receipt = {'version': version, 'barFile': bar.name, 'barSha256': verify.digest(bar.read_bytes()),
               'bootstrapFile': bootstrap.name, 'bootstrapSha256': verify.digest(bootstrap.read_bytes()),
               'artifacts': [{'name': name, 'sha256': verify.digest(files['native/' + name])} for name in ('bcm-manager', 'bcm-worker', 'bcm-fetch')]}
    for name, field in (('release-key.pem', 'publicKeySha256'), ('package-verify.sh', 'verifierSha256'), ('tls-ca.pem', 'tlsCaSha256')):
        receipt[field] = verify.digest(files['native/config/' + name])
    path = directory / 'build-receipt.json'
    path.write_text(json.dumps(receipt))
    return path


class BuildVerificationTests(unittest.TestCase):
    def test_embedded_setup_contains_only_matching_worker_files(self):
        with tempfile.TemporaryDirectory() as temporary:
            stage = Path(temporary)
            (stage / 'config').mkdir()
            (stage / 'bcm-worker').write_bytes(b'\x7fELFworker')
            (stage / 'config/package-verify.sh').write_bytes(b'#!/bin/sh\n')
            (stage / 'config/release-key.pem').write_bytes(b'-----BEGIN PUBLIC KEY-----\nfixture\n')
            with zipfile.ZipFile(make_self_setup.build(stage)) as archive:
                self.assertEqual(set(archive.namelist()), {'MANIFEST', 'init/bcm-worker',
                    'init/config/package-verify.sh', 'init/config/release-key.pem', 'init/trusted', 'init/perms'})
                self.assertEqual(archive.read('init/bcm-worker'), b'\x7fELFworker')
                self.assertNotIn('pkg.bar', archive.namelist())

    def test_posix_checksum_matches_system_cksum(self):
        self.assertEqual(verify.posix_cksum(b''), '4294967295:0')
        self.assertEqual(verify.posix_cksum(b'abc'), '1219131554:3')
        if shutil.which('cksum'):
            data = bytes(range(256)) * 100
            result = subprocess.run(['cksum'], input=data, capture_output=True, check=True)
            self.assertEqual(verify.posix_cksum(data), ':'.join(result.stdout.decode().split()[:2]))

    def test_verified_artifacts_produce_exact_native_deployment_plan(self):
        with tempfile.TemporaryDirectory() as temporary:
            plan = verify.verify(fixture(Path(temporary)))
            self.assertEqual(plan['applicationIdentity'], 'bcman.blackcurrant.cloud.testRel_fixture')
            self.assertIn('/var/addons/bcm-manager/init/bcm-worker', plan['files'])
            self.assertIn('BCM_INSTALLED_MATCH 1.1.0.15', plan['verifyCommand'])
            self.assertNotIn('installer ', plan['verifyCommand'])

    def test_legacy_receipt_verifies_under_its_own_application_identity(self):
        with tempfile.TemporaryDirectory() as temporary:
            plan = verify.verify(fixture(Path(temporary), verify.LEGACY_PACKAGE_NAME))
            self.assertEqual(plan['appDirectory'], '/apps/cloud.futurein.bcm.manager.testRel_fixture')

    def test_tampered_archive_and_receipt_traversal_fail(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = fixture(Path(temporary))
            receipt = json.loads(path.read_text())
            with (path.parent / receipt['barFile']).open('ab') as stream: stream.write(b'tampered')
            with self.assertRaisesRegex(ValueError, 'checksum'): verify.verify(path)
            receipt['barFile'] = '../outside.bar'; path.write_text(json.dumps(receipt))
            with self.assertRaisesRegex(ValueError, 'name/version'): verify.verify(path)


HARNESS = r'''
$global:Calls = @()
$global:Installed = $env:BCM_TEST_STATE -eq 'current'
$global:LASTEXITCODE = 0
function ssh {
    $argv = @($args); $command = [string]$argv[-1]; $global:LASTEXITCODE = 0
    $stage = if ($command.StartsWith('# BCM installed build verification')) { 'verify' }
        elseif ($command.StartsWith('# BCM deployment preflight')) { 'preflight' }
        elseif ($command.StartsWith('# BCM installed version')) { 'version' }
        elseif ($command.StartsWith('# BCM stop')) { 'stop' }
        elseif ($command.StartsWith('/var/rootdata/installer ')) { 'install' }
        elseif ($command.StartsWith('rm -f ')) { 'cleanup' } else { 'shared-preflight' }
    $global:Calls += [PSCustomObject]@{tool='ssh'; stage=$stage; argv=$argv}
    if ($stage -eq 'preflight') { Write-Output 'BCM_DEPLOY_PREFLIGHT_OK' }
    if ($stage -eq 'verify') {
        if ($global:Installed -and $env:BCM_TEST_STATE -ne 'verify-after-failure') { Write-Output 'BCM_INSTALLED_MATCH 1.1.0.15' }
        else { $global:LASTEXITCODE = 1 }
    }
    if ($stage -eq 'version' -and $env:BCM_TEST_STATE -eq 'downgrade') { Write-Output '1.1.0.16' }
    if ($stage -eq 'stop') { Write-Output 'BCM_GUI_STOPPED' }
    if ($stage -eq 'install') {
        $global:Installed = $true
        if ($env:BCM_TEST_STATE -eq 'warning') { Write-Output 'Warning: Fixture native trust failure' }
    }
    if ($env:BCM_TEST_STATE -eq $stage) { $global:LASTEXITCODE = 23 }
}
function scp {
    $global:Calls += [PSCustomObject]@{tool='scp'; stage='upload'; argv=@($args)}
    $global:LASTEXITCODE = if ($env:BCM_TEST_STATE -eq 'upload') { 24 } else { 0 }
}
$parameters = @{}
(ConvertFrom-Json $env:BCM_TEST_ARGS).PSObject.Properties | ForEach-Object { $parameters[$_.Name] = $_.Value }
$result = 0
try { & $env:BCM_TEST_SCRIPT @parameters }
catch { Write-Output $_.Exception.Message; $result = 1 }
finally { ConvertTo-Json -InputObject @($global:Calls) -Depth 8 | Set-Content -LiteralPath $env:BCM_TEST_LOG }
exit $result
'''


@unittest.skipUnless(shutil.which('powershell') or shutil.which('pwsh'), 'PowerShell is required')
class HandsetDeploymentTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='bcm deploy ')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        (self.root / 'scripts').mkdir(); (self.root / 'dist').mkdir()
        for name in ('deploy-bcm-manager.ps1', 'verify-bcm-build.py', 'install.ps1', 'build-bcm-manager.ps1'):
            shutil.copyfile(ROOT / 'scripts' / name, self.root / 'scripts' / name)
        self.receipt = fixture(self.root / 'dist')
        self.identity = self.root / 'identity.pub'; self.identity.write_bytes(b'fake test key; must not be read')

    def run_deploy(self, state='absent', **extra):
        log = self.root / 'calls.json'
        arguments = dict(DeviceHost='192.0.2.20', Port=2222, Identity=str(self.identity), Receipt=str(self.receipt), **extra)
        env = dict(os.environ, BCM_TEST_ARGS=json.dumps(arguments), BCM_TEST_SCRIPT=str(self.root / 'scripts/deploy-bcm-manager.ps1'), BCM_TEST_LOG=str(log), BCM_TEST_STATE=state)
        shell = shutil.which('powershell') or shutil.which('pwsh')
        result = subprocess.run([shell, '-NoProfile', '-NonInteractive', '-EncodedCommand', base64.b64encode(HARNESS.encode('utf-16le')).decode()], env=env, capture_output=True, text=True, timeout=30)
        calls = json.loads(log.read_text('utf-8-sig')) if log.exists() else []
        return result, calls

    def test_matching_build_skips_install_and_preserves_strict_host_pin(self):
        result, calls = self.run_deploy('current')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([c['stage'] for c in calls], ['preflight', 'verify'])
        for call in calls:
            self.assertIn('StrictHostKeyChecking=yes', call['argv'])
            self.assertIn('Ciphers=aes128-ctr', call['argv'])
        self.assertEqual(self.identity.read_bytes(), b'fake test key; must not be read')

    def test_install_reuses_shared_native_wrapper_and_removes_local_alias(self):
        result, calls = self.run_deploy()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([c['stage'] for c in calls], ['preflight', 'verify', 'version', 'stop', 'shared-preflight', 'shared-preflight', 'upload', 'install', 'cleanup', 'verify'])
        self.assertFalse(list((self.root / 'dist').glob('bcm-deploy-*.zip')))
        self.assertEqual(len(list((self.root / 'dist').glob('deployment-*.json'))), 1)

    def test_preflight_downgrade_transfer_native_warning_and_verification_fail_closed(self):
        for state in ('preflight', 'downgrade', 'stop', 'upload', 'warning', 'verify-after-failure'):
            with self.subTest(state=state):
                result, calls = self.run_deploy(state)
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                if state in ('preflight', 'downgrade', 'stop'): self.assertFalse(any(c['stage'] == 'upload' for c in calls))
                self.assertFalse(list((self.root / 'dist').glob('bcm-deploy-*.zip')))

    def test_whatif_and_verifyonly_cannot_install(self):
        result, calls = self.run_deploy(WhatIf=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(calls, [])
        result, calls = self.run_deploy(VerifyOnly=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(any(c['stage'] == 'upload' for c in calls))

    def test_next_build_uses_highest_existing_artifact_without_touching_descriptor(self):
        source = self.root / 'src/native/bcm-manager'; source.mkdir(parents=True)
        descriptor = source / 'bar-descriptor.xml'
        descriptor.write_text('<qnx><versionNumber>1.1.0</versionNumber><buildId>15</buildId></qnx>')
        (self.root / 'dist/bc-manager-bootstrap-1.1.0.24.zip').touch()
        shell = shutil.which('powershell') or shutil.which('pwsh')
        result = subprocess.run([shell, '-NoProfile', '-File', str(self.root / 'scripts/build-bcm-manager.ps1'), '-Ndk', 'unused-sdk', '-ReleasePublicKey', 'unused-public-key', '-OutputDirectory', str(self.root / 'dist'), '-NextBuild', '-WhatIf'], capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('1.1.0.25', result.stdout)
        self.assertIn('<buildId>15</buildId>', descriptor.read_text())
