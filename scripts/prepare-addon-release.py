"""Prepare one public native addon for the existing signed BCM feed workflow."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil

spec = importlib.util.spec_from_file_location('bcm_feed', Path(__file__).with_name('bcm-feed.py'))
feed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(feed)


def prepare(name, archive, verification, output, build_receipt=None):
    if not feed.NAME.fullmatch(name) or not archive.is_file() or archive.is_symlink():
        raise ValueError('Supply a package name and regular public addon ZIP.')
    if output.exists():
        raise ValueError('Choose a new output directory; previous releases are immutable.')
    identity = feed.public_archive(archive)
    proof = feed.validate_proof(verification.read_text(encoding='ascii').strip(), identity)
    receipt = dict(kind='public native addon release', install_schema=1,
                   install_order=name, package_verify={name: proof},
                   packages={'dist/' + name + '.zip': hashlib.sha256(archive.read_bytes()).hexdigest()},
                   device_validation='See the package acceptance report; source checks alone do not establish handset behavior.')
    if build_receipt:
        receipt['build_receipt_sha256'] = hashlib.sha256(build_receipt.read_bytes()).hexdigest()
    (output / 'dist').mkdir(parents=True)
    try:
        shutil.copyfile(archive, output / 'dist' / (name + '.zip'))
        record = output / 'release.json'
        record.write_text(json.dumps(receipt, indent=2) + '\n', encoding='ascii')
        files = (record, output / 'dist' / (name + '.zip'))
        (output / 'SHA256SUMS').write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest() + '  ' +
                                                p.relative_to(output).as_posix() + '\n' for p in files), encoding='ascii')
    except Exception:
        shutil.rmtree(output)  # This call created this fresh directory only.
        raise
    return record


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--archive', type=Path, required=True)
    parser.add_argument('--verification', type=Path, required=True,
                        help='Exact output of neo-bridge-tool package-proof for this archive.')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--build-receipt', type=Path)
    args = parser.parse_args()
    try:
        print(prepare(args.name, args.archive, args.verification, args.output, args.build_receipt))
    except (ValueError, OSError) as error:
        parser.exit(1, 'Addon release preparation failed: ' + str(error) + '\n')
